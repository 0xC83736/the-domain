// The realm server's character mover (core/nexus_physics, ADR-012) must
// agree with Unreal's UCharacterMovementComponent, or the server would
// correct players who did nothing wrong. In PIE on the Concourse, this
// drives the player's character through scripted walks (across the plaza,
// off and back onto its 20 cm edge, along a shop wall, up the skywalk ramp,
// off the skywalk deck, a long jump in Regolith's moon gravity) while
// stepping the Rust mover with the same input, against the Concourse's
// exported collision. The movement component is
// ticked by hand at 60 Hz so both see the same time steps.
//
// Two measures, per scenario:
//   - one step: Rust stepped from Unreal's state each frame, compared with
//     where Unreal got to. This is what the server does with a client's
//     reports, so it must be close.
//   - free run: Rust stepping on its own for the whole script. Small
//     differences add up, so this is looser.
//
// Run with:
//   UnrealEditor-Cmd.exe TheDomain.uproject -ExecCmds="Automation RunTests TheDomain.Physics.MatchesUnreal; Quit"

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Components/CapsuleComponent.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Misc/FileHelper.h"
#include "NexusCollisionExport.h"
#include "NexusPhysicsFFI.h"
#include "RealmTravelTestHelpers.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"

namespace PhysicsMatchesUnrealTest
{
    using namespace RealmTravelTest;

    constexpr float Dt = 1.f / 60.f;
    constexpr int32 SettleFrames = 90;

    /** Most a single step may differ by, cm. */
    constexpr double OneStepTolerance = 1.0;
    /** Most a whole free run may drift by, cm. */
    constexpr double FreeRunTolerance = 5.0;

    struct FSegment
    {
        int32 Frames;
        FVector2D Direction;
        bool bJump = false;
    };

    struct FScenario
    {
        const TCHAR* Name;
        FVector Start;
        TArray<FSegment> Script;
        /** Regolith's moon gravity and jump, on the Concourse's ground. */
        float GravityScale = 1.f;
        float JumpScale = 1.f;
    };

    TArray<FScenario> Scenarios()
    {
        return {
            {TEXT("plaza"), FVector(1000, -1000, 200),
             {{90, {1, 0}}, {30, {0, 1}}, {60, {0.7071, 0.7071}, true}, {60, {0, 0}}}},
            {TEXT("plaza edge"), FVector(2600, 0, 200), {{90, {1, 0}}, {30, {0, 0}}, {100, {-1, 0}}, {40, {0, 0}}}},
            {TEXT("shop wall"), FVector(-3500, -1500, 200), {{120, {-0.6, -0.8}}, {40, {0, 0}}}},
            {TEXT("skywalk ramp"), FVector(0, 3000, 200), {{240, {0, 1}}, {40, {0, 0}}}},
            {TEXT("off the deck"), FVector(-800, 6200, 1200), {{120, {-1, 0}}, {60, {0, 0}}}},
            {TEXT("moon jump"), FVector(1000, -1000, 200), {{20, {1, 0}}, {330, {1, 0}, true}, {60, {0, 0}}}, 0.17f, 0.6f},
        };
    }

    NexusMoveParams ParamsOf(const ACharacter* Char)
    {
        const UCharacterMovementComponent* M = Char->GetCharacterMovement();
        NexusMoveParams P;
        nexus_physics_default_params(&P);
        P.CapsuleRadius = Char->GetCapsuleComponent()->GetScaledCapsuleRadius();
        P.CapsuleHalfHeight = Char->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
        P.MaxWalkSpeed = M->MaxWalkSpeed;
        P.MaxAcceleration = M->MaxAcceleration;
        P.BrakingDecelerationWalking = M->BrakingDecelerationWalking;
        P.BrakingDecelerationFalling = M->BrakingDecelerationFalling;
        P.GroundFriction = M->GroundFriction;
        P.BrakingFrictionFactor = M->BrakingFrictionFactor;
        P.FallingLateralFriction = M->FallingLateralFriction;
        P.AirControl = M->AirControl;
        P.AirControlBoostMultiplier = M->AirControlBoostMultiplier;
        P.AirControlBoostVelocityThreshold = M->AirControlBoostVelocityThreshold;
        P.JumpZVelocity = M->JumpZVelocity;
        P.GravityZ = M->GetGravityZ();
        P.MaxStepHeight = M->MaxStepHeight;
        P.WalkableFloorZ = M->GetWalkableFloorZ();
        return P;
    }

