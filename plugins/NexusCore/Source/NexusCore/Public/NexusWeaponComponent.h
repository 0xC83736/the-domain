#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "NexusAvatarAppearance.h"
#include "NexusInventoryComponent.h"
#include "NexusItemDefinition.h"
#include "NexusWeaponComponent.generated.h"

class ACharacter;
class UAnimInstance;
class UPointLightComponent;
class UPoseableMeshComponent;
class UPrimitiveComponent;
class USceneComponent;
class USkeletalMeshComponent;

/** What came of pulling the trigger or swinging. */
UENUM(BlueprintType)
enum class ENexusAttackResult : uint8
{
    /** Nothing drawn. */
    NotDrawn,
    /** Still drawing, reloading, or recovering from the last shot. */
    Busy,
    /** The magazine is empty: the hammer clicks. */
    Empty,
    Fired,
    Swung,
};

/** One copy of the held weapon, in the hand of one of the pawn's body meshes. */
USTRUCT()
struct FNexusHeldWeapon
{
    GENERATED_BODY()

    UPROPERTY()
    TObjectPtr<USkeletalMeshComponent> Body;

    /** At the hand socket plus the item's HeldOffset; the parts hang from it. */
    UPROPERTY()
    TObjectPtr<USceneComponent> Root;

    /** Everything except the slide (or the whole model, for a static mesh). */
    UPROPERTY()
    TObjectPtr<UPrimitiveComponent> Frame;

    /** A second copy showing only the slide: the Fab M1911 has no slide bone. */
    UPROPERTY()
    TObjectPtr<UPoseableMeshComponent> Slide;
};

/**
 * UNexusWeaponComponent
 *
 * The weapon a player has equipped: one bag item whose definition has
 * FNexusWeaponStats. Equipping takes it out of the bag into its own slot;
 * it is then drawn (in hand, usable) or holstered (not shown).
 *
 * A firearm shoots what the crosshair is on, one round per shot. Rounds
 * live in the weapon's own magazine count (FNexusInventorySlot::
 * LoadedRounds), so they stay with it through drops, the bank and travel.
 * A reload takes the missing rounds out of the bag (the item's AmmoItem),
 * and is refused when there are none. The rounds change hands when the
 * reload finishes: holstering or dropping part-way loses nothing.
 *
 * Anyone can shoot anywhere, but damage is only dealt where the zone rules
 * allow combat, for both the shooter and the target.
 *
 * Local only for now, like the bag: other players don't see the weapon or
 * its shots. A hit on a server NPC (ANexusRemoteNpc) is the exception:
 * it is sent to the realm server to resolve (ResolveHit), which decides the
 * damage; nothing is applied locally (ADR-037).
 */
UCLASS(ClassGroup = (Nexus), meta = (BlueprintSpawnableComponent))
class NEXUSCORE_API UNexusWeaponComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    UNexusWeaponComponent();

    /** Equips the weapon in a bag slot and draws it. A weapon already equipped takes its place in the bag. */
    UFUNCTION(BlueprintCallable, Category = "Weapon")
    bool EquipFromBag(int32 BagSlotIndex);

    /** Puts the equipped weapon back in the bag. Fails, with a notice, when the bag is full. */
    UFUNCTION(BlueprintCallable, Category = "Weapon")
    bool Unequip();

    /** Tosses the equipped weapon on the floor, with the rounds in it. */
    UFUNCTION(BlueprintCallable, Category = "Weapon")
    bool DropEquipped();

    /** Draws or holsters. With nothing equipped, equips the first weapon in the bag. */
    UFUNCTION(BlueprintCallable, Category = "Weapon")
    void ToggleDrawn();

    UFUNCTION(BlueprintCallable, Category = "Weapon")
    void Draw();

    UFUNCTION(BlueprintCallable, Category = "Weapon")
    void Holster();

    /** Fires one shot, or swings a melee weapon. */
    UFUNCTION(BlueprintCallable, Category = "Weapon")
    ENexusAttackResult Attack();

    /** Starts a reload. False when it can't: no firearm drawn, magazine full, or no rounds in the bag (with a notice). */
    UFUNCTION(BlueprintCallable, Category = "Weapon")
    bool Reload();

    UFUNCTION(BlueprintPure, Category = "Weapon")
    UNexusItemDefinition* GetEquippedItem() const { return Equipped.bOccupied ? Equipped.Item.Get() : nullptr; }

    UFUNCTION(BlueprintPure, Category = "Weapon")
    bool IsDrawn() const { return bDrawn; }

    UFUNCTION(BlueprintPure, Category = "Weapon")
    bool IsFirearmDrawn() const;

    UFUNCTION(BlueprintPure, Category = "Weapon")
    bool IsReloading() const { return ReloadLength > 0.f; }

    UFUNCTION(BlueprintPure, Category = "Weapon")
    int32 GetLoadedRounds() const { return Equipped.bOccupied ? Equipped.LoadedRounds : 0; }

    /** Rounds in the bag that fit the equipped firearm. */
    UFUNCTION(BlueprintPure, Category = "Weapon")
    int32 GetReserveRounds() const;

    /** The held copies of the weapon: one per body mesh (third and first person). Empty while holstered. */
    const TArray<FNexusHeldWeapon>& GetHeldModels() const { return Held; }

    virtual void TickComponent(float DeltaTime, ELevelTick TickType,
                               FActorComponentTickFunction* ThisTickFunction) override;

