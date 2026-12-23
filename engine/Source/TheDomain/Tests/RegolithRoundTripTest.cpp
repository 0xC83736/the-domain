// The first realm round trip, in PIE: start in the Concourse, walk through the
// Regolith gate, arrive in /Game/Maps/L_Regolith in front of its return gate
// with the realm manifest applied (0.17 g, the dig site open for building),
// jump on the Moon, then walk back through the return gate and arrive in the
// Concourse in front of the Regolith gate at normal gravity.
//
// Run headless:
//   UnrealEditor-Cmd.exe TheDomain.uproject -ExecCmds="Automation RunTests TheDomain.World.RegolithRoundTrip; Quit"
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
#include "NexusRealmManifest.h"
#include "NexusZoneRegistry.h"
#include "NexusZoneVolume.h"
#include "PhysicsEngine/PhysicsSettings.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"

namespace RegolithTest
{
    static const TCHAR* ConcourseMap = TEXT("/Game/Maps/L_Concourse");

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

    FName RealmId()
    {
        const UNexusZoneRegistry* Reg = Registry();
        return Reg && Reg->GetRealm() ? Reg->GetRealm()->RealmId : NAME_None;
    }

    ANexusZoneVolume* PortalTo(FName Realm)
    {
        if (UNexusZoneRegistry* Reg = Registry())
        {
            for (ANexusZoneVolume* Portal : Reg->GetZonesOfKind(ENexusZoneKind::Portal))
            {
                if (Portal->DestinationRealm == Realm)
                {
                    return Portal;
                }
            }
        }
        return nullptr;
    }

    /** Stands the character just in front of the portal, then steps it through. */
    void WalkInto(ACharacter* Char, const ANexusZoneVolume* Portal)
    {
        const FVector Gate = Portal->GetActorLocation();
        const FVector Out = Portal->GetActorForwardVector();
        const double Z = Char->GetActorLocation().Z;
        Char->SetActorLocation(FVector(Gate.X, Gate.Y, Z) - Out * 600.0, false, nullptr, ETeleportType::TeleportPhysics);
        Char->SetActorLocation(FVector(Gate.X, Gate.Y, Z + 50.0), false, nullptr, ETeleportType::TeleportPhysics);
    }

    /** Waits for travel into Map to finish and the player to stand on its ground. */
    bool ArrivedIn(FAutomationTestBase* Test, const TCHAR* Map, int32 Frame)
    {
        UWorld* World = PIEWorld();
        ACharacter* Char = Character();
        if (World && World->GetMapName().Contains(Map) && Char && Char->GetCharacterMovement()->IsMovingOnGround())
        {
            return true;
        }
        if (Frame > 1800)
        {
            Test->AddError(FString::Printf(TEXT("never arrived in %s (now in %s)"), Map,
                                           World ? *World->GetMapName() : TEXT("no world")));
            return true;
        }
        return false;
    }

    /** True if the player is in Map with a character to test. */
    bool IsIn(const TCHAR* Map)
    {
        UWorld* World = PIEWorld();
        return World && World->GetMapName().Contains(Map) && Character();
    }

    using FStep = TFunction<bool(int32 /*FrameInStep*/)>;

