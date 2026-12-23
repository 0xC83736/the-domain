// Shared PIE helpers for the realm travel tests (RegolithRoundTripTest,
// RegolithDigPersistsTest): find the player, the registry and gates, walk
// through a gate, wait for travel to land, and run per-frame test steps
// that survive map travel.

#pragma once

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Editor.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "Misc/AutomationTest.h"
#include "NexusRealmManifest.h"
#include "NexusZoneRegistry.h"
#include "NexusZoneVolume.h"

namespace RealmTravelTest
{
    inline const TCHAR* ConcourseMap = TEXT("/Game/Maps/L_Concourse");

    inline UWorld* PIEWorld() { return GEditor ? GEditor->PlayWorld.Get() : nullptr; }

    inline APlayerController* PC()
    {
        UWorld* World = PIEWorld();
        return World ? World->GetFirstPlayerController() : nullptr;
    }

    inline ACharacter* Character()
    {
        APlayerController* Controller = PC();
        return Controller ? Cast<ACharacter>(Controller->GetPawn()) : nullptr;
    }

    inline UNexusZoneRegistry* Registry() { return UNexusZoneRegistry::Get(PIEWorld()); }

    inline FName RealmId()
    {
        const UNexusZoneRegistry* Reg = Registry();
        return Reg && Reg->GetRealm() ? Reg->GetRealm()->RealmId : NAME_None;
    }

    inline ANexusZoneVolume* PortalTo(FName Realm)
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
    inline void WalkInto(ACharacter* Char, const ANexusZoneVolume* Portal)
    {
        const FVector Gate = Portal->GetActorLocation();
        const FVector Out = Portal->GetActorForwardVector();
        const double Z = Char->GetActorLocation().Z;
        Char->SetActorLocation(FVector(Gate.X, Gate.Y, Z) - Out * 600.0, false, nullptr, ETeleportType::TeleportPhysics);
        Char->SetActorLocation(FVector(Gate.X, Gate.Y, Z + 50.0), false, nullptr, ETeleportType::TeleportPhysics);
    }

    /** Waits for travel into Map to finish and the player to stand on its ground. */
    inline bool ArrivedIn(FAutomationTestBase* Test, const TCHAR* Map, int32 Frame)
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
    inline bool IsIn(const TCHAR* Map)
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

#endif // WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
