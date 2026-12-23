// Checks the Concourse graybox (/Game/Maps/L_Concourse) in PIE: the player
// spawns on the Arrival Plaza and can walk, every zone volume registers with
// UNexusZoneRegistry, the safe-zone and building rules hold, and walking into
// a gate raises the portal event for the right realm.
//
// Run headless:
//   UnrealEditor-Cmd.exe TheDomain.uproject -ExecCmds="Automation RunTests TheDomain.World.Concourse; Quit"
//       -unattended -nullrhi -nosplash

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Editor.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "InputCoreTypes.h"
#include "InputKeyEventArgs.h"
#include "Misc/AutomationTest.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Engine/ExponentialHeightFog.h"
#include "EngineUtils.h"
#include "NexusZoneBannerComponent.h"
#include "NexusZoneRegistry.h"
#include "NexusZoneVolume.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"

namespace ConcourseTest
{
    static const TCHAR* MapPath = TEXT("/Game/Maps/L_Concourse");

    UWorld* PIEWorld() { return GEditor ? GEditor->PlayWorld.Get() : nullptr; }

    APlayerController* PC()
    {
        UWorld* World = PIEWorld();
        return World ? World->GetFirstPlayerController() : nullptr;
    }

    ACharacter* Character()
    {
        APlayerController* Controller = PC();
        return Controller ? Cast<ACharacter>(Controller->GetPawn()) : nullptr;
    }

    UNexusZoneRegistry* Registry() { return UNexusZoneRegistry::Get(PIEWorld()); }

    /** Runs a list of per-frame steps; each returns true when it is done. */
    using FStep = TFunction<bool(int32 /*FrameInStep*/)>;

    class FRunStepsCommand : public IAutomationLatentCommand
    {
    public:
        FRunStepsCommand(FAutomationTestBase* InTest, TArray<FStep> InSteps) : Test(InTest), Steps(MoveTemp(InSteps)) {}

        virtual bool Update() override
        {
            if (StepIndex >= Steps.Num())
            {
                return true;
            }
            if (!PIEWorld() && StepIndex > 0)
            {
                Test->AddError(TEXT("PIE ended unexpectedly"));
                return true;
            }
            if (Steps[StepIndex](Frame++))
            {
                ++StepIndex;
                Frame = 0;
            }
            return StepIndex >= Steps.Num();
        }

