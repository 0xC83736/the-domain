// Server-owned terrain and simulated movement (ADR-012), in PIE against a
// real realm server: connected in Regolith's dig site, the zone is handed to
// the server and its (empty) log replayed. A dig with the terrain tool is
// sent, not applied; it shows when the server sends it back, and a second
// player (a raw nexus_net client) hears of it. Their build arrives here the
// same way. An edit out of reach is refused. Walking and jumping across the
// site, the server's replay of our input agrees with where we are: no
// corrections; a 1 m hop our input doesn't explain is corrected. Leaving the server gives the zone back to its local save.
//
// Needs target/release/nexus_server.exe (cargo build --release --workspace).
// Run with:
//   UnrealEditor-Cmd.exe TheDomain.uproject -ExecCmds="Automation RunTests TheDomain.Net.Terrain; Quit"

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Engine/GameInstance.h"
#include "EngineUtils.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "InputCoreTypes.h"
#include "Misc/Paths.h"
#include "NexusNetFFI.h"
#include "NexusNetSubsystem.h"
#include "NexusSandboxZone.h"
#include "NexusTerrainToolComponent.h"
#include "RealmTravelTestHelpers.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"

namespace NetTerrainTest
{
    using namespace RealmTravelTest;

    const TCHAR* Address = TEXT("127.0.0.1:5713");
    const TCHAR* ZoneId = TEXT("Regolith.DigSite");

    UNexusNetSubsystem* Net()
    {
        UWorld* World = PIEWorld();
        UGameInstance* GI = World ? World->GetGameInstance() : nullptr;
        return GI ? GI->GetSubsystem<UNexusNetSubsystem>() : nullptr;
    }

    ANexusSandboxZone* DigSite()
    {
        for (TActorIterator<ANexusSandboxZone> It(PIEWorld()); It; ++It)
        {
            if (It->PersistenceId == ZoneId)
            {
                return *It;
            }
        }
        return nullptr;
    }

    UNexusTerrainToolComponent* Tool()
    {
        ACharacter* Char = Character();
        return Char ? Char->FindComponentByClass<UNexusTerrainToolComponent>() : nullptr;
    }

    void Key(const FKey& InKey, EInputEvent Event)
    {
        PC()->InputKey(FInputKeyEventArgs::CreateSimulated(InKey, Event, Event == IE_Pressed ? 1.f : 0.f, 1));
    }

    struct FState
    {
        FProcHandle Server;
        NexusNetClient* Bob = nullptr;
        bool bBobSynced = false;
        /** TERRAIN_EDITED events Bob has had. */
        int32 BobHeard = 0;
        double Deadline = 0.0;
        FVector DugAt = FVector::ZeroVector;
        FVector Before = FVector::ZeroVector;
        int32 Corrections = 0;
        int32 RefusedId = 0;

        ~FState() { Stop(); }

        void Stop()
        {
            nexus_net_client_destroy(Bob);
            Bob = nullptr;
            if (Server.IsValid())
            {
                FPlatformProcess::TerminateProc(Server, /*KillTree=*/true);
                FPlatformProcess::CloseProc(Server);
                Server.Reset();
            }
        }

        void Arm(double Seconds) { Deadline = FPlatformTime::Seconds() + Seconds; }
        bool TimedOut() const { return FPlatformTime::Seconds() > Deadline; }

        /** One frame of Bob: stand to one side of our walk, hold the zone, listen. */
        void StepBob(float Dt)
        {
            if (!Bob)
            {
                return;
            }
            if (nexus_net_client_state(Bob) == NEXUS_NET_CONNECTED && !bBobSynced)
            {
                uint8 Bytes[128];
                const size_t Len = nexus_net_encode_sync_zone(TCHAR_TO_UTF8(ZoneId), Bytes, sizeof(Bytes));
                bBobSynced = nexus_net_send_request(Bob, Bytes, Len) != 0;
            }
            const NexusNetMove Move{{300.f, -600.f, 100.f}, {0.f, 0.f, 0.f}, 0.f, 0u};
            nexus_net_send_move(Bob, &Move);
            NexusNetEvent Events[16];
            const size_t N = nexus_net_poll_events(Bob, Dt, Events, UE_ARRAY_COUNT(Events));
            for (size_t i = 0; i < N; ++i)
            {
                BobHeard += Events[i].kind == NEXUS_NET_EVENT_TERRAIN_EDITED ? 1 : 0;
            }
        }

