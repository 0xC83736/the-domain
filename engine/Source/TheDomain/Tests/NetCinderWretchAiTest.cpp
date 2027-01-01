// Cinderreach's wretches hunt (ADR-039), in PIE against a real realm server
// running the shipped worldgen. On connecting, the client builds the land
// from the server's seed, so both stand on the same ground, and the server
// keeps the player's health. The player walks towards the nearest wretch;
// once close, it (and its pack) comes for them: it walks, bites (its attack
// animation plays) and the player's health, the server's count, goes down.
// Then the player's health runs out: the server says they fell, they wake at
// the gate with full health.
//
// Needs target/release/nexus_server.exe (cargo build --release --workspace).
// Run with:
//   UnrealEditor-Cmd.exe TheDomain.uproject -ExecCmds="Automation RunTests TheDomain.Net.CinderWretchAi; Quit"
//       -unattended -nullrhi -nosplash

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Camera/CameraActor.h"
#include "EngineUtils.h"
#include "Engine/GameInstance.h"
#include "HAL/PlatformProcess.h"
#include "Misc/Paths.h"
#include "NexusCinderLayout.h"
#include "NexusCinderRealm.h"
#include "NexusHealthComponent.h"
#include "NexusNetSubsystem.h"
#include "NexusRemoteNpc.h"
#include "RealmTravelTestHelpers.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"
#include "UnrealClient.h"

namespace NetCinderWretchAiTest
{
    using namespace RealmTravelTest;

    const TCHAR* Address = TEXT("127.0.0.1:5714");
    constexpr int32 Wretch = 201;
    /** How fast the test walks the player: under the server's 1200 cm/s. */
    constexpr double WalkSpeed = 700.0;
    /** Where the walk stops short of the wretch: inside its 12 m sight. */
    constexpr double StopShort = 900.0;

    UNexusNetSubsystem* Net()
    {
        UWorld* World = PIEWorld();
        UGameInstance* GI = World ? World->GetGameInstance() : nullptr;
        return GI ? GI->GetSubsystem<UNexusNetSubsystem>() : nullptr;
    }

    ANexusCinderRealm* Realm()
    {
        for (TActorIterator<ANexusCinderRealm> It(PIEWorld()); It; ++It)
        {
            return *It;
        }
        return nullptr;
    }

    UNexusHealthComponent* Health() { return Character() ? Character()->FindComponentByClass<UNexusHealthComponent>() : nullptr; }

    struct FState
    {
        FProcHandle Server;
        double Deadline = 0.0;
        TWeakObjectPtr<ANexusRemoteNpc> Prey;
        FVector2D Goal = FVector2D::ZeroVector;
        TSet<int64> Walked;
        float LowestHealth = 100.f;
        /** Frame the screenshot camera went up at (-1: not yet). */
        int32 CameraFrame = -1;

        ~FState() { Stop(); }

        void Stop()
        {
            if (Server.IsValid())
            {
                FPlatformProcess::TerminateProc(Server, /*KillTree=*/true);
                FPlatformProcess::CloseProc(Server);
                Server.Reset();
            }
        }

        void Arm(double Seconds) { Deadline = FPlatformTime::Seconds() + Seconds; }
        bool TimedOut() const { return FPlatformTime::Seconds() > Deadline; }