    NexusCharacterState StateOf(const ACharacter* Char)
    {
        const FVector P = Char->GetActorLocation();
        const FVector V = Char->GetCharacterMovement()->Velocity;
        return {{float(P.X), float(P.Y), float(P.Z)},
                {float(V.X), float(V.Y), float(V.Z)},
                uint8_t(Char->GetCharacterMovement()->IsFalling() ? 1 : 0)};
    }

    FVector PosOf(const NexusCharacterState& S) { return FVector(S.Position[0], S.Position[1], S.Position[2]); }

    struct FRun
    {
        NexusCollisionWorld* World = nullptr;
        int32 Scenario = 0;
        int32 Frame = 0;
        NexusMoveParams Params{};
        NexusCharacterState Free{};
        double WorstOneStep = 0.0;
        int32 WorstOneStepFrame = 0;
        FString WorstOneStepAt;
        double WorstDrift = 0.0;
        float BaseGravityScale = 1.f;
        float BaseJumpZVelocity = 0.f;
        /** Frames that differed noticeably, logged so far this scenario. */
        int32 Noted = 0;

        ~FRun() { nexus_physics_world_free(World); }
    };

    /** Ticks Unreal's movement by hand for one frame of input. */
    void TickUnreal(ACharacter* Char, const FSegment& Seg)
    {
        UCharacterMovementComponent* Move = Char->GetCharacterMovement();
        if (!Seg.Direction.IsZero())
        {
            Char->AddMovementInput(FVector(Seg.Direction.X, Seg.Direction.Y, 0.0), 1.f, /*bForce=*/true);
        }
        if (Seg.bJump)
        {
            Char->Jump();
        }
        Move->TickComponent(Dt, LEVELTICK_All, &Move->PrimaryComponentTick);
        Char->StopJumping();
    }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPhysicsMatchesUnrealTest, "TheDomain.Physics.MatchesUnreal",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FPhysicsMatchesUnrealTest::RunTest(const FString& Parameters)
{
    using namespace PhysicsMatchesUnrealTest;

    FString Json;
    const FString Path = UNexusCollisionExport::CollisionFilePath(TEXT("Concourse"));
    if (!TestTrue(TEXT("collision file: ") + Path, FFileHelper::LoadFileToString(Json, *Path)))
    {
        return true;
    }
    const FTCHARToUTF8 Utf8(*Json);
    TSharedRef<FRun> R = MakeShared<FRun>();
    R->World = nexus_physics_world_from_json(reinterpret_cast<const uint8_t*>(Utf8.Get()), Utf8.Length());
    if (!TestNotNull(TEXT("collision loads"), R->World))
    {
        return true;
    }

    FAutomationTestBase* T = this;
    const TArray<FScenario> All = Scenarios();
    TArray<FStep> Steps;
    Steps.Add([](int32 Frame) { return IsIn(TEXT("L_Concourse")) || Frame > 600; });
    Steps.Add([T, R, All](int32)
    {
        ACharacter* Char = Character();
        if (!Char)
        {
            T->AddError(TEXT("no character"));
            return true;
        }
        UCharacterMovementComponent* Move = Char->GetCharacterMovement();
        Move->SetComponentTickEnabled(false);

        const FScenario& Sc = All[R->Scenario];
        int32 Total = 0;
        for (const FSegment& Seg : Sc.Script)
        {
            Total += Seg.Frames;
        }

        // Drop in and settle with Unreal alone, then start Rust from there.
        if (R->Frame == 0)
        {
            Char->SetActorLocation(Sc.Start, false, nullptr, ETeleportType::TeleportPhysics);
            Move->Velocity = FVector::ZeroVector;
            Move->SetMovementMode(MOVE_Falling);
            if (R->Scenario == 0)
            {
                R->BaseGravityScale = Move->GravityScale;
                R->BaseJumpZVelocity = Move->JumpZVelocity;
            }
            Move->GravityScale = R->BaseGravityScale * Sc.GravityScale;
            Move->JumpZVelocity = R->BaseJumpZVelocity * Sc.JumpScale;
            R->Params = ParamsOf(Char);
            R->WorstOneStep = R->WorstDrift = 0.0;
            R->WorstOneStepAt.Reset();
            R->Noted = 0;
        }
        if (R->Frame < SettleFrames)
        {
            TickUnreal(Char, {1, FVector2D::ZeroVector});
            if (++R->Frame == SettleFrames)
            {
                T->TestFalse(FString(Sc.Name) + TEXT(": settled on the ground"), Move->IsFalling());
                R->Free = StateOf(Char);
            }
            return false;
        }

        // Find this frame's input.
        int32 At = R->Frame - SettleFrames;
        const FSegment* Seg = nullptr;
        bool bFirstOfSegment = false;
        for (const FSegment& S : Sc.Script)
        {
            if (At < S.Frames)
            {
                Seg = &S;
                bFirstOfSegment = At == 0;
                break;
            }
            At -= S.Frames;
        }
        check(Seg);
        FSegment Now = *Seg;
        Now.bJump = Seg->bJump && bFirstOfSegment;
        const NexusMoveInput Input{{float(Now.Direction.X), float(Now.Direction.Y)}, uint8_t(Now.bJump ? 1 : 0)};

        NexusCharacterState One = StateOf(Char);
        TickUnreal(Char, Now);
        const FVector Unreal = Char->GetActorLocation();

        nexus_physics_step(R->World, &R->Params, &One, &Input, Dt);
        nexus_physics_step(R->World, &R->Params, &R->Free, &Input, Dt);
        const double OneStep = FVector::Dist(PosOf(One), Unreal);
        if (OneStep > 0.5 && R->Noted < 12)
        {
            ++R->Noted;
            T->AddInfo(FString::Printf(TEXT("%s frame %d: %.2f cm apart, Unreal %s v %s, Rust %s v (%.1f %.1f %.1f)"),
                                       Sc.Name, R->Frame - SettleFrames, OneStep, *Unreal.ToCompactString(),
                                       *Move->Velocity.ToCompactString(), *PosOf(One).ToCompactString(),
                                       One.Velocity[0], One.Velocity[1], One.Velocity[2]));
        }
        if (OneStep > R->WorstOneStep)
        {
            R->WorstOneStep = OneStep;
            R->WorstOneStepFrame = R->Frame - SettleFrames;
            R->WorstOneStepAt = FString::Printf(TEXT("Unreal %s (%s), Rust %s (%s)"), *Unreal.ToCompactString(),
                                                Move->IsFalling() ? TEXT("falling") : TEXT("walking"),
                                                *PosOf(One).ToCompactString(),
                                                One.Mode ? TEXT("falling") : TEXT("walking"));
        }
        R->WorstDrift = FMath::Max(R->WorstDrift, FVector::Dist(PosOf(R->Free), Unreal));

        if (++R->Frame - SettleFrames < Total)
        {
            return false;
        }

        T->AddInfo(FString::Printf(TEXT("%s: one step worst %.2f cm at frame %d [%s]; free run worst %.2f cm, "
                                        "ends at Unreal %s / Rust %s"),
                                   Sc.Name, R->WorstOneStep, R->WorstOneStepFrame, *R->WorstOneStepAt,
                                   R->WorstDrift, *Unreal.ToCompactString(), *PosOf(R->Free).ToCompactString()));
        T->TestTrue(FString::Printf(TEXT("%s: one step within %.1f cm (worst %.2f)"), Sc.Name, OneStepTolerance,
                                    R->WorstOneStep),
                    R->WorstOneStep <= OneStepTolerance);
        T->TestTrue(FString::Printf(TEXT("%s: free run within %.0f cm (worst %.2f)"), Sc.Name, FreeRunTolerance,
                                    R->WorstDrift),
                    R->WorstDrift <= FreeRunTolerance);

        R->Frame = 0;
        if (++R->Scenario < All.Num())
        {
            return false;
        }
        Move->GravityScale = R->BaseGravityScale;
        Move->JumpZVelocity = R->BaseJumpZVelocity;
        Move->SetComponentTickEnabled(true);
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