        /** Bob builds a sphere where we dug (in the zone's frame). */
        bool BobBuilds(const ANexusSandboxZone* Zone)
        {
            const FVector L = Zone->ToZoneLocal(DugAt);
            uint8 Bytes[128];
            const size_t Len = nexus_net_encode_edit_terrain(TCHAR_TO_UTF8(ZoneId), float(L.X), float(L.Y),
                                                             float(L.Z), 100.f, 1u, Bytes, sizeof(Bytes));
            return Len && nexus_net_send_request(Bob, Bytes, Len) != 0;
        }
    };
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FNetTerrainTest, "TheDomain.Net.Terrain",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FNetTerrainTest::RunTest(const FString& Parameters)
{
    using namespace NetTerrainTest;

    const FString Exe = FPaths::ConvertRelativePathToFull(
        FPaths::Combine(FPaths::ProjectDir(), TEXT("../target/release/nexus_server.exe")));
    if (!TestTrue(TEXT("nexus_server built: ") + Exe, FPaths::FileExists(Exe)))
    {
        return true;
    }
    // Start from the untouched dig site, locally and on the server.
    IFileManager::Get().Delete(
        *FPaths::Combine(ANexusSandboxZone::GetSaveDirectory(), TEXT("Regolith.DigSite.nxze")), false, true, true);
    TSharedRef<FState> S = MakeShared<FState>();
    S->Server = FPlatformProcess::CreateProc(*Exe, TEXT("--realm Regolith --port 5713 --dev --no-save"), false, true,
                                             true, nullptr, 0, nullptr, nullptr);
    if (!TestTrue(TEXT("nexus_server started"), S->Server.IsValid()))
    {
        return true;
    }

    FAutomationTestBase* T = this;
    TArray<FStep> Steps;
    const float Dt = 1.f / 60.f;

    // 1. In the middle of the dig site, looking down at the ground ahead; connect.
    Steps.Add([T, S](int32 Frame)
    {
        if (!ArrivedIn(T, TEXT("L_Regolith"), Frame) || Frame < 10)
        {
            return false;
        }
        // TeleportTo, not SetActorLocation: a character standing still after
        // SetActorLocation doesn't look for the floor, and hovers there
        // while the server's copy falls.
        Character()->TeleportTo(FVector(0.0, 0.0, 400.0), Character()->GetActorRotation());
        PC()->SetControlRotation(FRotator(-35.0, 0.0, 0.0));
        T->TestTrue(TEXT("connect"), Net()->ConnectDev(Address, 1001));
        uint8 Ticket[NEXUS_NET_TICKET_BYTES];
        const size_t Len = nexus_net_dev_ticket(1002, "127.0.0.1:5713", Ticket, sizeof(Ticket));
        S->Bob = nexus_net_client_connect(Ticket, Len);
        S->Arm(15.0);
        return true;
    });

    // 2. The server takes the zone; its log (empty) is replayed onto it.
    // (Landing takes a couple of seconds in Regolith's gravity.)
    Steps.Add([T, S, Dt](int32)
    {
        S->StepBob(Dt);
        ANexusSandboxZone* Site = DigSite();
        const bool bReady = Net()->GetState() == ENexusNetState::Connected && Site && Site->IsServerOwned() &&
                            Net()->GetSyncedEditCount(ZoneId) == 0 && S->bBobSynced &&
                            Character()->GetCharacterMovement()->IsMovingOnGround();
        if (!bReady && !S->TimedOut())
        {
            return false;
        }
        T->TestTrue(TEXT("the server owns the dig site"), Site && Site->IsServerOwned());
        T->TestEqual(TEXT("its log is empty"), Net()->GetSyncedEditCount(ZoneId), 0);
        T->TestTrue(TEXT("standing on it"), Character()->GetCharacterMovement()->IsMovingOnGround());
        T->TestFalse(TEXT("nothing is saved locally online"), Site && Site->SaveEdits());
        return true;
    });

    // 3. Equip the tool (1).
    Steps.Add([](int32 Frame)
    {
        if (Frame == 0)
        {
            Key(EKeys::One, IE_Pressed);
        }
        else if (Frame == 2)
        {
            Key(EKeys::One, IE_Released);
        }
        return Frame >= 5;
    });

    // 4. Dig: sent, not applied, until the server sends it back to us and Bob.
    Steps.Add([T, S, Dt](int32 Frame)
    {
        S->StepBob(Dt);
        UNexusTerrainToolComponent* Tool = NetTerrainTest::Tool();
        if (Tool->GetTarget() != ENexusTerrainTarget::Editable && Frame < 120)
        {
            return false;
        }
        T->TestEqual(TEXT("aiming at the dig site"), Tool->GetTarget(), ENexusTerrainTarget::Editable);
        S->DugAt = Tool->GetTargetLocation();
        T->TestEqual(TEXT("the dig is sent to the server"), Tool->Dig(), ENexusTerrainEditResult::Sent);
        T->TestEqual(TEXT("and not applied yet"), DigSite()->GetEditCount(), 0);
        S->Arm(5.0);
        return true;
    });
    Steps.Add([T, S, Dt](int32)
    {
        S->StepBob(Dt);
        if ((DigSite()->GetEditCount() < 1 || S->BobHeard < 1) && !S->TimedOut())
        {
            return false;
        }
        T->TestEqual(TEXT("our dig came back from the server"), DigSite()->GetEditCount(), 1);
        T->TestEqual(TEXT("Bob heard of it"), S->BobHeard, 1);
        T->TestTrue(TEXT("Bob builds where we dug"), S->BobBuilds(DigSite()));
        S->Arm(5.0);
        return true;
    });

    // 5. Bob's build arrives here; an edit out of reach is refused.
    Steps.Add([T, S, Dt](int32)
    {
        S->StepBob(Dt);
        if (DigSite()->GetEditCount() < 2 && !S->TimedOut())
        {
            return false;
        }
        T->TestEqual(TEXT("Bob's build arrived"), DigSite()->GetEditCount(), 2);
        T->TestEqual(TEXT("Bob heard his own build"), S->BobHeard, 2);
        // The far corner of the site, 45 m away.
        S->RefusedId = Net()->RequestTerrainEdit(DigSite(), FVector(-3100.0, -3100.0, 0.0), 150.f, false);
        T->TestTrue(TEXT("a far edit is sent"), S->RefusedId != 0);
        S->Arm(5.0);
        return true;
    });
    Steps.Add([T, S, Dt](int32)
    {
        S->StepBob(Dt);
        if (Net()->IsTerrainRequestPending(S->RefusedId) && !S->TimedOut())
        {
            return false;
        }
        T->TestFalse(TEXT("the far edit was answered"), Net()->IsTerrainRequestPending(S->RefusedId));
        T->TestEqual(TEXT("and changed nothing"), DigSite()->GetEditCount(), 2);
        return true;
    });

    // 6. Walk back across the site's natural ground, jumping on the way:
    // the server's replay agrees with us. Then wait to land (a moon jump
    // lasts five seconds) and stop. (Scraping along the walls of the pit
    // just dug, the two can still differ by ~0.5 m: see ADR-012.)
    Steps.Add([T, S, Dt](int32 Frame)
    {
        S->StepBob(Dt);
        ACharacter* Char = Character();
        if (Frame < 150)
        {
            Char->AddMovementInput(FVector(-1.0, 0.25, 0.0), 1.f);
            if (Frame == 40)
            {
                Char->Jump();
            }
            if (Frame == 45)
            {
                Char->StopJumping();
            }
            return false;
        }
        const bool bStopped = Char->GetCharacterMovement()->IsMovingOnGround() && Char->GetVelocity().Size() < 1.0;
        if (!bStopped && Frame < 900)
        {
            return false;
        }
        T->TestTrue(TEXT("landed and stopped"), bStopped);
        FVector Reported;
        T->TestTrue(TEXT("moves were reported"), Net()->GetReportedPosition(Reported));
        T->TestTrue(FString::Printf(TEXT("walked (now at %s)"), *Char->GetActorLocation().ToString()),
                    Char->GetActorLocation().X < -400.0);
        T->TestEqual(TEXT("no corrections while walking and jumping"), Net()->GetCorrectionCount(), 0);
        // A 1 m hop sideways passes for plausible, but our input doesn't explain it.
        S->Before = Char->GetActorLocation();
        S->Corrections = Net()->GetCorrectionCount();
        Char->TeleportTo(S->Before + FVector(0.0, 100.0, 0.0), Char->GetActorRotation());
        S->Arm(5.0);
        return true;
    });
    Steps.Add([T, S, Dt](int32)
    {
        S->StepBob(Dt);
        if (Net()->GetCorrectionCount() == S->Corrections && !S->TimedOut())
        {
            return false;
        }
        T->TestEqual(TEXT("the server replays our input: the hop is corrected"), Net()->GetCorrectionCount(),
                     S->Corrections + 1);
        const double Off = FVector::Dist(Character()->GetActorLocation(), S->Before);
        T->TestTrue(FString::Printf(TEXT("back where we stood (%.1f cm off: stood at %s, now %s, moving %s)"), Off,
                                    *S->Before.ToString(), *Character()->GetActorLocation().ToString(),
                                    *Character()->GetVelocity().ToString()),
                    Off < 20.0);
        S->Arm(1.0);
        return true;
    });
    Steps.Add([T, S, Dt](int32)
    {
        S->StepBob(Dt);
        if (!S->TimedOut())
        {
            return false;
        }
        T->TestEqual(TEXT("then no more"), Net()->GetCorrectionCount(), S->Corrections + 1);
        return true;
    });

    // 7. Offline, the zone goes back to its local save (none).
    Steps.Add([T, S](int32)
    {
        Net()->Disconnect();
        ANexusSandboxZone* Site = DigSite();
        T->TestFalse(TEXT("the zone is local again"), Site->IsServerOwned());
        T->TestEqual(TEXT("with its local edits (none)"), Site->GetEditCount(), 0);
        S->Stop();
        return true;
    });

    ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(TEXT("/Game/Maps/L_Regolith")));
    ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
    ADD_LATENT_AUTOMATION_COMMAND(FWaitLatentCommand(1.0f));
    ADD_LATENT_AUTOMATION_COMMAND(FRunStepsCommand(this, MoveTemp(Steps)));
    ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
    ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([S]() mutable { S->Stop(); }, 0.f));
    return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
