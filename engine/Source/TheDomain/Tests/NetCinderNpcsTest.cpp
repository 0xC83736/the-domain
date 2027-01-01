// Cinderreach's enemies, in PIE against a real realm server running the
// shipped worldgen (ADR-031/032): the player connects from the gate and the
// server's NPCs appear as ANexusRemoteNpc. Each Cinder Wretch (enemy 201)
// wears its model (the Quaternius spider, tools/setup/import_cinder_wretch.py)
// and stands on Cinderreach's ground, not at the server's flat height. A
// second player (a raw nexus_net client) hits one: its health bar drops.
// Another hit kills it: it plays its death and goes. Then the player's own
// M1911, fired from the gate at the nearest wretch in sight, kills another:
// weapon hits on NPCs are resolved by the server (ADR-037).
//
// Needs target/release/nexus_server.exe (cargo build --release --workspace).
// Run with:
//   UnrealEditor-Cmd.exe TheDomain.uproject -ExecCmds="Automation RunTests TheDomain.Net.CinderNpcs; Quit"
//       -unattended -nullrhi -nosplash

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Camera/CameraActor.h"
#include "Components/SkeletalMeshComponent.h"
#include "UnrealClient.h"
#include "Components/TextRenderComponent.h"
#include "Engine/GameInstance.h"
#include "HAL/PlatformProcess.h"
#include "Misc/Paths.h"
#include "Components/CapsuleComponent.h"
#include "NexusHUDComponent.h"
#include "NexusInventoryComponent.h"
#include "NexusItemDefinition.h"
#include "NexusNetFFI.h"
#include "NexusWeaponComponent.h"
#include "NexusNetSubsystem.h"
#include "NexusRemoteNpc.h"
#include "RealmTravelTestHelpers.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"

namespace NetCinderNpcsTest
{
    using namespace RealmTravelTest;

    const TCHAR* Address = TEXT("127.0.0.1:5713");
    constexpr int32 Wretch = 201;
    /** The server's flat spawn height (Cinderreach.worldgen.json's npcs.bounds.height). */
    constexpr double ServerHeight = 500.0;

    UNexusNetSubsystem* Net()
    {
        UWorld* World = PIEWorld();
        UGameInstance* GI = World ? World->GetGameInstance() : nullptr;
        return GI ? GI->GetSubsystem<UNexusNetSubsystem>() : nullptr;
    }

    template <typename T> T* Find() { return Character() ? Character()->FindComponentByClass<T>() : nullptr; }
    UNexusWeaponComponent* Weapon() { return Find<UNexusWeaponComponent>(); }
    UNexusInventoryComponent* Bag() { return Find<UNexusInventoryComponent>(); }

    UNexusItemDefinition* Item(const TCHAR* Name)
    {
        return LoadObject<UNexusItemDefinition>(nullptr, *FString::Printf(TEXT("/Game/Items/%s.%s"), Name, Name));
    }

    struct FState
    {
        FProcHandle Server;
        bool bSawDamage = false;
        int32 MostNumbers = 0;
        bool bSawHitMarker = false;
        bool bSawKillMarker = false;
        bool bShotTaken = false;
        NexusNetClient* Bob = nullptr;
        double Deadline = 0.0;
        int64 Target = 0;
        FVector TargetAt = FVector::ZeroVector;
        TWeakObjectPtr<ANexusRemoteNpc> Shown;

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

        /** One frame of Bob: stand at the target (at the server's height), exchange packets. */
        void StepBob(float Dt)
        {
            if (!Bob)
            {
                return;
            }
            const NexusNetMove Move{{float(TargetAt.X), float(TargetAt.Y), float(ServerHeight)}, {0.f, 0.f, 0.f}, 0.f, 0u};
            nexus_net_send_move(Bob, &Move);
            NexusNetEvent Events[16];
            nexus_net_poll_events(Bob, Dt, Events, UE_ARRAY_COUNT(Events));
        }

