#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "NexusRemotePlayer.generated.h"

class UNexusAvatarComponent;

/**
 * Movement for a remote player: it simulates nothing. The realm server's
 * snapshots place the character (ADR-010); this only holds the velocity,
 * acceleration and walking or falling mode the animation Blueprint reads.
 */
UCLASS()
class NEXUSCORE_API UNexusRemoteMovementComponent : public UCharacterMovementComponent
{
    GENERATED_BODY()

public:
    void ApplyRemoteState(const FVector& InVelocity, bool bAirborne);

    virtual void TickComponent(float DeltaTime, ELevelTick TickType,
                               FActorComponentTickFunction* ThisTickFunction) override;
};

/**
 * ANexusRemotePlayer
 *
 * Another player near this one, as UNexusNetSubsystem shows them: spawned
 * when they come into range, moved to where the interpolated snapshots put
 * them each frame, removed when they leave. It looks like the local
 * player's character (CopyLookFrom), wearing the player's own avatar once
 * their look has arrived (ApplyLook, ADR-011).
 */
UCLASS(NotBlueprintable)
class NEXUSCORE_API ANexusRemotePlayer : public ACharacter
{
    GENERATED_BODY()

public:
    ANexusRemotePlayer(const FObjectInitializer& ObjectInitializer);

    /** Who this is. */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Nexus|Net")
    int64 PlayerId = 0;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Nexus|Net")
    TObjectPtr<UNexusAvatarComponent> Avatar;

    /** Takes the body mesh, its animation and placement, and the avatar assets from Template. Call before BeginPlay. */
    void CopyLookFrom(const ACharacter* Template);

    /** Dresses the character in an appearance block (ToBlock's); Hash names it. False if unreadable (the look stays as it was). */
    bool ApplyLook(uint64 Hash, TConstArrayView<uint8> Block);

    /** The look hash last applied (0: the default avatar). */
    uint64 GetAppliedLook() const { return AppliedLook; }

    /** Puts the character at Location (capsule centre, world cm), facing Yaw, moving at Velocity. */
    void ApplyState(const FVector& Location, const FVector& Velocity, float Yaw, bool bAirborne);

private:
    uint64 AppliedLook = 0;
};