    private:
        FAutomationTestBase* Test;
        TArray<FStep> Steps;
        int32 StepIndex = 0;
        int32 Frame = 0;
    };
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FConcourseZonesTest, "TheDomain.World.Concourse",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FConcourseZonesTest::RunTest(const FString& Parameters)
{
    using namespace ConcourseTest;

    struct FState
    {
        FVector Start = FVector::ZeroVector;
        TArray<FName> PortalRealmsEntered;
        FDelegateHandle PortalHandle;
    };
    TSharedRef<FState> S = MakeShared<FState>();
    FAutomationTestBase* T = this;

    TArray<FStep> Steps;

    // 1. The player spawns and lands.
    Steps.Add([T, S](int32 Frame)
    {
        ACharacter* Char = Character();
        if (Char && Char->GetCharacterMovement()->IsMovingOnGround() && Frame > 10)
        {
            S->Start = Char->GetActorLocation();
            return true;
        }
        if (Frame > 600)
        {
            T->AddError(TEXT("player never spawned on the ground"));
            return true;
        }
        return false;
    });

    // 2. Every zone registered, with the expected kinds and rules.
    Steps.Add([T, S](int32)
    {
        UNexusZoneRegistry* Reg = Registry();
        if (!T->TestNotNull(TEXT("zone registry"), Reg))
        {
            return true;
        }
        UWorld* World = Reg->GetWorld();
        T->TestEqual(TEXT("authored zones"), Reg->GetZonesOfKind(ENexusZoneKind::Authored).Num(), 2);
        T->TestEqual(TEXT("sandbox zones"), Reg->GetZonesOfKind(ENexusZoneKind::Sandbox).Num(), 1);

        TSet<FName> Realms;
        for (const ANexusZoneVolume* Portal : Reg->GetZonesOfKind(ENexusZoneKind::Portal))
        {
            Realms.Add(Portal->DestinationRealm);
        }
        for (const TCHAR* Realm : {TEXT("Regolith"), TEXT("Cinderreach"), TEXT("Verdance"), TEXT("Gridfall"), TEXT("The Backlot")})
        {
            T->TestTrue(FString::Printf(TEXT("a gate leads to %s"), Realm), Realms.Contains(FName(Realm)));
        }

        const ANexusZoneVolume* Here = Reg->FindZoneAt(S->Start);
        if (T->TestNotNull(TEXT("spawn point is inside a zone"), Here))
        {
            T->TestEqual(TEXT("spawn zone"), Here->ZoneId, FName(TEXT("Concourse.Plaza")));
            T->TestEqual(TEXT("spawn zone name"), Here->GetDisplayName().ToString(), FString(TEXT("Arrival Plaza")));
        }
        if (const ACharacter* Char = World->GetFirstPlayerController()->GetCharacter())
        {
            if (const UNexusZoneBannerComponent* Banner = Char->FindComponentByClass<UNexusZoneBannerComponent>())
            {
                T->TestEqual(TEXT("arrival banner"), Banner->GetBannerTitle().ToString(), FString(TEXT("Arrival Plaza")));
            }
        }
        // The Dusk preset: atmosphere and height fog.
        T->TestTrue(TEXT("Dusk has a sky atmosphere"), static_cast<bool>(TActorIterator<ASkyAtmosphere>(World)));
        T->TestTrue(TEXT("Dusk has height fog"), static_cast<bool>(TActorIterator<AExponentialHeightFog>(World)));
        T->TestFalse(TEXT("no combat on the plaza (safe zone)"), Reg->IsCombatAllowedAt(S->Start));
        T->TestFalse(TEXT("no building on the plaza"), Reg->IsBuildingAllowedAt(S->Start));

        const TArray<ANexusZoneVolume*> Plots = Reg->GetZonesOfKind(ENexusZoneKind::Sandbox);
        if (Plots.Num() == 1)
        {
            const FVector PlotCentre = Plots[0]->GetActorLocation();
            T->TestTrue(TEXT("building allowed in the Creator Plot"), Reg->IsBuildingAllowedAt(PlotCentre));
            T->TestFalse(TEXT("no combat in the Creator Plot"), Reg->IsCombatAllowedAt(PlotCentre));
        }
        T->TestFalse(TEXT("no building outside the Concourse"), Reg->IsBuildingAllowedAt(FVector(0, 0, -100000)));
        return true;
    });

    // 3. The plaza is walkable: hold W for half a second.
    Steps.Add([T, S](int32 Frame)
    {
        APlayerController* Controller = PC();
        if (!T->TestNotNull(TEXT("player controller"), Controller))
        {
            return true;
        }
        if (Frame == 0)
        {
            Controller->SetControlRotation(FRotator::ZeroRotator);
            Controller->InputKey(FInputKeyEventArgs::CreateSimulated(EKeys::W, IE_Pressed, 1.0f, 1));
        }
        if (Frame < 30)
        {
            return false;
        }
        Controller->InputKey(FInputKeyEventArgs::CreateSimulated(EKeys::W, IE_Released, 0.0f, 1));
        const float Travel = (Character()->GetActorLocation() - S->Start).X;
        T->TestTrue(FString::Printf(TEXT("walked north across the plaza (%.0f cm)"), Travel), Travel > 50.0f);
        return true;
    });

    // 4. Walking into the Regolith gate raises the portal event.
    Steps.Add([T, S](int32 Frame)
    {
        UNexusZoneRegistry* Reg = Registry();
        ACharacter* Char = Character();
        if (!Reg || !Char)
        {
            T->AddError(TEXT("registry or character missing for the portal check"));
            return true;
        }
        if (Frame == 0)
        {
            S->PortalHandle = Reg->OnPortalEnteredNative.AddLambda([S](APawn*, ANexusZoneVolume* Portal)
            {
                S->PortalRealmsEntered.Add(Portal->DestinationRealm);
            });
            for (const ANexusZoneVolume* Portal : Reg->GetZonesOfKind(ENexusZoneKind::Portal))
            {
                if (Portal->DestinationRealm == FName(TEXT("Regolith")))
                {
                    // Stand just in front of the gate, then step through it.
                    const FVector Gate = Portal->GetActorLocation();
                    const FVector Out = Portal->GetActorForwardVector();
                    Char->SetActorLocation(FVector(Gate.X, Gate.Y, S->Start.Z) - Out * 600.0, false, nullptr,
                                           ETeleportType::TeleportPhysics);
                    Char->SetActorLocation(FVector(Gate.X, Gate.Y, S->Start.Z + 150.0), false, nullptr,
                                           ETeleportType::TeleportPhysics);
                }
            }
            return false;
        }
        if (Frame < 5)
        {
            return false;
        }
        Reg->OnPortalEnteredNative.Remove(S->PortalHandle);
        T->TestEqual(TEXT("portal events raised"), S->PortalRealmsEntered.Num(), 1);
        if (S->PortalRealmsEntered.Num() > 0)
        {
            T->TestEqual(TEXT("portal destination"), S->PortalRealmsEntered[0], FName(TEXT("Regolith")));
        }
        return true;
    });

    ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(MapPath));
    ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
    ADD_LATENT_AUTOMATION_COMMAND(FWaitLatentCommand(1.0f));
    ADD_LATENT_AUTOMATION_COMMAND(FRunStepsCommand(this, MoveTemp(Steps)));
    ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
    return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