        bool BobHits(float Damage)
        {
            uint8 Bytes[64];
            const size_t Len = nexus_net_encode_resolve_hit(static_cast<uint64_t>(Target), Damage, 500.f,
                                                             NEXUS_NET_DAMAGE_SLASH, Bytes, sizeof(Bytes));
            return Len && nexus_net_send_request(Bob, Bytes, Len) != 0;
        }
    };
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FNetCinderNpcsTest, "TheDomain.Net.CinderNpcs",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FNetCinderNpcsTest::RunTest(const FString& Parameters)
{
    using namespace NetCinderNpcsTest;

    const FString Root = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectDir(), TEXT("..")));
    const FString Exe = FPaths::Combine(Root, TEXT("target/release/nexus_server.exe"));
    const FString Worldgen = FPaths::Combine(Root, TEXT("core/nexus_server/realms/Cinderreach.worldgen.json"));
    if (!TestTrue(TEXT("nexus_server built: ") + Exe, FPaths::FileExists(Exe)) ||
        !TestTrue(TEXT("worldgen file: ") + Worldgen, FPaths::FileExists(Worldgen)))
    {
        return true;
    }
    TSharedRef<FState> S = MakeShared<FState>();
    const FString Args = FString::Printf(TEXT("--realm Cinderreach --port 5713 --dev --no-save --worldgen-file \"%s\""), *Worldgen);
    S->Server = FPlatformProcess::CreateProc(*Exe, *Args, false, true, true, nullptr, 0, nullptr, nullptr);
    if (!TestTrue(TEXT("nexus_server started"), S->Server.IsValid()))
    {
        return true;
    }

    FAutomationTestBase* T = this;
    TArray<FStep> Steps;
    const float Dt = 1.f / 60.f;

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

    // 2. The server's NPCs appear; the wretches wear their model and stand on the ground.
    Steps.Add([T, S](int32)
    {
        TArray<ANexusRemoteNpc*> Npcs = Net()->GetState() == ENexusNetState::Connected ? Net()->GetRemoteNpcs()
                                                                                        : TArray<ANexusRemoteNpc*>();
        ANexusRemoteNpc* Found = nullptr;
        for (ANexusRemoteNpc* Npc : Npcs)
        {
            Found = Npc->EnemyId == Wretch ? Npc : Found;
        }
        if (!Found && !S->TimedOut())
        {
            return false;
        }
        if (!T->TestNotNull(TEXT("a Cinder Wretch is shown"), Found))
        {
            return true;
        }
        T->AddInfo(FString::Printf(TEXT("%d NPCs in range"), Npcs.Num()));
        for (ANexusRemoteNpc* Npc : Npcs)
        {
            const FString Name = FString::Printf(TEXT("NPC %lld (enemy %d): "), Npc->InstanceId, Npc->EnemyId);
            T->TestEqual(Name + TEXT("full health"), Npc->GetHealthFraction(), 1.f);
            T->TestFalse(Name + TEXT("on the ground, not at the server's flat height"),
                         FMath::IsNearlyEqual(Npc->GetActorLocation().Z, ServerHeight, 1.0));
            if (Npc->EnemyId == Wretch)
            {
                T->TestTrue(Name + TEXT("wears the wretch model"), Npc->HasMesh());
                T->TestEqual(Name + TEXT("named"), Npc->NameTag->Text.ToString(), FString(TEXT("Cinder Wretch")));
                T->TestTrue(Name + TEXT("animating"), Npc->Body->IsPlaying());
            }
        }
        // With rendering on, look at its front (where it faces) for a screenshot.
        if (FApp::CanEverRender())
        {
            const FVector Front = Found->GetActorLocation() + Found->GetActorForwardVector() * 380.0 + FVector(0, 0, 140);
            const FRotator Look = (Found->GetActorLocation() + FVector(0, 0, 40) - Front).Rotation();
            if (ACameraActor* Cam = PIEWorld()->SpawnActor<ACameraActor>(Front, Look))
            {
                PC()->SetViewTarget(Cam);
            }
        }
        // Bob joins to hit it.
        S->Shown = Found;
        S->Target = Found->InstanceId;
        S->TargetAt = Found->GetActorLocation();
        uint8 Ticket[NEXUS_NET_TICKET_BYTES];
        const size_t Len = nexus_net_dev_ticket(1002, "127.0.0.1:5713", Ticket, sizeof(Ticket));
        S->Bob = nexus_net_client_connect(Ticket, Len);
        S->Arm(10.0);
        return true;
    });

    // With rendering on: a screenshot of the wretch (Saved/Screenshots/CinderWretch.png).
    Steps.Add([S, Dt](int32 Frame)
    {
        S->StepBob(Dt);
        if (!FApp::CanEverRender())
        {
            return true;
        }
        if (Frame == 90)
        {
            FScreenshotRequest::RequestScreenshot(FPaths::ScreenShotDir() / TEXT("CinderWretch.png"), false, false);
        }
        if (Frame < 120)
        {
            return false;
        }
        PC()->SetViewTarget(Character());
        S->Arm(10.0);
        return true;
    });

    // 3. Bob connects, stands at it and hits it: its health bar drops.
    Steps.Add([T, S, Dt](int32 Frame)
    {
        S->StepBob(Dt);
        if (nexus_net_client_state(S->Bob) != NEXUS_NET_CONNECTED && !S->TimedOut())
        {
            return false;
        }
        if (Frame == 30 || (Frame > 30 && Frame % 60 == 0)) // after his position reaches the server
        {
            S->BobHits(30.f);
        }
        ANexusRemoteNpc* Npc = S->Shown.Get();
        if ((!Npc || Npc->GetHealthFraction() >= 1.f) && !S->TimedOut())
        {
            return false;
        }
        T->TestTrue(TEXT("the hit wretch shows less health"), Npc && Npc->GetHealthFraction() < 1.f);
        S->Arm(10.0);
        return true;
    });

    // 4. A killing blow: it plays its death, then goes.
    Steps.Add([T, S, Dt](int32 Frame)
    {
        S->StepBob(Dt);
        if (Frame % 30 == 0)
        {
            S->BobHits(1000.f);
        }
        ANexusRemoteNpc* Npc = S->Shown.Get();
        if (Npc && !Npc->IsDying() && !S->TimedOut())
        {
            return false;
        }
        T->TestTrue(TEXT("the killed wretch plays its death"), !Npc || Npc->IsDying());
        T->TestNull(TEXT("and is no longer tracked"), Net()->FindRemoteNpc(S->Target));
        S->Arm(10.0);
        return true;
    });

    Steps.Add([T, S, Dt](int32)
    {
        S->StepBob(Dt);
        if (S->Shown.IsValid() && !S->TimedOut())
        {
            return false;
        }
        T->TestFalse(TEXT("its body goes after the death animation"), S->Shown.IsValid());
        nexus_net_client_destroy(S->Bob);
        S->Bob = nullptr;
        return true;
    });

    // 5. The player's own pistol (ADR-037): equip the M1911 with a loaded magazine.
    Steps.Add([T, S](int32 Frame)
    {
        UNexusItemDefinition* Pistol = Item(TEXT("ID_M1911"));
        UNexusItemDefinition* Rounds = Item(TEXT("ID_ACP45_Rounds"));
        if (!T->TestNotNull(TEXT("ID_M1911"), Pistol) || !T->TestNotNull(TEXT("ID_ACP45_Rounds"), Rounds) ||
            !T->TestNotNull(TEXT("the player has a weapon component"), Weapon()))
        {
            return true;
        }
        Bag()->AddItem(Pistol, 1);
        Bag()->AddItem(Rounds, 30);
        const int32 Index = Bag()->BagSlots.IndexOfByPredicate([Pistol](const FNexusInventorySlot& Slot) { return Slot.Item == Pistol; });
        T->TestTrue(TEXT("equip the pistol"), Weapon()->EquipFromBag(Index));
        S->Arm(10.0);
        return true;
    });
    Steps.Add([T, S](int32)
    {
        if (Weapon()->GetLoadedRounds() == 0 && !Weapon()->IsReloading())
        {
            Weapon()->Reload(); // refused while still drawing: tried again next frame
        }
        if (Weapon()->GetLoadedRounds() == 0 && !S->TimedOut())
        {
            return false;
        }
        T->TestTrue(TEXT("the pistol is loaded"), Weapon()->GetLoadedRounds() > 0);
        // The nearest wretch the player can see from the gate, within the pistol's reach.
        const float Range = Weapon()->GetEquippedItem()->Weapon.Range;
        const FVector Eye = Character()->GetPawnViewLocation();
        ANexusRemoteNpc* Best = nullptr;
        for (ANexusRemoteNpc* Npc : Net()->GetRemoteNpcs())
        {
            const FVector Middle = Npc->Hitbox->GetComponentLocation();
            FHitResult Block;
            FCollisionQueryParams Params(SCENE_QUERY_STAT(CinderNpcAim), true, Character());
            const bool bBlocked = PIEWorld()->LineTraceSingleByObjectType(
                Block, Eye, Middle, FCollisionObjectQueryParams(ECC_WorldStatic), Params);
            if (Npc->EnemyId == Wretch && !Npc->IsDying() && !bBlocked && FVector::Dist(Eye, Middle) < Range - 100.0 &&
                (!Best || FVector::Dist(Eye, Middle) < FVector::Dist(Eye, Best->Hitbox->GetComponentLocation())))
            {
                Best = Npc;
            }
        }
        if (!T->TestNotNull(FString::Printf(TEXT("a wretch in sight within %.0f cm of the gate"), Range), Best))
        {
            return true;
        }
        S->Shown = Best;
        S->Target = Best->InstanceId;
        T->AddInfo(FString::Printf(TEXT("shooting NPC %lld, %.0f cm away"), Best->InstanceId,
                                   FVector::Dist(Eye, Best->Hitbox->GetComponentLocation())));
        S->Arm(20.0);
        return true;
    });

    // 6. Shoot it until the server says it died: its health bar drops on the way.
    Steps.Add([T, S](int32)
    {
        ANexusRemoteNpc* Npc = S->Shown.Get();
        if (Npc && !Npc->IsDying())
        {
            FVector ViewLoc;
            FRotator ViewRot;
            PC()->GetPlayerViewPoint(ViewLoc, ViewRot);
            PC()->SetControlRotation((Npc->Hitbox->GetComponentLocation() - ViewLoc).Rotation());
            if (Weapon()->GetLoadedRounds() == 0)
            {
                Weapon()->Reload();
            }
            else
            {
                Weapon()->Attack(); // Busy between shots
            }
            S->bSawDamage |= Npc->GetHealthFraction() < 1.f;
        }
        if (const UNexusHUDComponent* Hud = Find<UNexusHUDComponent>())
        {
            S->MostNumbers = FMath::Max(S->MostNumbers, Hud->GetDamageNumbers().Num());
            S->bSawHitMarker |= Hud->GetHitMarker01() > 0.f;
            S->bSawKillMarker |= Hud->IsKillMarker() && Hud->GetHitMarker01() > 0.f;
            // With rendering on: the HUD just after a hit lands (Saved/Screenshots/CinderHit.png).
            if (FApp::CanEverRender() && !S->bShotTaken && Hud->GetDamageNumbers().Num() >= 2)
            {
                FScreenshotRequest::RequestScreenshot(FPaths::ScreenShotDir() / TEXT("CinderHit.png"), true, false);
                S->bShotTaken = true;
            }
        }
        if (Npc && !Npc->IsDying() && !S->TimedOut())
        {
            return false;
        }
        T->TestTrue(TEXT("the player's shots hurt it (server-resolved)"), S->bSawDamage || !Npc);
        T->TestTrue(TEXT("and kill it"), !Npc || Npc->IsDying());
        T->TestNull(TEXT("it is no longer tracked"), Net()->FindRemoteNpc(S->Target));
        T->TestTrue(TEXT("each confirmed hit flashed the hit marker"), S->bSawHitMarker);
        T->TestTrue(TEXT("the kill showed the kill marker"), S->bSawKillMarker);
        T->TestTrue(FString::Printf(TEXT("damage numbers floated up (%d at once)"), S->MostNumbers), S->MostNumbers >= 1);
        S->Arm(3.0);
        return true;
    });

    // The numbers fade and go.
    Steps.Add([T, S](int32)
    {
        const UNexusHUDComponent* Hud = Find<UNexusHUDComponent>();
        if (Hud && Hud->GetDamageNumbers().Num() > 0 && !S->TimedOut())
        {
            return false;
        }
        T->TestTrue(TEXT("the damage numbers fade away"), Hud && Hud->GetDamageNumbers().IsEmpty());
        T->TestEqual(TEXT("and the hit marker"), Hud ? Hud->GetHitMarker01() : 1.f, 0.f);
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
