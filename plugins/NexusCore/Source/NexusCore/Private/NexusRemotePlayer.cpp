#include "NexusRemotePlayer.h"

#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "NexusAvatarComponent.h"

void UNexusRemoteMovementComponent::ApplyRemoteState(const FVector& InVelocity, bool bAirborne)
{
    Velocity = InVelocity;
    // What the animation Blueprint takes for "trying to move".
    const FVector Planar(InVelocity.X, InVelocity.Y, 0.0);
    Acceleration = Planar.SizeSquared() > 1.0 ? Planar.GetSafeNormal() * GetMaxAcceleration() : FVector::ZeroVector;
    const EMovementMode Mode = bAirborne ? MOVE_Falling : MOVE_Walking;
    if (MovementMode != Mode)
    {
        SetMovementMode(Mode);
    }
}

void UNexusRemoteMovementComponent::TickComponent(float, ELevelTick, FActorComponentTickFunction*)
{
    // No simulation: the server's snapshots move this character.
}

ANexusRemotePlayer::ANexusRemotePlayer(const FObjectInitializer& ObjectInitializer)
    : Super(ObjectInitializer.SetDefaultSubobjectClass<UNexusRemoteMovementComponent>(
          ACharacter::CharacterMovementComponentName))
{
    PrimaryActorTick.bCanEverTick = false;
    AutoPossessPlayer = EAutoReceiveInput::Disabled;
    AutoPossessAI = EAutoPossessAI::Disabled;
    AIControllerClass = nullptr;
    SpawnCollisionHandlingMethod = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

    // Others bump into them, but nothing they do pushes anything.
    GetCapsuleComponent()->SetCollisionProfileName(TEXT("Pawn"));
    GetCharacterMovement()->GravityScale = 0.f;

    // Same placement as the player's body (DomainCharacter): feet at the capsule bottom, facing +X.
    GetMesh()->SetRelativeLocationAndRotation(FVector(0.0, 0.0, -96.0), FRotator(0.0, -90.0, 0.0));
    GetMesh()->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::OnlyTickPoseWhenRendered;

    Avatar = CreateDefaultSubobject<UNexusAvatarComponent>(TEXT("Avatar"));
    Avatar->bLoadProfile = false;
}

void ANexusRemotePlayer::CopyLookFrom(const ACharacter* Template)
{
    if (!Template)
    {
        return;
    }
    if (const USkeletalMeshComponent* From = Template->GetMesh())
    {
        GetMesh()->SetSkeletalMeshAsset(From->GetSkeletalMeshAsset());
        GetMesh()->SetAnimInstanceClass(From->AnimClass);
    }
    if (const UNexusAvatarComponent* From = Template->FindComponentByClass<UNexusAvatarComponent>())
    {
        Avatar->MannyMesh = From->MannyMesh;
        Avatar->QuinnMesh = From->QuinnMesh;
        Avatar->ShellMaterial = From->ShellMaterial;
        Avatar->GlowMaterial = From->GlowMaterial;
    }
}

void ANexusRemotePlayer::ApplyState(const FVector& Location, const FVector& Velocity, float Yaw, bool bAirborne)
{
    SetActorLocationAndRotation(Location, FRotator(0.0, Yaw, 0.0), false, nullptr, ETeleportType::TeleportPhysics);
    if (UNexusRemoteMovementComponent* Move = Cast<UNexusRemoteMovementComponent>(GetCharacterMovement()))
    {
        Move->ApplyRemoteState(Velocity, bAirborne);
    }
}

bool ANexusRemotePlayer::ApplyLook(uint64 Hash, TConstArrayView<uint8> Block)
{
    AppliedLook = Hash; // even if unreadable: no point trying it again
    FNexusAvatarAppearance Look;
    if (!FNexusAvatarAppearance::FromBlock(Block, Look))
    {
        return false;
    }
    Avatar->SetAppearance(Look);
    return true;
}
