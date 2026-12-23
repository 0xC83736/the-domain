// The first multiplayer round trip (ADR-008), in PIE against a real realm
// server: start nexus_server --dev, connect through UNexusNetSubsystem as
// player 1001, claim a cell of Regolith's dig site, and check the answers:
// granted, then "already yours". A second player (a raw nexus_net client)
// standing far away hears nothing (area of interest, ADR-009); a third,
// arriving at the dig site, is sent the claim already there and is told
// 1001 holds the cell. An unknown zone is refused. Then leave and stop the
// server.
//
// Needs target/release/nexus_server.exe (cargo build --release --workspace,
// which build.bat does). Run with:
//   UnrealEditor-Cmd.exe TheDomain.uproject -ExecCmds="Automation RunTests TheDomain.Net.ClaimCell; Quit"

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Engine/GameInstance.h"
#include "GameFramework/Character.h"
#include "HAL/PlatformProcess.h"
#include "Misc/Paths.h"
#include "NexusNetFFI.h"
#include "NexusNetSubsystem.h"
#include "RealmTravelTestHelpers.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"

namespace NetClaimCellTest
{
    using namespace RealmTravelTest;

    const TCHAR* Address = TEXT("127.0.0.1:5711");
    const TCHAR* Zone = TEXT("Regolith.DigSite");
    const FIntVector Cell(2, 1, 0);
    /** The middle of the dig site, and 1.6 km away (outside the default 8-chunk radius). */
    const FVector Near(0.0, 0.0, 300.0);
    const FVector Far(160000.0, 0.0, 300.0);

    UNexusNetSubsystem* Net()
    {
        UWorld* World = PIEWorld();
        UGameInstance* GI = World ? World->GetGameInstance() : nullptr;
        return GI ? GI->GetSubsystem<UNexusNetSubsystem>() : nullptr;
    }

    FString ServerExe()
    {
        return FPaths::ConvertRelativePathToFull(
            FPaths::Combine(FPaths::ProjectDir(), TEXT("../target/release/nexus_server.exe")));
    }

    /** What the test shares between steps. */
    struct FState
    {
        FProcHandle Server;
        NexusNetClient* Bob = nullptr;
        TArray<NexusNetEvent> BobEvents;
        int32 Request = 0;
        uint32 BobRequest = 0;
        double Deadline = 0.0;

        ~FState()
        {
            nexus_net_client_destroy(Bob);
            if (Server.IsValid())
            {
                FPlatformProcess::TerminateProc(Server, /*KillTree=*/true);
                FPlatformProcess::CloseProc(Server);
            }
        }

        /** Arms a timeout of Seconds for the next wait. */
        void Arm(double Seconds) { Deadline = FPlatformTime::Seconds() + Seconds; }
        bool TimedOut() const { return FPlatformTime::Seconds() > Deadline; }

        /** Where Bob says he is; reported on every poll (moves travel unreliably). */
        FVector BobAt = Far;

        void PollBob()
        {
            const NexusNetMove Move{{float(BobAt.X), float(BobAt.Y), float(BobAt.Z)}, {0.f, 0.f, 0.f}, 0.f, 0u};
            nexus_net_send_move(Bob, &Move);
            NexusNetEvent Events[16];
            const size_t N = nexus_net_poll_events(Bob, 1.f / 60.f, Events, UE_ARRAY_COUNT(Events));
            BobEvents.Append(Events, static_cast<int32>(N));
        }

        const NexusNetEvent* BobHeardClaim() const
        {
            return BobEvents.FindByPredicate([](const NexusNetEvent& E)
            {
                return E.kind == NEXUS_NET_EVENT_CELL_CLAIMED && E.cell[0] == Cell.X && E.cell[1] == Cell.Y &&
                       E.cell[2] == Cell.Z;
            });
        }

        const NexusNetEvent* BobEvent(uint32 Kind) const
        {
            return BobEvents.FindByPredicate([Kind](const NexusNetEvent& E) { return E.kind == Kind; });
        }
    };