        void NoteWalkers()
        {
            for (ANexusRemoteNpc* Npc : Net()->GetRemoteNpcs())
            {
                if (Npc->IsWalking())
                {
                    Walked.Add(Npc->InstanceId);
                }
            }
        }
    };
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FNetCinderWretchAiTest, "TheDomain.Net.CinderWretchAi",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FNetCinderWretchAiTest::RunTest(const FString& Parameters)
{
    using namespace NetCinderWretchAiTest;

    const FString Root = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectDir(), TEXT("..")));
    const FString Exe = FPaths::Combine(Root, TEXT("target/release/nexus_server.exe"));
    const FString Worldgen = FPaths::Combine(Root, TEXT("core/nexus_server/realms/Cinderreach.worldgen.json"));
    if (!TestTrue(TEXT("nexus_server built: ") + Exe, FPaths::FileExists(Exe)) ||
        !TestTrue(TEXT("worldgen file: ") + Worldgen, FPaths::FileExists(Worldgen)))
    {
        return true;
    }
    TSharedRef<FState> S = MakeShared<FState>();
    // No --land-seed: Cinderreach's land comes from the clock, as it will live.
    const FString Args = FString::Printf(TEXT("--realm Cinderreach --port 5714 --dev --no-save --worldgen-file \"%s\""), *Worldgen);
    S->Server = FPlatformProcess::CreateProc(*Exe, *Args, false, true, true, nullptr, 0, nullptr, nullptr);
    if (!TestTrue(TEXT("nexus_server started"), S->Server.IsValid()))
    {
        return true;
    }

    FAutomationTestBase* T = this;
    TArray<FStep> Steps;

    // 1. From the gate, connect.
    Steps.Add([T, S](int32 Frame)
    {
        if (!ArrivedIn(T, TEXT("L_Cinderreach"), Frame))
        {
            return false;
        }
        T->TestTrue(TEXT("connect"), Net()->ConnectDev(Address, 1001));
        S->Arm(15.0);
        return true;
    });

    // 2. The land is the server's, the health is the server's, the wretches stand on that land.
    Steps.Add([T, S](int32)
    {
        const bool bReady = Net()->GetState() == ENexusNetState::Connected && Net()->GetLayoutSeed() != 0 && Realm() &&
                            Realm()->GetBuiltSeed() == Net()->GetLayoutSeed() && Health() && Health()->IsServerHealth() &&
                            Net()->GetRemoteNpcs().ContainsByPredicate([](const ANexusRemoteNpc* N) { return N->EnemyId == Wretch; });
        if (!bReady && !S->TimedOut())
        {
            return false;
        }
        T->TestNotEqual(TEXT("the server sent its land's seed"), Net()->GetLayoutSeed(), 0);
        T->TestEqual(TEXT("the land here is built from it"), Realm() ? Realm()->GetBuiltSeed() : 0, Net()->GetLayoutSeed());
        T->TestTrue(TEXT("the server keeps the player's health"), Health() && Health()->IsServerHealth());
        T->TestEqual(TEXT("full, to start"), Health() ? Health()->GetHealth() : 0.f, 100.f);

        const FNexusCinderLayout& Land = Realm()->GetLayout();
        int32 OnGround = 0, Count = 0;
        ANexusRemoteNpc* Nearest = nullptr;
        const FVector Me = Character()->GetActorLocation();
        for (ANexusRemoteNpc* Npc : Net()->GetRemoteNpcs())
        {
            ++Count;
            // The server's own height for it (a trace here could land on a boulder).
            const FVector2D At(Npc->GetActorLocation());
            OnGround += FMath::Abs(Npc->GetActorLocation().Z - Land.GroundAt(At)) < 30.0;
            T->TestFalse(FString::Printf(TEXT("NPC %lld is not in lava"), Npc->InstanceId), Land.IsLava(At));
            if (Npc->EnemyId == Wretch && (!Nearest || FVector::Dist2D(Npc->GetActorLocation(), Me) < FVector::Dist2D(Nearest->GetActorLocation(), Me)))
            {
                Nearest = Npc;
            }
        }
        T->AddInfo(FString::Printf(TEXT("land seed %d; %d NPCs in range, %d on the ground"), Net()->GetLayoutSeed(), Count, OnGround));
        T->TestTrue(TEXT("nearly every NPC stands on the land's ground"), OnGround * 10 >= Count * 8);
        if (!T->TestNotNull(TEXT("a wretch to walk to"), Nearest))
        {
            return true;
        }
        S->Prey = Nearest;
        const FVector2D From(Me), To(Nearest->GetActorLocation());
        S->Goal = To + (From - To).GetSafeNormal() * StopShort;
        T->AddInfo(FString::Printf(TEXT("walking %.0f cm to NPC %lld"), FVector2D::Distance(From, S->Goal), Nearest->InstanceId));
        S->Arm(FVector2D::Distance(From, S->Goal) / WalkSpeed + 10.0);
        return true;
    });

    // 3. Walk there over the ground.
    Steps.Add([T, S](int32)
    {
        ACharacter* Me = Character();
        const FNexusCinderLayout& Land = Realm()->GetLayout();
        const FVector2D Here(Me->GetActorLocation());
        const double Step = WalkSpeed * PIEWorld()->GetDeltaSeconds();
        const FVector2D Next = FVector2D::Distance(Here, S->Goal) <= Step ? S->Goal : Here + (S->Goal - Here).GetSafeNormal() * Step;
        Me->SetActorLocation(FVector(Next, Land.GroundAt(Next) + Me->GetDefaultHalfHeight() + 2.0), false, nullptr,
                             ETeleportType::TeleportPhysics);
        S->NoteWalkers();
        if (Next != S->Goal && !S->TimedOut())
        {
            return false;
        }
        T->TestTrue(TEXT("the walk got there"), Next == S->Goal);
        T->TestEqual(TEXT("without the server correcting it"), Net()->GetCorrectionCount(), 0);
        S->Arm(25.0);
        return true;
    });

    // 4. The wretch comes, with its pack, and bites: the server's health count goes down.
    Steps.Add([T, S](int32 Frame)
    {
        // Stay put, on the ground.
        ACharacter* Me = Character();
        const FNexusCinderLayout& Land = Realm()->GetLayout();
        Me->SetActorLocation(FVector(S->Goal, Land.GroundAt(S->Goal) + Me->GetDefaultHalfHeight() + 2.0), false, nullptr,
                             ETeleportType::TeleportPhysics);
        S->NoteWalkers();
        int32 Bites = 0;
        ANexusRemoteNpc* Biter = nullptr;
        for (ANexusRemoteNpc* Npc : Net()->GetRemoteNpcs())
        {
            Bites += Npc->GetAttackCount();
            Biter = Npc->GetAttackCount() > 0 ? Npc : Biter;
        }
        S->LowestHealth = FMath::Min(S->LowestHealth, Health()->GetHealth());
        // With rendering on: the wretch at the player's feet (Saved/Screenshots/CinderWretchBite.png).
        if (FApp::CanEverRender() && Biter && S->CameraFrame < 0)
        {
            const FVector Mid = (Biter->GetActorLocation() + Me->GetActorLocation()) * 0.5;
            const FVector Side = FVector::CrossProduct(Biter->GetActorLocation() - Me->GetActorLocation(), FVector::UpVector).GetSafeNormal();
            FVector Eye = Mid + Side * 420.0;
            Eye.Z = FMath::Max(Mid.Z, Land.GroundAt(FVector2D(Eye))) + 180.0; // above the ground, whatever the slope
            if (ACameraActor* Cam = PIEWorld()->SpawnActor<ACameraActor>(Eye, (Mid - Eye).Rotation()))
            {
                PC()->SetViewTarget(Cam);
            }
            S->CameraFrame = Frame;
        }
        if (S->CameraFrame >= 0 && Frame == S->CameraFrame + 30)
        {
            FScreenshotRequest::RequestScreenshot(FPaths::ScreenShotDir() / TEXT("CinderWretchBite.png"), false, false);
        }
        const bool bShotDone = !FApp::CanEverRender() || (S->CameraFrame >= 0 && Frame > S->CameraFrame + 40);
        if ((Bites < 3 || S->LowestHealth >= 100.f || !bShotDone) && !S->TimedOut())
        {
            return false;
        }
        T->AddInfo(FString::Printf(TEXT("%d bites; %d NPCs walked; health down to %.0f"), Bites, S->Walked.Num(), S->LowestHealth));
        T->TestTrue(TEXT("wretches bit the player (attack animation played)"), Bites >= 3);
        T->TestTrue(TEXT("and walked to do it"), S->Walked.Num() >= 1);
        T->TestTrue(TEXT("the server's count of the player's health went down"), S->LowestHealth < 100.f);
        PC()->SetViewTarget(Me);
        // 5. Too much: the server has the player fall.
        Health()->Harm(1000.f); // sent to the server, not counted here
        T->TestTrue(TEXT("harm online is the server's to count"), Health()->GetHealth() > 0.f);
        S->Arm(10.0);
        return true;
    });

    Steps.Add([T, S](int32)
    {
        if (Net()->GetFallCount() == 0 && !S->TimedOut())
        {
            return false;
        }
        T->TestEqual(TEXT("the server says the player fell"), Net()->GetFallCount(), 1);
        T->TestEqual(TEXT("full health again"), Health()->GetHealth(), 100.f);
        const double FromGate = FVector2D::Distance(FVector2D(Character()->GetActorLocation()), FNexusCinderLayout::GatePad);
        T->TestTrue(FString::Printf(TEXT("woke at the gate (%.0f cm from it)"), FromGate), FromGate < FNexusCinderLayout::GatePadRadius);
        S->Arm(3.0);
        return true;
    });

    // Their next move is where they are now: no correction back to where they fell.
    Steps.Add([T, S](int32)
    {
        if (!S->TimedOut())
        {
            return false;
        }
        T->TestEqual(TEXT("the server took where they woke"), Net()->GetCorrectionCount(), 0);
        S->Stop();
        return true;
    });

    ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(TEXT("/Game/Maps/L_Cinderreach")));
    ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
    ADD_LATENT_AUTOMATION_COMMAND(FWaitLatentCommand(1.0f));
    ADD_LATENT_AUTOMATION_COMMAND(FRunStepsCommand(this, MoveTemp(Steps)));
    ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
    return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
