// Networking slice 3 (ADR-010), in PIE against a real realm server: the
// player connects from Regolith's dig site, and a second player (a raw
// nexus_net client) walks nearby. The game shows them as an
// ANexusRemotePlayer that follows their walk, with their velocity on its
// movement for the animation, wearing the look they set; and they get the
// local player's look (ADR-011). Teleporting the local pawn 50 m gets it
// corrected back. The pause menu doesn't pause the world while online.
// When the second player leaves, their character goes.
//
// Needs target/release/nexus_server.exe (cargo build --release --workspace).
// Run with:
//   UnrealEditor-Cmd.exe TheDomain.uproject -ExecCmds="Automation RunTests TheDomain.Net.Movement; Quit"

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Engine/GameInstance.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HAL/PlatformProcess.h"
#include "Misc/Paths.h"
#include "NexusAvatarComponent.h"
#include "NexusNetFFI.h"
#include "NexusNetSubsystem.h"
#include "NexusPauseMenuComponent.h"
#include "NexusRemotePlayer.h"
#include "RealmTravelTestHelpers.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"

namespace NetMovementTest
{
    using namespace RealmTravelTest;

    const TCHAR* Address = TEXT("127.0.0.1:5712");
    /** The middle of the dig site, a little up (the pawn falls onto the ground). */
    const FVector Start(0.0, 0.0, 300.0);
    /** Bob walks along +Y from here at walking speed. */
    const FVector BobStart(400.0, -300.0, 100.0);
    constexpr double BobSpeed = 300.0;

    /** How Bob looks. */
    FNexusAvatarAppearance BobLook()
    {
        FNexusAvatarAppearance A;
        A.Body = ENexusAvatarBody::Quinn;
        A.SuitColor = FLinearColor(0.80f, 0.12f, 0.10f);
        A.Headgear = ENexusAvatarHeadgear::Helmet;
        A.Backpack = ENexusAvatarBackpack::Jetpack;
        A.Height = 0.95f;
        return A;
    }

    UNexusNetSubsystem* Net()
    {
        UWorld* World = PIEWorld();
        UGameInstance* GI = World ? World->GetGameInstance() : nullptr;
        return GI ? GI->GetSubsystem<UNexusNetSubsystem>() : nullptr;
    }

    struct FState
    {
        FProcHandle Server;
        NexusNetClient* Bob = nullptr;
        double BobWalked = 0.0;
        bool bBobLookSent = false;
        double Deadline = 0.0;
        FVector Before = FVector::ZeroVector;
        TWeakObjectPtr<ANexusRemotePlayer> Shown;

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

        FVector BobAt() const { return BobStart + FVector(0.0, BobWalked, 0.0); }

