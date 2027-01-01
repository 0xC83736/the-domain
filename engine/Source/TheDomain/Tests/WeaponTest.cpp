// End-to-end check of the equipped weapon: starts PIE on the sandbox map and
// drives pickup, draw, reload, fire, drop and the knife through the real key
// bindings (E, 2, R, left mouse, G, 1).
//
// Needs the Fab packs M1911 and Scifi_Knife in the project's Content folder
// (they are not in git) and tools/setup/setup_weapons.py to have been run.
//
// Run headless:
//   UnrealEditor-Cmd.exe TheDomain.uproject -ExecCmds="Automation RunTests TheDomain.Player.Weapons; Quit"
//       -unattended -nullrhi -nosplash

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Animation/AnimInstance.h"
#include "Components/SkeletalMeshComponent.h"
#include "Editor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/PlayerController.h"
#include "InputCoreTypes.h"
#include "InputKeyEventArgs.h"
#include "Misc/AutomationTest.h"
#include "NexusInventoryComponent.h"
#include "NexusItemDefinition.h"
#include "NexusLoadoutComponent.h"
#include "NexusTerrainToolComponent.h"
#include "NexusWeaponComponent.h"
#include "NexusWorldItem.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"

namespace DomainWeaponTest
{
    UWorld* PIEWorld() { return GEditor ? GEditor->PlayWorld.Get() : nullptr; }
    APlayerController* PC() { return PIEWorld() ? PIEWorld()->GetFirstPlayerController() : nullptr; }
    ACharacter* Character() { return PC() ? Cast<ACharacter>(PC()->GetPawn()) : nullptr; }
    template <typename T> T* Find() { return Character() ? Character()->FindComponentByClass<T>() : nullptr; }
    UNexusWeaponComponent* Weapon() { return Find<UNexusWeaponComponent>(); }
    UNexusInventoryComponent* Bag() { return Find<UNexusInventoryComponent>(); }

    UNexusItemDefinition* Item(const TCHAR* Name)
    {
        return LoadObject<UNexusItemDefinition>(nullptr, *FString::Printf(TEXT("/Game/Items/%s.%s"), Name, Name));
    }

    ANexusWorldItem* Dropped(const UNexusItemDefinition* Of)
    {
        for (TActorIterator<ANexusWorldItem> It(PIEWorld()); It; ++It)
        {
            if (It->Item == Of && !It->IsActorBeingDestroyed())
            {
                return *It;
            }
        }
        return nullptr;
    }

    using FStep = TFunction<bool(double /*Seconds since the step began*/, bool /*bFirst*/)>;

    class FRunSteps : public IAutomationLatentCommand
    {
    public:
        FRunSteps(FAutomationTestBase* InTest, TArray<FStep> InSteps) : Test(InTest), Steps(MoveTemp(InSteps)) {}

        virtual bool Update() override
        {
            if (Index >= Steps.Num())
            {
                return true;
            }
            if (!PIEWorld())
            {
                Test->AddError(TEXT("PIE is not running"));
                return true;
            }
            const double Now = PIEWorld()->GetTimeSeconds();
            const bool bFirst = Began < 0.0;
            Began = bFirst ? Now : Began;
            if (Steps[Index](Now - Began, bFirst))
            {
                ++Index;
                Began = -1.0;
            }
            else if (Now - Began > 20.0)
            {
                Test->AddError(FString::Printf(TEXT("step %d timed out"), Index));
                return true;
            }
            return Index >= Steps.Num();
        }

    private:
        FAutomationTestBase* Test;
        TArray<FStep> Steps;
        int32 Index = 0;
        double Began = -1.0;
    };

    /** Taps a key, then waits. */
    FStep Tap(FKey Key, double Wait)
    {
        return [Key, Wait](double T, bool bFirst) {
            if (bFirst)
            {
                PC()->InputKey(FInputKeyEventArgs::CreateSimulated(Key, IE_Pressed, 1.f, 1));
                return false;
            }
            if (T >= Wait)
            {
                PC()->InputKey(FInputKeyEventArgs::CreateSimulated(Key, IE_Released, 0.f, 1));
                return true;
            }
            return false;
        };
    }

    FStep Do(TFunction<void()> What)
    {
        return [What](double, bool) {
            What();
            return true;
        };
    }