protected:
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
    const FNexusWeaponStats* Stats() const;
    UNexusInventoryComponent* Bag() const;
    USkeletalMeshComponent* BodyMesh() const;
    bool IsLocalPlayerPawn() const;
    void Notify(const FText& Text, bool bProblem) const;

    /** Takes the equipped weapon from the session store, once the owner is the local player. */
    void LoadFromStore();
    void SetDrawn(bool bNew, bool bAnimate);
    UFUNCTION()
    void HandleTerrainTool(bool bToolEquipped);

    void Shoot(const FNexusWeaponStats& Weapon);
    /** The hit of a melee swing, HitDelay after it started. */
    void LandSwing();
    void StrikeActor(const FHitResult& Hit, const FVector& Direction, float Damage, float Impulse);
    bool IsCombatAllowed(const FVector& At) const;

    /** Plays Anim on the body and, with bOnArms, the first-person arms. Returns its length in seconds. */
    float PlayAnim(const TSoftObjectPtr<UAnimSequenceBase>& Anim, float BlendIn, float BlendOut, float StartAt = 0.f, bool bOnArms = true) const;
    void CancelReload();
    void FinishReload();

    void BuildHeldModels();
    void DestroyHeldModels();
    USkeletalMeshComponent* FirstPersonArms() const;
    /** Gives the first-person arms their own animation while a weapon is drawn, or puts them back. */
    void PoseFirstPersonArms(bool bWeapon);
    /** Hides the first-person head, instead of everything near the camera as the mannequin material does. */
    void HideFirstPersonHead(bool bHide);
    UFUNCTION()
    void HandleAppearance(const FNexusAvatarAppearance& Appearance);
    /** Keeps the first-person arms with the camera, and swings them for a melee attack. */
    void PlaceFirstPersonArms();
    /** Visibility, slide and magazine, every frame. */
    void UpdateHeldModels();
    void UpdateHUD() const;

    UPROPERTY()
    FNexusInventorySlot Equipped;

    UPROPERTY()
    TArray<FNexusHeldWeapon> Held;

    UPROPERTY()
    TObjectPtr<UPointLightComponent> MuzzleFlash;

    /** The body's own animation class, put back on holstering. */
    UPROPERTY()
    TSubclassOf<UAnimInstance> UsualAnimClass;

    /** The first-person arms' own animation class, put back on holstering. Unset while they have it. */
    UPROPERTY()
    TSubclassOf<UAnimInstance> UsualArmsAnimClass;

    bool bLoadedFromStore = false;
    bool bDrawn = false;
    bool bAnimClassChanged = false;

    // World times, in seconds.
    double ReadyAt = 0.0;
    double LastShotAt = -100.0;
    double ReloadStartedAt = 0.0;
    double SwungAt = -100.0;
    double SwingLandsAt = 0.0;

    /** Over 0 while reloading. */
    float ReloadLength = 0.f;
    bool bReloadedFromEmpty = false;
    bool bSwinging = false;
    int32 NextAttackAnim = 0;
};