    /** Runs per-frame steps; each returns true when done. Survives map travel. */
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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRegolithRoundTripTest, "TheDomain.World.RegolithRoundTrip",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FRegolithRoundTripTest::RunTest(const FString& Parameters)
{
    using namespace RegolithTest;

    struct FState
    {
        float EarthGravity = 0.f;
        float JumpZVelocity = 0.f;
        double GroundZ = 0.0;
        double ApexZ = 0.0;
        bool bLeftGround = false;
    };
    TSharedRef<FState> S = MakeShared<FState>();
    FAutomationTestBase* T = this;
    TArray<FStep> Steps;

    // 1. Concourse: the player lands, the realm is applied at Earth gravity.
    Steps.Add([T, S](int32 Frame)
    {
        if (!ArrivedIn(T, TEXT("L_Concourse"), Frame) || Frame < 10)
        {
            return false;
        }
        if (!IsIn(TEXT("L_Concourse")))
        {
            return true; // ArrivedIn logged the error
        }
        S->EarthGravity = UPhysicsSettings::Get()->DefaultGravityZ;
        T->TestEqual(TEXT("Concourse realm"), RealmId(), FName(TEXT("Concourse")));
        T->TestEqual(TEXT("Concourse gravity"), PIEWorld()->GetGravityZ(), S->EarthGravity, 1.f);
        S->JumpZVelocity = Character()->GetCharacterMovement()->JumpZVelocity;
        T->TestTrue(TEXT("Regolith manifest is found by id"),
                    UNexusRealmManifest::FindByRealmId(TEXT("Regolith")) != nullptr);
        return true;
    });

    // 2. Walk through the Regolith gate.
    Steps.Add([T](int32)
    {
        const ANexusZoneVolume* Gate = PortalTo(TEXT("Regolith"));
        if (T->TestNotNull(TEXT("Concourse gate to Regolith"), Gate) && Character())
        {
            WalkInto(Character(), Gate);
        }
        return true;
    });

    // 3. Regolith: arrive in front of the return gate, with the manifest applied.
    Steps.Add([T, S](int32 Frame)
    {
        if (!ArrivedIn(T, TEXT("L_Regolith"), Frame) || Frame < 10)
        {
            return false;
        }
        if (!IsIn(TEXT("L_Regolith")))
        {
            return true; // ArrivedIn logged the error
        }
        UNexusZoneRegistry* Reg = Registry();
        ACharacter* Char = Character();
        if (!Reg || !Char)
        {
            T->AddError(TEXT("registry or character missing in Regolith"));
            return true;
        }
        T->TestEqual(TEXT("Regolith realm"), RealmId(), FName(TEXT("Regolith")));
        T->TestEqual(TEXT("Regolith gravity is 0.17 g"), PIEWorld()->GetGravityZ(), S->EarthGravity * 0.17f, 1.f);
        T->TestEqual(TEXT("Regolith air control"), Char->GetCharacterMovement()->AirControl, 0.5f, 0.001f);
        T->TestEqual(TEXT("Regolith jump speed is scaled by 0.6"), Char->GetCharacterMovement()->JumpZVelocity,
                     S->JumpZVelocity * 0.6f, 0.01f);

        const FVector Here = Char->GetActorLocation();
        if (const ANexusZoneVolume* Back = PortalTo(TEXT("Concourse")); T->TestNotNull(TEXT("return gate"), Back))
        {
            const double Distance = FVector::Dist2D(Here, Back->GetActorLocation());
            T->AddInfo(FString::Printf(TEXT("Arrived %.0f cm from the return gate"), Distance));
            T->TestTrue(FString::Printf(TEXT("arrived in front of the return gate (%.0f cm away)"), Distance),
                        Distance > 300.0 && Distance < 1500.0);
        }
        T->TestFalse(TEXT("no building at the arrival point"), Reg->IsBuildingAllowedAt(Here));
        T->TestFalse(TEXT("no combat at the arrival point"), Reg->IsCombatAllowedAt(Here));
        const TArray<ANexusZoneVolume*> Sites = Reg->GetZonesOfKind(ENexusZoneKind::Sandbox);
        if (T->TestEqual(TEXT("Regolith sandbox zones"), Sites.Num(), 1))
        {
            T->TestTrue(TEXT("building allowed in the dig site"),
                        Reg->IsBuildingAllowedAt(Sites[0]->GetActorLocation()));
        }
        T->TestFalse(TEXT("realm default rules: no combat outside every zone"),
                     Reg->IsCombatAllowedAt(FVector(0, 0, -100000)));
        S->GroundZ = S->ApexZ = Here.Z;
        return true;
    });

    // 4. Jump: at 0.17 g the jump peaks far higher than it would on Earth.
    Steps.Add([T, S](int32 Frame)
    {
        APlayerController* Controller = PC();
        ACharacter* Char = Character();
        if (!Controller || !Char)
        {
            T->AddError(TEXT("player missing for the jump"));
            return true;
        }
        if (Frame == 0)
        {
            Controller->InputKey(FInputKeyEventArgs::CreateSimulated(EKeys::SpaceBar, IE_Pressed, 1.0f, 1));
        }
        else if (Frame == 3)
        {
            Controller->InputKey(FInputKeyEventArgs::CreateSimulated(EKeys::SpaceBar, IE_Released, 0.0f, 1));
        }
        UCharacterMovementComponent* Move = Char->GetCharacterMovement();
        S->ApexZ = FMath::Max(S->ApexZ, Char->GetActorLocation().Z);
        S->bLeftGround |= Move->IsFalling();
        const bool bLanded = S->bLeftGround && Move->IsMovingOnGround();
        if (!bLanded && Frame < 1800)
        {
            return false;
        }
        const double Earth = FMath::Square(Move->JumpZVelocity) / (2.0 * FMath::Abs(S->EarthGravity));
        const double Height = S->ApexZ - S->GroundZ;
        T->AddInfo(FString::Printf(TEXT("Moon jump: %.0f cm high (%.0f cm on Earth)"), Height, Earth));
        T->TestTrue(TEXT("the jump left the ground"), S->bLeftGround);
        T->TestTrue(FString::Printf(TEXT("moon jump peaked at %.0f cm (Earth: %.0f cm)"), Height, Earth),
                    Height > Earth * 3.0);
        return true;
    });

    // 5. Walk back through the return gate.
    Steps.Add([T](int32 Frame)
    {
        if (Frame < 10)
        {
            return false; // settle after landing
        }
        const ANexusZoneVolume* Gate = PortalTo(TEXT("Concourse"));
        if (T->TestNotNull(TEXT("Regolith gate to the Concourse"), Gate) && Character())
        {
            WalkInto(Character(), Gate);
        }
        return true;
    });

    // 6. Concourse again: in front of the Regolith gate, at Earth gravity.
    Steps.Add([T, S](int32 Frame)
    {
        if (!ArrivedIn(T, TEXT("L_Concourse"), Frame) || Frame < 10)
        {
            return false;
        }
        if (!IsIn(TEXT("L_Concourse")))
        {
            return true; // ArrivedIn logged the error
        }
        T->TestEqual(TEXT("back in the Concourse realm"), RealmId(), FName(TEXT("Concourse")));
        T->TestEqual(TEXT("Concourse gravity restored"), PIEWorld()->GetGravityZ(), S->EarthGravity, 1.f);
        T->TestEqual(TEXT("jump speed unchanged"), Character()->GetCharacterMovement()->JumpZVelocity,
                     S->JumpZVelocity, 0.01f);
        if (const ANexusZoneVolume* Gate = PortalTo(TEXT("Regolith")); T->TestNotNull(TEXT("Regolith gate"), Gate))
        {
            const double Distance = FVector::Dist2D(Character()->GetActorLocation(), Gate->GetActorLocation());
            T->AddInfo(FString::Printf(TEXT("Arrived %.0f cm from the Regolith gate"), Distance));
            T->TestTrue(FString::Printf(TEXT("arrived in front of the Regolith gate (%.0f cm away)"), Distance),
                        Distance > 300.0 && Distance < 1500.0);
        }
        return true;
    });

    ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(ConcourseMap));
    ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
    ADD_LATENT_AUTOMATION_COMMAND(FWaitLatentCommand(1.0f));
    ADD_LATENT_AUTOMATION_COMMAND(FRunStepsCommand(this, MoveTemp(Steps)));
    ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
    return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