    /** A step that waits (up to Timeout seconds) for the answer to S->Request, then checks it. */
    FStep AwaitClaim(FAutomationTestBase* T, TSharedRef<FState> S, ENexusClaimOutcome Expected, const TCHAR* What)
    {
        return [T, S, Expected, What](int32 Frame)
        {
            if (Frame == 0)
            {
                S->Arm(5.0);
            }
            const FNexusClaimResult R = Net()->GetClaimResult(S->Request);
            if (R.Outcome == ENexusClaimOutcome::Pending && !S->TimedOut())
            {
                return false;
            }
            T->TestEqual(What, UEnum::GetValueAsString(R.Outcome), UEnum::GetValueAsString(Expected));
            return true;
        };
    }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FNetClaimCellTest, "TheDomain.Net.ClaimCell",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FNetClaimCellTest::RunTest(const FString& Parameters)
{
    using namespace NetClaimCellTest;

    const FString Exe = ServerExe();
    if (!TestTrue(TEXT("nexus_server built: ") + Exe, FPaths::FileExists(Exe)))
    {
        return true;
    }
    TSharedRef<FState> S = MakeShared<FState>();
    S->Server = FPlatformProcess::CreateProc(*Exe, *FString::Printf(TEXT("--realm Regolith --port 5711 --dev --no-save")),
                                             /*bLaunchDetached=*/false, /*bLaunchHidden=*/true,
                                             /*bLaunchReallyHidden=*/true, nullptr, 0, nullptr, nullptr);
    if (!TestTrue(TEXT("nexus_server started"), S->Server.IsValid()))
    {
        return true;
    }

    FAutomationTestBase* T = this;
    TArray<FStep> Steps;

    // 1. Connect as player 1001 (the client keeps knocking while the server starts).
    Steps.Add([T, S](int32 Frame)
    {
        if (!ArrivedIn(T, TEXT("L_Regolith"), Frame))
        {
            return false;
        }
        if (!T->TestNotNull(TEXT("net subsystem"), Net()))
        {
            return true;
        }
        T->TestEqual(TEXT("offline before connecting"), Net()->GetState(), ENexusNetState::Offline);
        T->TestFalse(TEXT("a bad address is refused"), Net()->ConnectDev(TEXT("not an address"), 1001));
        if (ACharacter* Char = Character())
        {
            Char->TeleportTo(Near, Char->GetActorRotation());
        }
        T->TestTrue(TEXT("connect"), Net()->ConnectDev(Address, 1001));
        S->Arm(10.0);
        return true;
    });
    Steps.Add([T, S](int32)
    {
        if (Net()->GetState() != ENexusNetState::Connected && !S->TimedOut())
        {
            return false;
        }
        T->TestEqual(TEXT("connected"), Net()->GetState(), ENexusNetState::Connected);
        T->TestEqual(TEXT("the server took us for 1001"), Net()->GetPlayerId(), int64(1001));
        T->TestEqual(TEXT("realm"), Net()->GetRealm(), FString(TEXT("Regolith")));
        S->Arm(1.0);
        return true;
    });
    // Give the server a few of our position reports, so it knows we're at the dig site.
    Steps.Add([T, S](int32)
    {
        if (!S->TimedOut())
        {
            return false;
        }
        FVector Reported;
        T->TestTrue(TEXT("our position was reported"), Net()->GetReportedPosition(Reported));
        T->TestTrue(TEXT("from the dig site"), FVector::Dist2D(Reported, Near) < 1600.0);
        S->Request = Net()->RequestClaimCell(Zone, Cell);
        T->TestTrue(TEXT("claim sent"), S->Request != 0);
        return true;
    });

    // 2. The claim is granted, the notice comes back, and a second claim is ours already.
    Steps.Add(AwaitClaim(T, S, ENexusClaimOutcome::Granted, TEXT("first claim granted")));
    Steps.Add([T, S](int32 Frame)
    {
        if (Frame == 0)
        {
            S->Arm(5.0);
        }
        if (Net()->GetKnownOwner(Zone, Cell) == 0 && !S->TimedOut())
        {
            return false;
        }
        T->TestEqual(TEXT("the notice says we hold it"), Net()->GetKnownOwner(Zone, Cell), int64(1001));
        S->Request = Net()->RequestClaimCell(Zone, Cell);
        return true;
    });
    Steps.Add(AwaitClaim(T, S, ENexusClaimOutcome::AlreadyYours, TEXT("claiming again: already yours")));

    // 3. Player 1002 on a second connection can't have it.
    Steps.Add([T, S](int32 Frame)
    {
        if (Frame == 0)
        {
            uint8 Ticket[NEXUS_NET_TICKET_BYTES];
            const size_t Len = nexus_net_dev_ticket(1002, "127.0.0.1:5711", Ticket, sizeof(Ticket));
            S->Bob = nexus_net_client_connect(Ticket, Len);
            T->TestNotNull(TEXT("second client"), S->Bob);
            S->Arm(10.0);
        }
        S->PollBob();
        if (nexus_net_client_state(S->Bob) != NEXUS_NET_CONNECTED && !S->TimedOut())
        {
            return false;
        }
        T->TestEqual(TEXT("second client connected"), nexus_net_client_state(S->Bob), uint32(NEXUS_NET_CONNECTED));
        S->Arm(1.0);
        return true;
    });
    Steps.Add([T, S](int32)
    {
        S->PollBob();
        if (!S->TimedOut())
        {
            return false;
        }
        T->TestNull(TEXT("far away, the second player hears nothing of the claim"), S->BobHeardClaim());
        // The server won't let anyone cross 1.6 km in a frame (ADR-010), so
        // a third player arrives near instead.
        nexus_net_client_destroy(S->Bob);
        S->BobEvents.Reset();
        S->BobAt = Near;
        uint8 Ticket[NEXUS_NET_TICKET_BYTES];
        const size_t Len = nexus_net_dev_ticket(1003, "127.0.0.1:5711", Ticket, sizeof(Ticket));
        S->Bob = nexus_net_client_connect(Ticket, Len);
        S->Arm(10.0);
        return true;
    });
    Steps.Add([T, S](int32)
    {
        S->PollBob();
        const NexusNetEvent* Heard = S->BobHeardClaim();
        if (!Heard && !S->TimedOut())
        {
            return false;
        }
        if (T->TestNotNull(TEXT("arriving near, the third player is sent the claim already there"), Heard))
        {
            T->TestEqual(TEXT("in the dig site"), FString(UTF8_TO_TCHAR(Heard->text)), FString(Zone));
            T->TestEqual(TEXT("held by 1001"), Heard->player, uint64(1001));
        }
        uint8 Bytes[256];
        const size_t Len = nexus_net_encode_claim_cell("Regolith.DigSite", Cell.X, Cell.Y, Cell.Z, Bytes, sizeof(Bytes));
        S->BobRequest = nexus_net_send_request(S->Bob, Bytes, Len);
        T->TestTrue(TEXT("second client's claim sent"), S->BobRequest != 0);
        S->Arm(5.0);
        return true;
    });
    Steps.Add([T, S](int32)
    {
        S->PollBob();
        const NexusNetEvent* R = S->BobEvent(NEXUS_NET_EVENT_CLAIM_RESULT);
        if (!R && !S->TimedOut())
        {
            return false;
        }
        if (T->TestNotNull(TEXT("second client's answer"), R))
        {
            T->TestEqual(TEXT("answers its request"), R->request_id, S->BobRequest);
            T->TestEqual(TEXT("claimed by somebody else"), R->code, uint32(NEXUS_NET_CLAIM_CLAIMED_BY_OTHER));
            T->TestEqual(TEXT("by 1001"), R->player, uint64(1001));
        }
        S->Request = Net()->RequestClaimCell(TEXT("Concourse.Plaza"), FIntVector::ZeroValue);
        return true;
    });

    // 4. A zone this realm doesn't have is refused; then leave.
    Steps.Add(AwaitClaim(T, S, ENexusClaimOutcome::Refused, TEXT("a claim in another realm's zone is refused")));
    Steps.Add([T, S](int32)
    {
        T->TestFalse(TEXT("the refusal says why"), Net()->GetClaimResult(S->Request).Reason.IsEmpty());
        Net()->Disconnect();
        T->TestEqual(TEXT("offline after leaving"), Net()->GetState(), ENexusNetState::Offline);
        T->TestEqual(TEXT("no requests while offline"), Net()->RequestClaimCell(Zone, Cell), 0);
        return true;
    });

    ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(TEXT("/Game/Maps/L_Regolith")));
    ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
    ADD_LATENT_AUTOMATION_COMMAND(FWaitLatentCommand(1.0f));
    ADD_LATENT_AUTOMATION_COMMAND(FRunStepsCommand(this, MoveTemp(Steps)));
    ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
    // The server stops when the last step's state is released.
    ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([S]() mutable {
        nexus_net_client_destroy(S->Bob);
        S->Bob = nullptr;
        if (S->Server.IsValid())
        {
            FPlatformProcess::TerminateProc(S->Server, true);
            FPlatformProcess::CloseProc(S->Server);
            S->Server.Reset();
        }
    }, 0.f));
    return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
