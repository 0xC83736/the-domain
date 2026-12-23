// The player's dig and build tool, in PIE on /Game/Maps/L_Regolith, driven
// through real input: left mouse digs and right mouse builds in the dig
// site, the mouse wheel and d-pad resize the brush, the right trigger digs
// on a gamepad, and aiming at authored ground refuses the edit.
//
// The test deletes the dig site's save file before and after it runs.
//
// Run headless:
//   UnrealEditor-Cmd.exe TheDomain.uproject -ExecCmds="Automation RunTests TheDomain.World.TerrainTool; Quit"
//       -unattended -nullrhi -nosplash

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "EngineUtils.h"
#include "HAL/FileManager.h"
#include "InputCoreTypes.h"
#include "InputKeyEventArgs.h"
#include "NexusSandboxZone.h"
#include "NexusTerrainToolComponent.h"
#include "RealmTravelTestHelpers.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"

namespace TerrainToolTest
{
    using namespace RealmTravelTest;

    ANexusSandboxZone* DigSite()
    {
        UWorld* World = PIEWorld();
        if (!World)
        {
            return nullptr;
        }
        TActorIterator<ANexusSandboxZone> It(World);
        return It ? *It : nullptr;
    }

    UNexusTerrainToolComponent* Tool()
    {
        ACharacter* Char = Character();
        return Char ? Char->FindComponentByClass<UNexusTerrainToolComponent>() : nullptr;
    }

    void Key(const FKey& InKey, EInputEvent Event, float Amount = 1.0f)
    {
        if (APlayerController* Controller = PC())
        {
            Controller->InputKey(FInputKeyEventArgs::CreateSimulated(InKey, Event, Amount, /*NumSamples*/ 1));
        }
    }

    /** Puts the player at (X, Y) metres, looking north and down at the ground ahead. */
    void StandAt(double XMetres, double YMetres)
    {
        ACharacter* Char = Character();
        Char->SetActorLocation(FVector(XMetres * 100.0, YMetres * 100.0, 400.0), false, nullptr,
                               ETeleportType::TeleportPhysics);
        PC()->SetControlRotation(FRotator(-35.0, 0.0, 0.0));
    }

    /**
     * A step that presses and releases Key (or pushes an axis to Amount and
     * back) and checks the dig site's edit count changes by Expected.
     */
    FStep PressAndCount(FAutomationTestBase* T, const FKey& InKey, bool bAxis, int32 Expected, FString What)
    {
        TSharedRef<int32> Before = MakeShared<int32>(0);
        return [T, InKey, bAxis, Expected, What, Before](int32 Frame)
        {
            ANexusSandboxZone* Site = DigSite();
            if (!Site)
            {
                T->AddError(TEXT("no dig site"));
                return true;
            }
            if (Frame == 0)
            {
                *Before = Site->GetEditCount();
                Key(InKey, bAxis ? IE_Axis : IE_Pressed, 1.0f);
                return false;
            }
            if (Frame == 2)
            {
                Key(InKey, bAxis ? IE_Axis : IE_Released, 0.0f);
                return false;
            }
            if (Frame < 5)
            {
                return false;
            }
            T->TestEqual(What, Site->GetEditCount() - *Before, Expected);
            return true;
        };
    }