    FStep Wait(double Seconds)
    {
        return [Seconds](double T, bool) { return T >= Seconds; };
    }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDomainWeaponsTest, "TheDomain.Player.Weapons",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FDomainWeaponsTest::RunTest(const FString& Parameters)
{
    using namespace DomainWeaponTest;

    UNexusItemDefinition* Pistol = Item(TEXT("ID_M1911"));
    UNexusItemDefinition* Rounds = Item(TEXT("ID_ACP45_Rounds"));
    UNexusItemDefinition* Knife = Item(TEXT("ID_Scifi_Knife"));
    if (!TestNotNull(TEXT("ID_M1911"), Pistol) || !TestNotNull(TEXT("ID_ACP45_Rounds"), Rounds) || !TestNotNull(TEXT("ID_Scifi_Knife"), Knife))
    {
        return false;
    }
    TestTrue(TEXT("the pistol loads .45 ACP"), Pistol->Weapon.AmmoItem == Rounds);
    if (!TestNotNull(TEXT("held pistol mesh (Fab pack M1911)"), Pistol->Weapon.HeldMesh.LoadSynchronous()))
    {
        return false;
    }

    struct FState
    {
        TWeakObjectPtr<ACharacter> Target;
        TWeakObjectPtr<UClass> UsualAnim;
        FVector Before = FVector::ZeroVector;
    };
    TSharedRef<FState> S = MakeShared<FState>();
    FAutomationTestBase* T = this;
    auto Rounded = [T](const TCHAR* When, int32 Loaded, int32 Reserve) {
        return Do([=]() {
            T->TestEqual(FString::Printf(TEXT("%s: rounds in the magazine"), When), Weapon()->GetLoadedRounds(), Loaded);
            T->TestEqual(FString::Printf(TEXT("%s: rounds in the bag"), When), Bag()->CountInBag(Item(TEXT("ID_ACP45_Rounds"))), Reserve);
        });
    };
    auto SpawnTarget = [S](float Ahead) {
        return Do([S, Ahead]() {
            PC()->SetControlRotation(FRotator::ZeroRotator);
            if (S->Target.IsValid())
            {
                S->Target->Destroy();
            }
            S->Target = PIEWorld()->SpawnActor<ACharacter>(ACharacter::StaticClass(),
                                                           Character()->GetActorLocation() + FVector(Ahead, 0.f, 0.f), FRotator::ZeroRotator);
        });
    };

    TArray<FStep> Steps;
    Steps.Add([](double Time, bool) { return Character() && Weapon() && Character()->GetCharacterMovement()->IsMovingOnGround() && Time > 0.3; });
    Steps.Add(Do([S]() {
        PC()->SetControlRotation(FRotator::ZeroRotator);
        S->UsualAnim = Character()->GetMesh()->GetAnimClass();
    }));

    // Nothing to draw yet.
    Steps.Add(Tap(EKeys::Two, 0.1));
    Steps.Add(Do([T]() { T->TestFalse(TEXT("2 with an empty bag draws nothing"), Weapon()->IsDrawn()); }));

    // Pick the pistol up off the floor.
    Steps.Add(Do([Pistol]() {
        ANexusWorldItem::SpawnDropped(PIEWorld(), Pistol, 1, FTransform(Character()->GetActorLocation() + FVector(100.f, 0.f, 0.f)),
                                      FVector::ZeroVector);
    }));
    Steps.Add(Wait(0.8));
    Steps.Add(Tap(EKeys::E, 0.1));
    Steps.Add(Do([T, Pistol]() {
        T->TestEqual(TEXT("E puts the pistol in the bag"), Bag()->CountInBag(Pistol), 1);
        T->TestNull(TEXT("and takes it off the floor"), Dropped(Pistol));
    }));

    // Draw it.
    Steps.Add(Tap(EKeys::Two, 0.9));
    Steps.Add(Do([T, S, Pistol]() {
        T->TestTrue(TEXT("2 draws the pistol"), Weapon()->IsDrawn() && Weapon()->GetEquippedItem() == Pistol);
        T->TestEqual(TEXT("it leaves the bag"), Bag()->CountInBag(Pistol), 0);
        T->TestEqual(TEXT("one held copy per body mesh"), Weapon()->GetHeldModels().Num(), 2);
        T->TestTrue(TEXT("the body uses the pistol animations"),
                    Character()->GetMesh()->GetAnimClass() == Pistol->Weapon.AnimClass.Get() && Pistol->Weapon.AnimClass.Get() != nullptr);
    }));

    // First person: the arms hang below the eyes and the gun is in view, whichever way the player looks.
    auto CheckArms = [T](const TCHAR* When) {
        return Do([=]() {
            const FNexusHeldWeapon* Copy = Weapon()->GetHeldModels().FindByPredicate([](const FNexusHeldWeapon& Each) {
                return Each.Body && Each.Body->FirstPersonPrimitiveType == EFirstPersonPrimitiveType::FirstPerson;
            });
            if (!T->TestTrue(FString::Printf(TEXT("%s: first-person copy shown"), When), Copy && Copy->Body->IsVisible()))
            {
                return;
            }
            FVector Eye;
            FRotator View;
            PC()->GetPlayerViewPoint(Eye, View);
            const FTransform Camera(View, Eye);
            for (const TCHAR* Shoulder : {TEXT("upperarm_l"), TEXT("upperarm_r")})
            {
                T->TestTrue(FString::Printf(TEXT("%s: %s below the eyes"), When, Shoulder),
                            Camera.InverseTransformPosition(Copy->Body->GetSocketLocation(Shoulder)).Z < -3.0);
            }
            const FVector Hand = Camera.InverseTransformPosition(Copy->Body->GetSocketLocation(TEXT("HandGrip_R")));
            T->TestTrue(FString::Printf(TEXT("%s: gun ahead, right and below (%s)"), When, *Hand.ToCompactString()),
                        Hand.X > 25.0 && Hand.X < 45.0 && Hand.Y > 3.0 && Hand.Y < 16.0 && Hand.Z > -17.0 && Hand.Z < -6.0);
            T->TestTrue(FString::Printf(TEXT("%s: eyes at head height"), When),
                        FMath::Abs(Eye.Z - Character()->GetMesh()->GetSocketLocation(TEXT("head")).Z) < 15.0);
        });
    };
    auto SetPitch = [](float Pitch) { return Do([Pitch]() { PC()->SetControlRotation(FRotator(Pitch, 0.f, 0.f)); }); };
    Steps.Add([](double Time, bool bFirst) {
        // C changes between the cameras.
        const TArray<FNexusHeldWeapon>& Held = Weapon()->GetHeldModels();
        const bool bFirstPerson = Held.ContainsByPredicate([](const FNexusHeldWeapon& Each) {
            return Each.Body && Each.Body->IsVisible() && Each.Body->FirstPersonPrimitiveType == EFirstPersonPrimitiveType::FirstPerson;
        });
        if (bFirst && !bFirstPerson)
        {
            PC()->InputKey(FInputKeyEventArgs::CreateSimulated(EKeys::C, IE_Pressed, 1.f, 1));
            return false;
        }
        if (Time >= 0.1)
        {
            PC()->InputKey(FInputKeyEventArgs::CreateSimulated(EKeys::C, IE_Released, 0.f, 1));
        }
        return bFirstPerson && Time >= 0.1;
    });
    Steps.Add(Wait(1.0));
    Steps.Add(CheckArms(TEXT("level")));
    Steps.Add(SetPitch(40.f));
    Steps.Add(Wait(0.6));
    Steps.Add(CheckArms(TEXT("looking up")));
    Steps.Add(SetPitch(-50.f));
    Steps.Add(Wait(0.6));
    Steps.Add(CheckArms(TEXT("looking down")));
    Steps.Add(SetPitch(0.f));

    // The Loadout (I) shows this weapon and nothing made up.
    Steps.Add(Tap(EKeys::I, 0.2));
    Steps.Add(Do([T, Pistol]() {
        const UNexusLoadoutComponent* Loadout = Find<UNexusLoadoutComponent>();
        T->TestTrue(TEXT("I opens the loadout on the weapon"), Loadout->IsOpen() && Loadout->Tab == ENexusLoadoutTab::Weapon);
        T->TestTrue(TEXT("it shows the pistol"), Loadout->Weapon.IsValid() && Loadout->Weapon.Item.DisplayName.EqualTo(Pistol->DisplayName));
        T->TestTrue(TEXT("inspected too"), Loadout->Inspected.DisplayName.EqualTo(Pistol->DisplayName));
        T->TestFalse(TEXT("no mods it doesn't have"), Loadout->Weapon.Mods.ContainsByPredicate([](const FNexusModSlotState& M) { return M.IsFilled(); }));
        T->TestEqual(TEXT("no mods or armor the player doesn't have"), Loadout->BagMods.Num() + Loadout->BagArmor.Num(), 0);
    }));
    Steps.Add(Do([]() { Weapon()->Unequip(); }));
    Steps.Add(Wait(0.1));
    Steps.Add(Do([T]() { T->TestFalse(TEXT("nothing equipped, nothing shown"), Find<UNexusLoadoutComponent>()->Weapon.IsValid()); }));
    Steps.Add(Tap(EKeys::I, 0.2));
    Steps.Add(Tap(EKeys::Two, 0.9));
    // No rounds: it neither fires nor reloads.
    Steps.Add(Tap(EKeys::LeftMouseButton, 0.4));
    Steps.Add(Tap(EKeys::R, 0.2));
    Steps.Add(Do([T]() { T->TestFalse(TEXT("R without rounds in the bag does not reload"), Weapon()->IsReloading()); }));
    Steps.Add(Rounded(TEXT("no ammo"), 0, 0));

    // The magazine itself is not loose rounds.
    Steps.Add(Do([]() { Bag()->AddItem(Item(TEXT("ID_M1911_Magazine")), 1); }));
    Steps.Add(Tap(EKeys::R, 0.2));
    Steps.Add(Do([T]() { T->TestFalse(TEXT("other ammo items don't count"), Weapon()->IsReloading()); }));

    // Ten rounds: a reload takes seven, and only once it is done.
    Steps.Add(Do([Rounds]() { Bag()->AddItem(Rounds, 10); }));
    Steps.Add(Tap(EKeys::R, 0.3));
    Steps.Add(Do([T]() {
        T->TestTrue(TEXT("R with rounds reloads"), Weapon()->IsReloading());
        UAnimInstance* Anim = Character()->GetMesh()->GetAnimInstance();
        T->TestTrue(TEXT("the reload animation plays"), Anim && Anim->IsAnyMontagePlaying() && Anim->GetSlotMontageGlobalWeight(TEXT("DefaultSlot")) > 0.5f);
    }));
    Steps.Add(Rounded(TEXT("mid-reload"), 0, 10));
    // Holstering part-way costs nothing.
    Steps.Add(Tap(EKeys::Two, 0.2));
    Steps.Add(Do([T, S]() {
        T->TestFalse(TEXT("holstered"), Weapon()->IsDrawn());
        T->TestEqual(TEXT("no held copies while holstered"), Weapon()->GetHeldModels().Num(), 0);
        T->TestTrue(TEXT("the usual animations are back"), Character()->GetMesh()->GetAnimClass() == S->UsualAnim.Get());
    }));
    Steps.Add(Rounded(TEXT("reload cancelled"), 0, 10));
    Steps.Add(Tap(EKeys::Two, 0.9));
    Steps.Add(Tap(EKeys::R, 2.3));
    Steps.Add(Rounded(TEXT("reloaded"), 7, 3));

    // Shoot a character. (L_Sandbox has no zones, so combat is allowed.)
    Steps.Add(SpawnTarget(500.f));
    Steps.Add(Wait(0.3));
    Steps.Add(Tap(EKeys::LeftMouseButton, 0.4));
    Steps.Add(Do([T, S]() { T->TestTrue(TEXT("the shot hits the target"), S->Target.IsValid() && S->Target->LastHitBy == PC()); }));
    Steps.Add(Tap(EKeys::LeftMouseButton, 0.4));
    Steps.Add(Rounded(TEXT("two shots"), 5, 3));

    // Top up: only the missing two.
    Steps.Add(Tap(EKeys::R, 2.3));
    Steps.Add(Rounded(TEXT("topped up"), 7, 1));
    for (int32 Shot = 0; Shot < 8; ++Shot) // one more than it holds
    {
        Steps.Add(Tap(EKeys::LeftMouseButton, 0.3));
    }
    Steps.Add(Rounded(TEXT("emptied"), 0, 1));
    Steps.Add(Tap(EKeys::R, 2.3));
    Steps.Add(Rounded(TEXT("last round"), 1, 0));

    // Drop it and pick it up: the round is still in it.
    Steps.Add(Do([]() { PC()->SetControlRotation(FRotator::ZeroRotator); }));
    Steps.Add(Tap(EKeys::G, 1.0));
    Steps.Add(Do([T, S, Pistol]() {
        T->TestNull(TEXT("G empties the hands"), Weapon()->GetEquippedItem());
        T->TestTrue(TEXT("usual animations after dropping"), Character()->GetMesh()->GetAnimClass() == S->UsualAnim.Get());
        const ANexusWorldItem* OnFloor = Dropped(Pistol);
        if (T->TestNotNull(TEXT("the pistol is on the floor"), OnFloor))
        {
            T->TestEqual(TEXT("with its round"), OnFloor->LoadedRounds, 1);
        }
    }));
    Steps.Add(Tap(EKeys::E, 0.1));
    Steps.Add(Tap(EKeys::Two, 0.9));
    Steps.Add(Rounded(TEXT("picked up again"), 1, 0));

    // The terrain tool and the weapon share the hands.
    Steps.Add(Tap(EKeys::One, 0.2));
    Steps.Add(Do([T]() {
        T->TestTrue(TEXT("1 takes out the terrain tool"), Find<UNexusTerrainToolComponent>()->IsEquipped());
        T->TestFalse(TEXT("and holsters the pistol"), Weapon()->IsDrawn());
    }));
    Steps.Add(Tap(EKeys::Two, 0.9));
    Steps.Add(Do([T]() {
        T->TestFalse(TEXT("2 puts the terrain tool away"), Find<UNexusTerrainToolComponent>()->IsEquipped());
        T->TestTrue(TEXT("and draws the pistol"), Weapon()->IsDrawn());
    }));

    // Knife: equipping it from the bag puts the pistol back, round and all.
    Steps.Add(Do([T, Pistol, Knife]() {
        Bag()->AddItem(Knife, 1);
        const int32 Index = Bag()->BagSlots.IndexOfByPredicate([Knife](const FNexusInventorySlot& Slot) { return Slot.Item == Knife; });
        T->TestTrue(TEXT("equip the knife"), Weapon()->EquipFromBag(Index));
        T->TestTrue(TEXT("the pistol takes its place in the bag"),
                    Bag()->BagSlots[Index].Item == Pistol && Bag()->BagSlots[Index].LoadedRounds == 1);
    }));
    Steps.Add(SpawnTarget(150.f));
    Steps.Add(Wait(0.8));
    Steps.Add(Do([T, S]() { T->TestTrue(TEXT("target untouched before the swing"), S->Target.IsValid() && !S->Target->LastHitBy); }));
    Steps.Add(Tap(EKeys::LeftMouseButton, 1.2));
    Steps.Add(Do([T, S]() { T->TestTrue(TEXT("the knife hits the target"), S->Target.IsValid() && S->Target->LastHitBy == PC()); }));
    Steps.Add(Do([T, Knife]() {
        T->TestTrue(TEXT("unequip"), Weapon()->Unequip());
        T->TestEqual(TEXT("the knife is back in the bag"), Bag()->CountInBag(Knife), 1);
    }));

    // Travel rebuilds the player: the drawn weapon and its round come along.
    Steps.Add(Tap(EKeys::Two, 0.9));
    Steps.Add(Do([T, Pistol]() {
        T->TestTrue(TEXT("pistol drawn before the respawn"), Weapon()->IsDrawn() && Weapon()->GetEquippedItem() == Pistol);
        APlayerController* Player = PC();
        Player->GetPawn()->Destroy();
        PIEWorld()->GetAuthGameMode()->RestartPlayer(Player);
    }));
    Steps.Add([](double Time, bool) { return Character() && Weapon() && Time > 0.5; });
    Steps.Add(Do([T, Pistol, Knife]() {
        T->TestTrue(TEXT("pistol still drawn after it"), Weapon()->IsDrawn() && Weapon()->GetEquippedItem() == Pistol);
        T->TestEqual(TEXT("held copies after it"), Weapon()->GetHeldModels().Num(), 2);
        T->TestEqual(TEXT("the knife is still in the bag"), Bag()->CountInBag(Knife), 1);
    }));
    Steps.Add(Rounded(TEXT("after the respawn"), 1, 0));

    if (!AutomationOpenMap(TEXT("/Game/Maps/L_Sandbox")))
    {
        AddError(TEXT("could not open L_Sandbox"));
        return false;
    }
    ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
    ADD_LATENT_AUTOMATION_COMMAND(FRunSteps(this, MoveTemp(Steps)));
    ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
    return true;
}

#endif
