// End-to-end check of the player controls: starts PIE on the default map,
// feeds simulated keyboard/mouse/gamepad key events through the real
// PlayerController -> Enhanced Input -> IMC_Default path, and asserts the
// character actually moves, looks, jumps and swaps cameras.
//
// Run headless:
//   UnrealEditor-Cmd.exe TheDomain.uproject -ExecCmds="Automation RunTests TheDomain.Player.Controls; Quit"
//       -unattended -nullrhi -nosplash
//
// Or in the editor: Tools -> Session Frontend -> Automation -> TheDomain.

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Camera/CameraComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "../DomainCharacter.h"
#include "Editor.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/PlayerController.h"
#include "InputCoreTypes.h"
#include "InputKeyEventArgs.h"
#include "Misc/AutomationTest.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"

namespace DomainControlsTest
{
    static const TCHAR* MapPath = TEXT("/Game/Maps/L_Sandbox");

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

    void Key(const FKey& InKey, EInputEvent Event, float Amount = 1.0f)
    {
        if (APlayerController* Controller = PC())
        {
            Controller->InputKey(FInputKeyEventArgs::CreateSimulated(InKey, Event, Amount, /*NumSamples*/ 1));
        }
    }

    UCameraComponent* CameraNamed(ACharacter* Char, const TCHAR* Name)
    {
        TInlineComponentArray<UCameraComponent*> Cameras(Char);
        for (UCameraComponent* Cam : Cameras)
        {
            if (Cam->GetName() == Name)
            {
                return Cam;
            }
        }
        return nullptr;
    }

    /** One step of the scripted session. Returns true once finished. */
    using FStep = TFunction<bool(int32 /*FrameInStep*/)>;