        /** One frame of Bob: walk on, report the move, exchange packets. */
        void StepBob(float Dt)
        {
            if (!Bob)
            {
                return;
            }
            if (nexus_net_client_state(Bob) == NEXUS_NET_CONNECTED)
            {
                BobWalked += BobSpeed * Dt;
                if (!bBobLookSent)
                {
                    const TArray<uint8> Block = BobLook().ToBlock();
                    uint8 Bytes[256];
                    const size_t Len = nexus_net_encode_set_look(Block.GetData(), Block.Num(), Bytes, sizeof(Bytes));
                    bBobLookSent = nexus_net_send_request(Bob, Bytes, Len) != 0;
                }
            }
            const FVector P = BobAt();
            const NexusNetMove Move{{float(P.X), float(P.Y), float(P.Z)}, {0.f, float(BobSpeed), 0.f}, 90.f, 0u};
            nexus_net_send_move(Bob, &Move);
            NexusNetEvent Events[16];
            nexus_net_poll_events(Bob, Dt, Events, UE_ARRAY_COUNT(Events));
        }
    };
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FNetMovementTest, "TheDomain.Net.Movement",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FNetMovementTest::RunTest(const FString& Parameters)
{
    using namespace NetMovementTest;

    const FString Exe = FPaths::ConvertRelativePathToFull(
        FPaths::Combine(FPaths::ProjectDir(), TEXT("../target/release/nexus_server.exe")));
    if (!TestTrue(TEXT("nexus_server built: ") + Exe, FPaths::FileExists(Exe)))
    {
        return true;
    }
    TSharedRef<FState> S = MakeShared<FState>();
    S->Server = FPlatformProcess::CreateProc(*Exe, TEXT("--realm Regolith --port 5712 --dev --no-save"), false, true, true,
                                             nullptr, 0, nullptr, nullptr);
    if (!TestTrue(TEXT("nexus_server started"), S->Server.IsValid()))
    {
        return true;
    }

    FAutomationTestBase* T = this;
    TArray<FStep> Steps;
    const float Dt = 1.f / 60.f;

    // 1. From the dig site, connect as 1001; Bob (1002) connects and starts walking.
    Steps.Add([T, S](int32 Frame)
    {
        if (!ArrivedIn(T, TEXT("L_Regolith"), Frame))
        {
            return false;
        }
        Character()->TeleportTo(Start, Character()->GetActorRotation());
        T->TestTrue(TEXT("connect"), Net()->ConnectDev(Address, 1001));
        uint8 Ticket[NEXUS_NET_TICKET_BYTES];
        const size_t Len = nexus_net_dev_ticket(1002, "127.0.0.1:5712", Ticket, sizeof(Ticket));
        S->Bob = nexus_net_client_connect(Ticket, Len);
        S->Arm(10.0);
        return true;
    });

    // 2. Bob appears as a remote player and follows his walk.
    Steps.Add([T, S, Dt](int32)
    {
        S->StepBob(Dt);
        ANexusRemotePlayer* Shown = Net()->GetState() == ENexusNetState::Connected ? Net()->FindRemotePlayer(1002) : nullptr;
        if ((!Shown || S->BobWalked < 300.0 || Shown->GetAppliedLook() == 0) && !S->TimedOut())
        {
            return false;
        }
        if (!T->TestNotNull(TEXT("the second player is shown"), Shown))
        {
            return true;
        }
        S->Shown = Shown;
        T->TestEqual(TEXT("one remote player"), Net()->GetRemotePlayers().Num(), 1);
        T->TestEqual(TEXT("shown as 1002"), Shown->PlayerId, int64(1002));
        // Shown a little behind (interpolation), so allow a few frames of walking.
        const double Off = FVector::Dist(Shown->GetActorLocation(), S->BobAt());
        T->TestTrue(FString::Printf(TEXT("where he walked (%.0f cm off)"), Off), Off < 120.0);
        T->TestTrue(TEXT("walking along +Y"), Shown->GetActorLocation().Y > BobStart.Y + 100.0);
        T->TestTrue(TEXT("facing his way"), FMath::IsNearlyEqual(Shown->GetActorRotation().Yaw, 90.0, 1.0));
        T->TestTrue(TEXT("his velocity drives the animation"),
                    Shown->GetCharacterMovement()->Velocity.Y > 0.9 * BobSpeed &&
                        !Shown->GetCharacterMovement()->GetCurrentAcceleration().IsNearlyZero());
        T->TestNotNull(TEXT("with a body mesh"), Shown->GetMesh()->GetSkeletalMeshAsset());
        T->TestEqual(TEXT("no corrections while walking normally"), Net()->GetCorrectionCount(), 0);
        T->TestTrue(TEXT("wearing the look he set"), Shown->Avatar->GetAppearance() == BobLook());
        S->Arm(5.0);
        return true;
    });

    // Bob sees us in our own look.
    Steps.Add([T, S, Dt](int32)
    {
        S->StepBob(Dt);
        NexusNetRemotePlayer Seen[8];
        const size_t N = nexus_net_remote_players(S->Bob, Seen, UE_ARRAY_COUNT(Seen));
        uint8 Block[256];
        const size_t Len = N == 1 && Seen[0].look ? nexus_net_look(S->Bob, Seen[0].look, Block, sizeof(Block)) : 0;
        if (Len == 0 && !S->TimedOut())
        {
            return false;
        }
        T->TestEqual(TEXT("Bob sees one player"), N, size_t(1));
        T->TestEqual(TEXT("us"), Seen[0].player, uint64(1001));
        FNexusAvatarAppearance Ours;
        T->TestTrue(TEXT("our look reached Bob"),
                    FNexusAvatarAppearance::FromBlock(TConstArrayView<uint8>(Block, static_cast<int32>(Len)), Ours));
        const UNexusAvatarComponent* Avatar = Character()->FindComponentByClass<UNexusAvatarComponent>();
        T->TestTrue(TEXT("as we look"), Avatar && Ours == Avatar->GetAppearance());
        return true;
    });

    // 3. Teleporting 50 m isn't something a player can do: the server puts us back.
    Steps.Add([T, S, Dt](int32 Frame)
    {
        S->StepBob(Dt);
        if (Frame < 10)
        {
            return false; // settle
        }
        S->Before = Character()->GetActorLocation();
        Character()->SetActorLocation(S->Before + FVector(5000.0, 0.0, 0.0), false, nullptr,
                                      ETeleportType::TeleportPhysics);
        S->Arm(5.0);
        return true;
    });
    Steps.Add([T, S, Dt](int32)
    {
        S->StepBob(Dt);
        if (Net()->GetCorrectionCount() == 0 && !S->TimedOut())
        {
            return false;
        }
        T->TestTrue(TEXT("corrected"), Net()->GetCorrectionCount() > 0);
        const double Off = FVector::Dist2D(Character()->GetActorLocation(), S->Before);
        T->TestTrue(FString::Printf(TEXT("put back where we were (%.0f cm off)"), Off), Off < 300.0);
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
        T->TestEqual(TEXT("one correction, then moving normally again"), Net()->GetCorrectionCount(), 1);

        // 4. Online, the pause menu stops input but not the world.
        UNexusPauseMenuComponent* Menu = Character()->FindComponentByClass<UNexusPauseMenuComponent>();
        if (T->TestNotNull(TEXT("pause menu"), Menu))
        {
            T->TestFalse(TEXT("online, the menu won't pause the world"), Menu->WouldPauseWorld());
            Menu->Open();
            T->TestTrue(TEXT("menu open"), Menu->IsOpen());
            T->TestFalse(TEXT("the world keeps running"), PIEWorld()->IsPaused());
            T->TestTrue(TEXT("movement input stops"), PC()->IsMoveInputIgnored());
            Menu->Close();
            T->TestFalse(TEXT("movement input back"), PC()->IsMoveInputIgnored());
        }

        // 5. Bob leaves.
        nexus_net_client_destroy(S->Bob);
        S->Bob = nullptr;
        S->Arm(5.0);
        return true;
    });
    Steps.Add([T, S](int32)
    {
        if (Net()->FindRemotePlayer(1002) && !S->TimedOut())
        {
            return false;
        }
        T->TestNull(TEXT("the second player is gone"), Net()->FindRemotePlayer(1002));
        T->TestFalse(TEXT("and so is their character"), S->Shown.IsValid() && !S->Shown->IsActorBeingDestroyed());
        Net()->Disconnect();
        T->TestEqual(TEXT("no remote players offline"), Net()->GetRemotePlayers().Num(), 0);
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
