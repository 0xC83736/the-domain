// The HUD and the pause menu, in PIE starting on /Game/Maps/L_Regolith.
//
// TheDomain.Player.HUD: key hints come from the real bindings; the
// location reads "Regolith", then "Regolith · Dig Site" inside the dig site;
// the crosshair turns cyan and the brush readout appears when aiming at
// ground you can dig, and clear again on authored ground; the compass
// follows the view; the HUD hides while the avatar editor is open.
//
// TheDomain.Player.PauseMenu: Escape opens the menu and pauses the game;
// the controls page lists the bindings; Resume unpauses; Avatar opens the
// avatar editor; Return to The Concourse travels home, where the option is
// no longer offered.
//
// Run headless:
//   UnrealEditor-Cmd.exe TheDomain.uproject -ExecCmds="Automation RunTests TheDomain.Player; Quit"
//       -unattended -nullrhi -nosplash

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "HAL/FileManager.h"
#include "InputCoreTypes.h"
#include "Misc/FileHelper.h"
#include "InputKeyEventArgs.h"
#include "NexusAvatarComponent.h"
#include "NexusHUDComponent.h"
#include "NexusPauseMenuComponent.h"
#include "NexusTerrainToolComponent.h"
#include "RealmTravelTestHelpers.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"

namespace PauseMenuHudTest
{
    using namespace RealmTravelTest;

    template <typename T>
    T* Comp()
    {
        ACharacter* Char = Character();
        return Char ? Char->FindComponentByClass<T>() : nullptr;
    }

    void StandAt(double XMetres, double YMetres)
    {
        Character()->SetActorLocation(FVector(XMetres * 100.0, YMetres * 100.0, 400.0), false, nullptr,
                                      ETeleportType::TeleportPhysics);
        PC()->SetControlRotation(FRotator(-35.0, 0.0, 0.0));
    }

    void Key(const FKey& InKey, EInputEvent Event)
    {
        PC()->InputKey(FInputKeyEventArgs::CreateSimulated(InKey, Event, Event == IE_Pressed ? 1.f : 0.f, 1));
    }

    /** Waits until the terrain tool reports Target (or gives up after two seconds). */
    bool AimedAt(ENexusTerrainTarget Target, int32 Frame)
    {
        const UNexusTerrainToolComponent* Tool = Comp<UNexusTerrainToolComponent>();
        return (Tool && Tool->GetTarget() == Target) || Frame > 120;
    }

    void AddStart(TArray<FStep>& Steps, FAutomationTestBase* T)
    {
        Steps.Add([T](int32 Frame) { return ArrivedIn(T, TEXT("L_Regolith"), Frame) && Frame >= 10; });
    }