    class FRunStepsCommand : public IAutomationLatentCommand
    {
    public:
        FRunStepsCommand(FAutomationTestBase* InTest, TArray<FStep> InSteps)
            : Test(InTest), Steps(MoveTemp(InSteps))
        {
        }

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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDomainPlayerControlsTest, "TheDomain.Player.Controls",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FDomainPlayerControlsTest::RunTest(const FString& Parameters)
{
    using namespace DomainControlsTest;

    // Shared state between steps.
    struct FState
    {
        FVector StartLocation = FVector::ZeroVector;
        FRotator StartRotation = FRotator::ZeroRotator;
        float MaxZVelocity = 0.0f;
    };
    TSharedRef<FState> S = MakeShared<FState>();
    FAutomationTestBase* T = this;

    // Waits until the pawn is possessed and standing on the ground, then resets the view.
    auto Settle = [T, S](const TCHAR* Context)
    {
        return FStep([T, S, Context](int32 Frame)
        {
            ACharacter* Char = Character();
            const bool bReady = Char && Char->GetCharacterMovement()->IsMovingOnGround() &&
                                Char->GetVelocity().Size2D() < 1.0f && Frame > 10;
            if (bReady)
            {
                PC()->SetControlRotation(FRotator::ZeroRotator);
                S->StartLocation = Char->GetActorLocation();
                S->StartRotation = PC()->GetControlRotation();
                return true;
            }
            if (Frame > 600)
            {
                T->AddError(FString::Printf(TEXT("[%s] character never possessed/landed"), Context));
                return true;
            }
            return false;
        });
    };

    // Holds a key for N frames, then releases it and checks the displacement
    // in control-yaw space: Forward/Right expected sign (+1/-1/0).
    auto HoldMove = [T, S](FKey InKey, float Amount, bool bAxis, int32 ExpectFwd, int32 ExpectRight, const TCHAR* Label)
    {
        return FStep([=](int32 Frame)
        {
            constexpr int32 HoldFrames = 30;
            if (Frame == 0 || (bAxis && Frame < HoldFrames))
            {
                Key(InKey, bAxis ? IE_Axis : IE_Pressed, Amount);
            }
            if (Frame < HoldFrames)
            {
                return false;
            }
            Key(InKey, bAxis ? IE_Axis : IE_Released, bAxis ? 0.0f : 0.0f);

            ACharacter* Char = Character();
            if (!T->TestNotNull(Label, Char))
            {
                return true;
            }
            const FVector Delta = Char->GetActorLocation() - S->StartLocation;
            const FRotator Yaw(0.0f, S->StartRotation.Yaw, 0.0f);
            const float Fwd = FVector::DotProduct(Delta, FRotationMatrix(Yaw).GetUnitAxis(EAxis::X));
            const float Right = FVector::DotProduct(Delta, FRotationMatrix(Yaw).GetUnitAxis(EAxis::Y));
            constexpr float MinTravel = 50.0f;

            auto Check = [&](int32 Expect, float Value, const TCHAR* Axis)
            {
                const bool bOk = Expect > 0 ? Value > MinTravel : Expect < 0 ? Value < -MinTravel : FMath::Abs(Value) < MinTravel;
                T->TestTrue(FString::Printf(TEXT("%s: %s travel %.1f cm (expected sign %d)"), Label, Axis, Value, Expect), bOk);
            };
            Check(ExpectFwd, Fwd, TEXT("forward"));
            Check(ExpectRight, Right, TEXT("right"));
            return true;
        });
    };

    // Feeds a look axis for N frames and checks yaw/pitch moved the expected way.
    auto Look = [T, S](FKey InKey, float Amount, bool bHeldAxis, int32 ExpectYaw, int32 ExpectPitch, const TCHAR* Label)
    {
        return FStep([=](int32 Frame)
        {
            if (Frame == 0)
            {
                PC()->SetControlRotation(FRotator::ZeroRotator);
                S->StartRotation = FRotator::ZeroRotator;
            }
            constexpr int32 Frames = 10;
            if (Frame < Frames)
            {
                // Mouse deltas are per-frame; analog sticks hold their value.
                if (!bHeldAxis || Frame == 0)
                {
                    Key(InKey, IE_Axis, Amount);
                }
                return false;
            }
            if (bHeldAxis)
            {
                Key(InKey, IE_Axis, 0.0f);
            }

            const FRotator Now = PC()->GetControlRotation();
            const float DYaw = FRotator::NormalizeAxis(Now.Yaw - S->StartRotation.Yaw);
            const float DPitch = FRotator::NormalizeAxis(Now.Pitch - S->StartRotation.Pitch);
            auto Check = [&](int32 Expect, float Value, const TCHAR* Axis)
            {
                const bool bOk = Expect > 0 ? Value > 0.5f : Expect < 0 ? Value < -0.5f : FMath::Abs(Value) < 0.5f;
                T->TestTrue(FString::Printf(TEXT("%s: %s delta %.2f deg (expected sign %d)"), Label, Axis, Value, Expect), bOk);
            };
            Check(ExpectYaw, DYaw, TEXT("yaw"));
            Check(ExpectPitch, DPitch, TEXT("pitch"));
            return true;
        });
    };

    TArray<FStep> Steps;

    // --- Keyboard movement (relative to view yaw) ---
    Steps.Add(Settle(TEXT("spawn")));
    Steps.Add(HoldMove(EKeys::W, 1, false, +1, 0, TEXT("W")));
    Steps.Add(Settle(TEXT("after W")));
    Steps.Add(HoldMove(EKeys::S, 1, false, -1, 0, TEXT("S")));
    Steps.Add(Settle(TEXT("after S")));
    Steps.Add(HoldMove(EKeys::D, 1, false, 0, +1, TEXT("D")));
    Steps.Add(Settle(TEXT("after D")));
    Steps.Add(HoldMove(EKeys::A, 1, false, 0, -1, TEXT("A")));

    // --- Gamepad left stick movement ---
    Steps.Add(Settle(TEXT("after A")));
    Steps.Add(HoldMove(EKeys::Gamepad_LeftY, 1, true, +1, 0, TEXT("LeftStick up")));
    Steps.Add(Settle(TEXT("after LeftStick up")));
    Steps.Add(HoldMove(EKeys::Gamepad_LeftX, 1, true, 0, +1, TEXT("LeftStick right")));

    // --- Look: UE convention is +yaw = turn right, +pitch = look up ---
    Steps.Add(Settle(TEXT("before look")));
    Steps.Add(Look(EKeys::MouseX, +5, false, +1, 0, TEXT("Mouse right")));
    Steps.Add(Look(EKeys::MouseY, +5, false, 0, +1, TEXT("Mouse up")));
    Steps.Add(Look(EKeys::Gamepad_RightX, +1, true, +1, 0, TEXT("RightStick right")));
    Steps.Add(Look(EKeys::Gamepad_RightY, +1, true, 0, +1, TEXT("RightStick up")));

    // --- Jump: Space and gamepad face button ---
    for (const FKey& JumpKey : {EKeys::SpaceBar, EKeys::Gamepad_FaceButton_Bottom})
    {
        Steps.Add(Settle(TEXT("before jump")));
        Steps.Add([T, S, JumpKey](int32 Frame)
        {
            ACharacter* Char = Character();
            if (Frame == 0)
            {
                S->MaxZVelocity = 0.0f;
                Key(JumpKey, IE_Pressed);
            }
            if (Char)
            {
                S->MaxZVelocity = FMath::Max(S->MaxZVelocity, (float)Char->GetVelocity().Z);
            }
            if (Frame == 5)
            {
                Key(JumpKey, IE_Released, 0.0f);
            }
            if (Frame < 15)
            {
                return false;
            }
            T->TestTrue(FString::Printf(TEXT("Jump (%s): peak vertical velocity %.1f"), *JumpKey.ToString(), S->MaxZVelocity),
                        S->MaxZVelocity > 300.0f);
            return true;
        });
    }

    // --- Camera toggle (C), twice: into first person and back ---
    Steps.Add(Settle(TEXT("before toggle")));
    for (const bool bExpectFirstPerson : {true, false})
    {
        Steps.Add([T, bExpectFirstPerson](int32 Frame)
        {
            if (Frame == 0)
            {
                Key(EKeys::C, IE_Pressed);
                return false;
            }
            if (Frame == 1)
            {
                Key(EKeys::C, IE_Released, 0.0f);
                return false;
            }
            ACharacter* Char = Character();
            if (!T->TestNotNull(TEXT("character for camera toggle"), Char))
            {
                return true;
            }
            UCameraComponent* Follow = CameraNamed(Char, TEXT("FollowCamera"));
            UCameraComponent* FirstPerson = CameraNamed(Char, TEXT("FirstPersonCamera"));
            if (T->TestNotNull(TEXT("FollowCamera"), Follow) && T->TestNotNull(TEXT("FirstPersonCamera"), FirstPerson))
            {
                const TCHAR* Mode = bExpectFirstPerson ? TEXT("first person") : TEXT("third person");
                T->TestEqual(FString::Printf(TEXT("C -> %s: FirstPersonCamera active"), Mode), FirstPerson->IsActive(), bExpectFirstPerson);
                T->TestEqual(FString::Printf(TEXT("C -> %s: FollowCamera active"), Mode), Follow->IsActive(), !bExpectFirstPerson);
                T->TestEqual(FString::Printf(TEXT("C -> %s: body follows view yaw"), Mode), Char->bUseControllerRotationYaw, bExpectFirstPerson);
            }

            // Meshes: body visible to the owner only in third person, the
            // first-person copy only in first person; both have a mesh assigned.
            USkeletalMeshComponent* Body = Char->GetMesh();
            USkeletalMeshComponent* FPMesh = nullptr;
            TInlineComponentArray<USkeletalMeshComponent*> Meshes(Char);
            for (USkeletalMeshComponent* M : Meshes)
            {
                if (M->GetName() == TEXT("FirstPersonMesh"))
                {
                    FPMesh = M;
                }
            }
            const TCHAR* Mode = bExpectFirstPerson ? TEXT("first person") : TEXT("third person");
            if (T->TestNotNull(TEXT("FirstPersonMesh"), FPMesh))
            {
                T->TestNotNull(TEXT("Body has a skeletal mesh"), Body->GetSkeletalMeshAsset());
                T->TestNotNull(TEXT("FirstPersonMesh has a skeletal mesh"), FPMesh->GetSkeletalMeshAsset());
                T->TestNotNull(TEXT("Body has an anim instance"), Body->GetAnimInstance());
                T->TestNotNull(TEXT("FirstPersonMesh has an anim instance"), FPMesh->GetAnimInstance());
                T->TestTrue(TEXT("FirstPersonMesh has a head socket for the camera"), FPMesh->DoesSocketExist(TEXT("head")));
                T->TestEqual(FString::Printf(TEXT("%s: owner sees body"), Mode), !Body->bOwnerNoSee, !bExpectFirstPerson);
                T->TestEqual(FString::Printf(TEXT("%s: first-person mesh visible"), Mode), FPMesh->IsVisible(), bExpectFirstPerson);
            }
            return true;
        });
    }

    // --- First-person movement still works ---
    Steps.Add([](int32) { Key(EKeys::C, IE_Pressed); Key(EKeys::C, IE_Released, 0.0f); return true; });
    Steps.Add(Settle(TEXT("first person")));
    Steps.Add(HoldMove(EKeys::W, 1, false, +1, 0, TEXT("W (first person)")));
    Steps.Add([](int32) { Key(EKeys::C, IE_Pressed); Key(EKeys::C, IE_Released, 0.0f); return true; });

    // --- Respawn: a pawn spawned mid-game must still receive input ---
    Steps.Add([T](int32 Frame)
    {
        APlayerController* Controller = PC();
        if (!T->TestNotNull(TEXT("PlayerController for respawn"), Controller))
        {
            return true;
        }
        if (APawn* Old = Controller->GetPawn())
        {
            Controller->UnPossess();
            Old->Destroy();
        }
        AGameModeBase* GameMode = PIEWorld()->GetAuthGameMode();
        if (T->TestNotNull(TEXT("GameMode for respawn"), GameMode))
        {
            GameMode->RestartPlayer(Controller);
        }
        return true;
    });
    Steps.Add(Settle(TEXT("respawn")));
    Steps.Add(HoldMove(EKeys::W, 1, false, +1, 0, TEXT("W (after respawn)")));

    ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(MapPath));
    ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
    ADD_LATENT_AUTOMATION_COMMAND(FWaitLatentCommand(1.0f));
    ADD_LATENT_AUTOMATION_COMMAND(FRunStepsCommand(this, MoveTemp(Steps)));
    ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
    return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
