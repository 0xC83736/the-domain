#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "NexusRemoteNpc.generated.h"

class UAnimSequence;
class UCapsuleComponent;
class USkeletalMesh;
class USkeletalMeshComponent;
class UStaticMeshComponent;
class UTextRenderComponent;
class UMaterialInstanceDynamic;

/**
 * How one kind of enemy looks, keyed by the server's enemy id (EnemyDef's
 * enemy_id). The server never sends meshes or paths, only the id
 * (NpcSnapshot, ADR-031); this is the client-side half of ADR-032's
 * "enemy_id -> asset" table. Listed in UNexusNetSubsystem::NpcLooks
 * (Config=Game, so DefaultGame.ini can add or change one without a build).
 */
USTRUCT(BlueprintType)
struct NEXUSCORE_API FNexusNpcLook
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Npc")
    int32 EnemyId = 0;

    /** Shown over its head. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Npc")
    FText DisplayName;

    /** Its body; none shows the placeholder shape in PlaceholderColor. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Npc")
    TSoftObjectPtr<USkeletalMesh> Mesh;

    /** Looped while it lives. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Npc")
    TSoftObjectPtr<UAnimSequence> IdleAnim;

    /** Looped while it walks (the server moves it, ADR-039); none keeps Idle. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Npc")
    TSoftObjectPtr<UAnimSequence> WalkAnim;

    /** Played once when it strikes someone (ADR-039). */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Npc")
    TSoftObjectPtr<UAnimSequence> AttackAnim;

    /** Played once when it is hit. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Npc")
    TSoftObjectPtr<UAnimSequence> HitAnim;

    /** Played once when it dies, before it goes. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Npc")
    TSoftObjectPtr<UAnimSequence> DeathAnim;

    /** Scale of the mesh. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Npc", meta = (ClampMin = "0.01"))
    float MeshScale = 1.f;

    /** Yaw that turns the mesh to face +X. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Npc")
    float MeshYaw = 0.f;

    /** How tall it stands, cm: where the name and health bar float. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Npc", meta = (ClampMin = "10.0"))
    float Height = 120.f;

    /** Radius of what weapons hit, cm (its height is Height). */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Npc", meta = (ClampMin = "10.0"))
    float HitRadius = 45.f;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Npc")
    FLinearColor PlaceholderColor = FLinearColor(0.9f, 0.25f, 0.05f);
};

/**
 * ANexusRemoteNpc
 *
 * An NPC near this player, as the realm server reports it (ADR-031):
 * spawned by UNexusNetSubsystem when it comes into range, put on the ground
 * under the server's position, with its name and a health bar over its head,
 * removed when it leaves range and played out (death animation) when the
 * server says it died. The server walks it a few steps a second (ADR-039):
 * it glides between them, facing the way it goes, walking, and plays its
 * attack when the server says it struck. It decides nothing: health,
 * position and attacks are the server's. Looks come from an FNexusNpcLook; an enemy with no look, or
 * whose mesh can't load, shows as a coloured placeholder.
 */
UCLASS(NotBlueprintable)
class NEXUSCORE_API ANexusRemoteNpc : public AActor
{
    GENERATED_BODY()

public:
    ANexusRemoteNpc();

    /** The server's instance id. */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Nexus|Net")
    int64 InstanceId = 0;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Nexus|Net")
    int32 EnemyId = 0;

    /**
     * What weapons hit (Pawn profile, like a character). A hit on it is sent
     * to the server to resolve (UNexusWeaponComponent); nothing is decided here.
     */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Nexus|Net")
    TObjectPtr<UCapsuleComponent> Hitbox;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Nexus|Net")
    TObjectPtr<USkeletalMeshComponent> Body;

    /** Shown when there is no mesh. */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Nexus|Net")
    TObjectPtr<UStaticMeshComponent> Placeholder;

    /** Holds the name and health bar over its head, turned to the camera. */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Nexus|Net")
    TObjectPtr<USceneComponent> Overhead;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Nexus|Net")
    TObjectPtr<UTextRenderComponent> NameTag;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Nexus|Net")
    TObjectPtr<UStaticMeshComponent> HealthBack;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Nexus|Net")
    TObjectPtr<UStaticMeshComponent> HealthFill;

    /** Dresses it (Look may be null: the placeholder). Call before or after spawning. */
    void ApplyLook(const FNexusNpcLook* Look);

    /** The server's latest: position (world cm; put on the ground below) and health, 0..1. */
    void ApplyState(const FVector& ServerLocation, float HealthFraction);

    /** The server says it died: plays the death animation, then destroys it. */
    void PlayDeath();

    /** The server says it struck Target (may be null): turns to them and plays the attack. */
    void PlayAttack(const AActor* Target);

    /** Whether it is walking (the server moved it lately). */
    UFUNCTION(BlueprintPure, Category = "Nexus|Net")
    bool IsWalking() const { return bWalking; }

    /** How many attacks it has played. */
    int32 GetAttackCount() const { return Attacks; }

    UFUNCTION(BlueprintPure, Category = "Nexus|Net")
    float GetHealthFraction() const { return Health; }

    UFUNCTION(BlueprintPure, Category = "Nexus|Net")
    bool IsDying() const { return bDying; }

    /** Radius of the hitbox, cm. */
    float GetHitRadius() const;

    /** True if it shows a real mesh, not the placeholder. */
    UFUNCTION(BlueprintPure, Category = "Nexus|Net")
    bool HasMesh() const;

    virtual void Tick(float DeltaSeconds) override;

private:
    /** Where the ground is under Location (Location itself if there's none near). */
    FVector GroundBelow(const FVector& Location) const;
    /** Loops Idle or Walk, whichever it should be doing, unless a one-shot is playing. */
    void PlayLoop();
    void PlayOnce(UAnimSequence* Anim);
    void UpdateHealthBar();

    UPROPERTY(Transient)
    TObjectPtr<UAnimSequence> Idle;

    UPROPERTY(Transient)
    TObjectPtr<UAnimSequence> Walk;

    UPROPERTY(Transient)
    TObjectPtr<UAnimSequence> Attack;

    /** What is looping now. */
    UPROPERTY(Transient)
    TObjectPtr<UAnimSequence> Looping;

    UPROPERTY(Transient)
    TObjectPtr<UAnimSequence> Hit;

    UPROPERTY(Transient)
    TObjectPtr<UAnimSequence> Death;

    UPROPERTY(Transient)
    TObjectPtr<UMaterialInstanceDynamic> FillMaterial;

    TOptional<FVector> LastServerLocation;
    /** Where it is heading: the server's position, on the ground. */
    FVector Goal = FVector::ZeroVector;
    float Health = 1.f;
    float Height = 120.f;
    /** Seconds left of a one-shot animation (hit or attack; then back to the loop). */
    float HitLeft = 0.f;
    /** Seconds since the server last moved it. */
    float SinceMoved = 100.f;
    /** Facing it is turning to while it strikes. */
    TOptional<float> StrikeYaw;
    int32 Attacks = 0;
    bool bWalking = false;
    bool bDying = false;
};