    /** A step that presses and releases Key, then runs Check a few frames later. */
    FStep PressThen(const FKey& InKey, TFunction<void()> Check)
    {
        return [InKey, Check](int32 Frame)
        {
            if (Frame == 0)
            {
                Key(InKey, IE_Pressed);
                return false;
            }
            if (Frame == 2)
            {
                Key(InKey, IE_Released, 0.0f);
                return false;
            }
            if (Frame < 5)
            {
                return false;
            }
            Check();
            return true;
        };
    }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTerrainToolTest, "TheDomain.World.TerrainTool",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FTerrainToolTest::RunTest(const FString& Parameters)
{
    using namespace TerrainToolTest;

    FAutomationTestBase* T = this;
    TArray<FStep> Steps;
    TSharedRef<float> BrushStart = MakeShared<float>(0.f);
    const FString SaveFile = FPaths::Combine(ANexusSandboxZone::GetSaveDirectory(), TEXT("Regolith.DigSite.nxze"));
    IFileManager::Get().Delete(*SaveFile, false, true, true);

    // 1. Arrive, then stand inside the dig site looking at its ground.
    Steps.Add([T](int32 Frame)
    {
        if (!ArrivedIn(T, TEXT("L_Regolith"), Frame) || Frame < 10)
        {
            return false;
        }
        if (!T->TestNotNull(TEXT("terrain tool on the player"), Tool()) ||
            !T->TestNotNull(TEXT("dig site"), DigSite()))
        {
            return true;
        }
        T->TestFalse(TEXT("the tool starts holstered"), Tool()->IsEquipped());
        StandAt(-20.0, 0.0);
        return true;
    });

    // 2. Holstered, the tool points at nothing and the dig keys do nothing.
    Steps.Add([T](int32 Frame)
    {
        if (Frame < 30)
        {
            return false; // landing
        }
        UNexusTerrainToolComponent* Tool = TerrainToolTest::Tool();
        T->TestEqual(TEXT("holstered: no target"), Tool->GetTarget(), ENexusTerrainTarget::None);
        T->TestEqual(TEXT("holstered: Dig refuses"), Tool->Dig(), ENexusTerrainEditResult::NotEquipped);
        const float Radius = Tool->BrushRadius;
        Tool->AdjustBrush(1.f);
        T->TestEqual(TEXT("holstered: the brush keeps its size"), Tool->BrushRadius, Radius);
        return true;
    });
    Steps.Add(PressAndCount(T, EKeys::LeftMouseButton, false, 0, TEXT("left mouse does nothing while holstered")));
    Steps.Add(PressThen(EKeys::One, [T]() { T->TestTrue(TEXT("1 equips the tool"), Tool()->IsEquipped()); }));

    // 3. Equipped, it aims at the dig site.
    Steps.Add([T](int32 Frame)
    {
        UNexusTerrainToolComponent* Tool = TerrainToolTest::Tool();
        if (Tool->GetTarget() != ENexusTerrainTarget::Editable && Frame < 120)
        {
            return false; // landing, camera catching up
        }
        T->TestEqual(TEXT("aiming at the dig site"), Tool->GetTarget(), ENexusTerrainTarget::Editable);
        T->TestTrue(TEXT("a preview material is assigned"), Tool->PreviewMaterial != nullptr);
        return true;
    });

    // 4. Mouse: dig, build, resize.
    Steps.Add(PressAndCount(T, EKeys::LeftMouseButton, false, 1, TEXT("left mouse digs")));
    Steps.Add(PressAndCount(T, EKeys::RightMouseButton, false, 1, TEXT("right mouse builds")));
    Steps.Add([T, BrushStart](int32 Frame)
    {
        UNexusTerrainToolComponent* Tool = TerrainToolTest::Tool();
        float& Start = *BrushStart;
        if (Frame == 0)
        {
            Start = Tool->BrushRadius;
            Key(EKeys::MouseWheelAxis, IE_Axis, 1.0f);
            return false;
        }
        if (Frame == 1)
        {
            Key(EKeys::MouseWheelAxis, IE_Axis, 0.0f);
            return false;
        }
        if (Frame < 4)
        {
            return false;
        }
        T->TestEqual(TEXT("mouse wheel grows the brush one step"), Tool->BrushRadius, Start + Tool->BrushStep);
        return true;
    });

    // 5. Gamepad: right trigger digs, d-pad down shrinks the brush.
    Steps.Add(PressAndCount(T, EKeys::Gamepad_RightTrigger, false, 1, TEXT("right trigger digs")));
    Steps.Add([T, BrushStart](int32 Frame)
    {
        UNexusTerrainToolComponent* Tool = TerrainToolTest::Tool();
        float& Start = *BrushStart;
        if (Frame == 0)
        {
            Start = Tool->BrushRadius;
            Key(EKeys::Gamepad_DPad_Down, IE_Pressed);
            return false;
        }
        if (Frame == 1)
        {
            Key(EKeys::Gamepad_DPad_Down, IE_Released, 0.0f);
            return false;
        }
        if (Frame < 4)
        {
            return false;
        }
        T->TestEqual(TEXT("d-pad down shrinks the brush one step"), Tool->BrushRadius, Start - Tool->BrushStep);
        Tool->AdjustBrush(-1000.f);
        T->TestEqual(TEXT("the brush stops at its minimum"), Tool->BrushRadius, Tool->MinBrushRadius);
        Tool->AdjustBrush(1000.f);
        T->TestEqual(TEXT("the brush stops at its maximum"), Tool->BrushRadius, Tool->MaxBrushRadius);
        Tool->BrushRadius = 150.f;
        return true;
    });

    // 6. Authored ground outside the dig site: the tool refuses.
    Steps.Add([](int32)
    {
        StandAt(-60.0, 0.0);
        return true;
    });
    Steps.Add([T](int32 Frame)
    {
        UNexusTerrainToolComponent* Tool = TerrainToolTest::Tool();
        if (Tool->GetTarget() != ENexusTerrainTarget::NotSandbox && Frame < 120)
        {
            return false;
        }
        T->TestEqual(TEXT("aiming at authored ground"), Tool->GetTarget(), ENexusTerrainTarget::NotSandbox);
        T->TestEqual(TEXT("digging authored ground is refused"), Tool->Dig(), ENexusTerrainEditResult::NotAllowed);
        return true;
    });
    Steps.Add(PressAndCount(T, EKeys::LeftMouseButton, false, 0, TEXT("left mouse on authored ground changes nothing")));

    // 7. Gamepad Y puts it away again.
    Steps.Add(PressThen(EKeys::Gamepad_FaceButton_Top, [T]()
    {
        T->TestFalse(TEXT("gamepad Y holsters the tool"), Tool()->IsEquipped());
        T->TestEqual(TEXT("holstered again: no target"), Tool()->GetTarget(), ENexusTerrainTarget::None);
    }));

    // Leave the dig site untouched for the next run.
    Steps.Add([](int32)
    {
        if (ANexusSandboxZone* Site = DigSite())
        {
            Site->ClearSavedEdits();
        }
        return true;
    });

    ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(TEXT("/Game/Maps/L_Regolith")));
    ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
    ADD_LATENT_AUTOMATION_COMMAND(FWaitLatentCommand(1.0f));
    ADD_LATENT_AUTOMATION_COMMAND(FRunStepsCommand(this, MoveTemp(Steps)));
    ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
    return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