    /**
     * Closing the avatar editor saves the avatar profile. Keep whatever the
     * developer had: read it now, and add a last step that puts it back.
     */
    void GuardAvatarProfile(TArray<FStep>& Steps)
    {
        const FString Path = UNexusAvatarComponent::GetProfilePath();
        TSharedRef<FString> Saved = MakeShared<FString>();
        const bool bHad = FFileHelper::LoadFileToString(*Saved, *Path);
        Steps.Add([Path, Saved, bHad](int32)
        {
            IFileManager::Get().Delete(*Path, false, true, true);
            if (bHad)
            {
                FFileHelper::SaveStringToFile(*Saved, *Path);
            }
            return true;
        });
    }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudTest, "TheDomain.Player.HUD",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHudTest::RunTest(const FString& Parameters)
{
    using namespace PauseMenuHudTest;

    FAutomationTestBase* T = this;
    TArray<FStep> Steps;
    AddStart(Steps, T);

    // 1. Hints, location, compass.
    Steps.Add([T](int32)
    {
        UNexusHUDComponent* HUD = Comp<UNexusHUDComponent>();
        if (!T->TestNotNull(TEXT("HUD on the player"), HUD))
        {
            return true;
        }
        T->TestTrue(TEXT("HUD visible"), HUD->IsHUDVisible());
        const FString Hints = HUD->GetHintsText().ToString();
        T->TestTrue(TEXT("hint for the avatar key: ") + Hints, Hints.Contains(TEXT("P  Avatar")));
        T->TestTrue(TEXT("hint for the menu key: ") + Hints, Hints.Contains(TEXT("Menu")));
        T->TestTrue(TEXT("hint for the camera key: ") + Hints, Hints.Contains(TEXT("Camera")));
        T->TestEqual(TEXT("location on arrival"), HUD->GetLocationText().ToString(), FString(TEXT("Regolith")));

        PC()->SetControlRotation(FRotator(0.0, 90.0, 0.0));
        T->TestNearlyEqual(TEXT("heading follows the view"), HUD->GetHeading(), 90.f, 0.01f);
        T->TestEqual(TEXT("90 degrees is east"), UNexusHUDComponent::HeadingLabel(90.f).ToString(), FString(TEXT("E")));
        T->TestEqual(TEXT("350 degrees is north"), UNexusHUDComponent::HeadingLabel(350.f).ToString(), FString(TEXT("N")));
        T->TestEqual(TEXT("-45 degrees is north-west"), UNexusHUDComponent::HeadingLabel(-45.f).ToString(), FString(TEXT("NW")));
        T->TestEqual(TEXT("hotbar slot names the tool and its key"), HUD->GetHotbarText().ToString(),
                     FString(TEXT("1   Terrain Tool")));
        T->TestFalse(TEXT("hotbar slot dark while holstered"), HUD->IsToolEquipped());
        StandAt(-20.0, 0.0);
        return true;
    });

    // 2a. In the dig site with the tool holstered: plain crosshair, no readout.
    Steps.Add([T](int32 Frame)
    {
        if (Frame < 30)
        {
            return false; // landing
        }
        UNexusHUDComponent* HUD = Comp<UNexusHUDComponent>();
        T->TestFalse(TEXT("holstered: crosshair not cyan"), HUD->GetCrosshairColor().Equals(HUD->EditableColor));
        T->TestTrue(TEXT("holstered: no brush readout"), HUD->GetToolText().IsEmpty());
        Comp<UNexusTerrainToolComponent>()->Equip();
        T->TestTrue(TEXT("hotbar slot lit while equipped"), HUD->IsToolEquipped());
        return true;
    });

    // 2. In the dig site, aiming at its ground.
    Steps.Add([T](int32 Frame)
    {
        if (!AimedAt(ENexusTerrainTarget::Editable, Frame))
        {
            return false;
        }
        UNexusHUDComponent* HUD = Comp<UNexusHUDComponent>();
        T->TestTrue(TEXT("crosshair is cyan over diggable ground"), HUD->GetCrosshairColor().Equals(HUD->EditableColor));
        Comp<UNexusPauseMenuComponent>()->bColorblindPalette = true;
        T->TestFalse(TEXT("the colorblind palette recolours the crosshair"), HUD->GetCrosshairColor().Equals(HUD->EditableColor));
        Comp<UNexusPauseMenuComponent>()->bColorblindPalette = false;
        const FString Tool = HUD->GetToolText().ToString();
        T->TestTrue(TEXT("brush readout: ") + Tool, Tool.Contains(TEXT("Brush 1.5 m")) && Tool.Contains(TEXT("Dig")) &&
                                                        Tool.Contains(TEXT("Build")));
        T->TestEqual(TEXT("location in the dig site"), HUD->GetLocationText().ToString(),
                     FString(TEXT("Regolith  ·  Dig Site")));
        StandAt(-60.0, 0.0);
        return true;
    });

    // 3. On authored ground: plain crosshair, no readout.
    Steps.Add([T](int32 Frame)
    {
        if (!AimedAt(ENexusTerrainTarget::NotSandbox, Frame))
        {
            return false;
        }
        UNexusHUDComponent* HUD = Comp<UNexusHUDComponent>();
        T->TestFalse(TEXT("crosshair not cyan off the dig site"), HUD->GetCrosshairColor().Equals(HUD->EditableColor));
        T->TestTrue(TEXT("no brush readout off the dig site"), HUD->GetToolText().IsEmpty());
        T->TestEqual(TEXT("location back outside"), HUD->GetLocationText().ToString(), FString(TEXT("Regolith")));

        Comp<UNexusAvatarComponent>()->OpenEditor();
        T->TestFalse(TEXT("HUD hides behind the avatar editor"), HUD->IsHUDVisible());
        Comp<UNexusAvatarComponent>()->CloseEditor();
        T->TestTrue(TEXT("HUD back after the editor"), HUD->IsHUDVisible());
        return true;
    });

    GuardAvatarProfile(Steps);
    ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(TEXT("/Game/Maps/L_Regolith")));
    ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
    ADD_LATENT_AUTOMATION_COMMAND(FWaitLatentCommand(1.0f));
    ADD_LATENT_AUTOMATION_COMMAND(FRunStepsCommand(this, MoveTemp(Steps)));
    ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPauseMenuTest, "TheDomain.Player.PauseMenu",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FPauseMenuTest::RunTest(const FString& Parameters)
{
    using namespace PauseMenuHudTest;

    FAutomationTestBase* T = this;
    TArray<FStep> Steps;
    AddStart(Steps, T);

    // 1. Escape opens the menu and pauses.
    Steps.Add([T](int32 Frame)
    {
        if (Frame == 0)
        {
            Key(EKeys::Escape, IE_Pressed);
            return false;
        }
        if (Frame == 1)
        {
            Key(EKeys::Escape, IE_Released);
            return false;
        }
        if (Frame < 4)
        {
            return false;
        }
        UNexusPauseMenuComponent* Menu = Comp<UNexusPauseMenuComponent>();
        if (!T->TestNotNull(TEXT("pause menu on the player"), Menu))
        {
            return true;
        }
        T->TestTrue(TEXT("Escape opens the menu"), Menu->IsOpen());
        T->TestTrue(TEXT("the game is paused"), PIEWorld()->IsPaused());
        T->TestFalse(TEXT("the HUD hides behind the menu"), Comp<UNexusHUDComponent>()->IsHUDVisible());
        return true;
    });

    // 2. Controls page, then resume.
    Steps.Add([T](int32)
    {
        UNexusPauseMenuComponent* Menu = Comp<UNexusPauseMenuComponent>();
        Menu->ShowControls(true);
        T->TestTrue(TEXT("controls page shown"), Menu->IsShowingControls());
        const TArray<FNexusControlRow> Rows = Menu->GetControlRows();
        const FNexusControlRow* Dig = Rows.FindByPredicate([](const FNexusControlRow& R) { return R.Action.ToString() == TEXT("Dig"); });
        const FNexusControlRow* Pause = Rows.FindByPredicate([](const FNexusControlRow& R) { return R.Action.ToString() == TEXT("Menu"); });
        T->TestTrue(TEXT("controls list every action"), Rows.Num() >= 9);
        if (T->TestNotNull(TEXT("Dig in the controls list"), Dig))
        {
            T->TestFalse(TEXT("Dig has keys"), Dig->Keys.IsEmpty());
        }
        if (T->TestNotNull(TEXT("Menu in the controls list"), Pause))
        {
            T->TestTrue(TEXT("Menu lists Escape: ") + Pause->Keys.ToString(), Pause->Keys.ToString().Contains(TEXT("Esc")));
            T->TestTrue(TEXT("gamepad keys read as controller names: ") + Pause->Keys.ToString(),
                        Pause->Keys.ToString().Contains(TEXT("Start")));
        }
        Menu->ShowControls(false);
        Menu->Close();
        T->TestFalse(TEXT("Resume closes the menu"), Menu->IsOpen());
        T->TestFalse(TEXT("the game runs again"), PIEWorld()->IsPaused());
        return true;
    });

    // 3. Avatar from the menu.
    Steps.Add([T](int32)
    {
        UNexusPauseMenuComponent* Menu = Comp<UNexusPauseMenuComponent>();
        UNexusAvatarComponent* Avatar = Comp<UNexusAvatarComponent>();
        Menu->Open();
        Menu->OpenAvatar();
        T->TestFalse(TEXT("the menu gives way to the avatar editor"), Menu->IsOpen());
        T->TestTrue(TEXT("the avatar editor opens"), Avatar->IsEditorOpen());
        T->TestFalse(TEXT("the game is not paused in the avatar editor"), PIEWorld()->IsPaused());
        Menu->Open();
        T->TestFalse(TEXT("no menu on top of the avatar editor"), Menu->IsOpen());
        Avatar->CloseEditor();
        return true;
    });

    // 4. Home to the Concourse.
    Steps.Add([T](int32)
    {
        UNexusPauseMenuComponent* Menu = Comp<UNexusPauseMenuComponent>();
        T->TestTrue(TEXT("Regolith offers the way home"), Menu->CanReturnHome());
        T->TestEqual(TEXT("home is the Concourse"), Menu->GetHomeName().ToString(), FString(TEXT("The Concourse")));
        Menu->Open();
        Menu->ReturnHome();
        return true;
    });
    Steps.Add([T](int32 Frame)
    {
        if (!ArrivedIn(T, TEXT("L_Concourse"), Frame) || Frame < 10)
        {
            return false;
        }
        UNexusPauseMenuComponent* Menu = Comp<UNexusPauseMenuComponent>();
        T->TestFalse(TEXT("no way home when already home"), Menu->CanReturnHome());
        T->TestFalse(TEXT("not paused after travel"), PIEWorld()->IsPaused());
        return true;
    });

    GuardAvatarProfile(Steps);
    ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(TEXT("/Game/Maps/L_Regolith")));
    ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
    ADD_LATENT_AUTOMATION_COMMAND(FWaitLatentCommand(1.0f));
    ADD_LATENT_AUTOMATION_COMMAND(FRunStepsCommand(this, MoveTemp(Steps)));
    ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
    return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
