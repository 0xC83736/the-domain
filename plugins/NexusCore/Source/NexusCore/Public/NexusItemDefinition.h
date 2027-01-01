#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "NexusInventoryComponent.h"
#include "NexusItemDefinition.generated.h"

class UAnimInstance;
class UAnimSequenceBase;
class UNexusItemDefinition;
class USkeletalMesh;
class USoundBase;
class UStaticMesh;

/** What an item is for; decides its label in the bag and nothing else yet. */
UENUM(BlueprintType)
enum class ENexusItemKind : uint8
{
    Weapon,
    Armor,
    Gear,
    Ammo,
    Material,
    Consumable,
};

/** How a weapon is used once it is in hand. */
UENUM(BlueprintType)
enum class ENexusWeaponStyle : uint8
{
    /** Not a weapon: it can't be equipped. */
    None,
    Firearm,
    Melee,
};

/**
 * What UNexusWeaponComponent needs to hold, fire, swing and reload an item.
 *
 * The held model hangs from the mannequin's HandGrip_R socket, whose +Y
 * points where the hand aims and +Z up. Everything heavy is a soft
 * reference, loaded when the weapon is equipped.
 */
USTRUCT(BlueprintType)
struct NEXUSCORE_API FNexusWeaponStats
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weapon")
    ENexusWeaponStyle Style = ENexusWeaponStyle::None;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weapon")
    float Damage = 25.f;

    /** How far a shot or swing reaches, in cm. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weapon")
    float Range = 5000.f;

    /** Shortest time between two shots or swings, in seconds. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weapon")
    float Interval = 0.18f;

    // --- Held model ---

    /** The held model; when unset, the item's WorldMesh is held instead (at its real size). */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weapon|Model")
    TSoftObjectPtr<USkeletalMesh> HeldMesh;

    /** The held model relative to the hand socket. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weapon|Model")
    FTransform HeldOffset;

    /**
     * Nudges the first-person arms, in camera space (forward, right, up),
     * from where the body's own arms are. Used with FirstPersonAnimClass:
     * the arms then follow the camera and look the same wherever it points.
     */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weapon|Model")
    FTransform FirstPersonOffset;

    /** The muzzle, in the held model's own space. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weapon|Model")
    FVector Muzzle = FVector::ZeroVector;

    /** Material slot of the pistol's slide, which is drawn separately so that it can move. None: no moving slide. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weapon|Model")
    FName SlideMaterial;

    /** How far back the slide travels, in the held model's own space. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weapon|Model")
    FVector SlideTravel = FVector::ZeroVector;

    /** Bone of the magazine, swapped during a reload. None: it stays put. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weapon|Model")
    FName MagazineBone;

    // --- Ammunition (firearms) ---

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weapon|Ammunition", meta = (ClampMin = "0"))
    int32 MagazineSize = 0;

    /** The rounds a reload takes from the bag, one item per round. Unset: reloading is free. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weapon|Ammunition")
    TObjectPtr<UNexusItemDefinition> AmmoItem;

    // --- Animation, on the mannequin skeleton ---

    /** The body's animation blueprint while the weapon is drawn; unset keeps the usual one. Needs a DefaultSlot. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weapon|Animation")
    TSoftClassPtr<UAnimInstance> AnimClass;

    /** The same for the first-person arms: AnimClass without the aim up and down, which the camera does. Unset: they copy the body. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weapon|Animation")
    TSoftClassPtr<UAnimInstance> FirstPersonAnimClass;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weapon|Animation")
    TSoftObjectPtr<UAnimSequenceBase> DrawAnim;

    /** Shots or swings; several are used in turn. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weapon|Animation")
    TArray<TSoftObjectPtr<UAnimSequenceBase>> AttackAnims;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weapon|Animation")
    TSoftObjectPtr<UAnimSequenceBase> DryFireAnim;

    /** The reload lasts as long as this does. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weapon|Animation")
    TSoftObjectPtr<UAnimSequenceBase> ReloadAnim;

    /** When a swing connects, in seconds after it starts (melee). */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weapon|Animation")
    float HitDelay = 0.f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weapon|Sound")
    TSoftObjectPtr<USoundBase> FireSound;
};

/**
 * UNexusItemDefinition
 *
 * One kind of item: its name, rarity, stacking and how it looks lying in
 * the world. Bag, bank and storage slots point at one of these; a world
 * pickup (ANexusWorldItem) is one of these plus a count.
 *
 * Client-side stand-in for the item catalog nexus_inventory leaves to its
 * caller (ADR-023: an item is an opaque id plus a caller-supplied
 * StackPolicy). bStackable/MaxStack here are that StackPolicy.
 * tools/setup/setup_test_items.py creates the test set under /Game/Items.
 */
UCLASS(BlueprintType)
class NEXUSCORE_API UNexusItemDefinition : public UDataAsset
{
    GENERATED_BODY()

public:
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Item")
    FText DisplayName;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Item", meta = (MultiLine = true))
    FText Description;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Item")
    ENexusItemKind Kind = ENexusItemKind::Gear;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Item")
    ENexusItemRarity Rarity = ENexusItemRarity::Common;

    /** Weapons, armor and relics never stack (inventory-loot-bank-system.md §2.1). */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Item|Stacking")
    bool bStackable = false;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Item|Stacking",
              meta = (ClampMin = "1", EditCondition = "bStackable"))
    int32 MaxStack = 1;

    /** Shown when the item lies in the world. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Item|World")
    TSoftObjectPtr<UStaticMesh> WorldMesh;

    /** Scales WorldMesh, for packs modelled too small or too large to see on the floor. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Item|World", meta = (ClampMin = "0.01"))
    float WorldScale = 1.f;

    /** Set for items that can be equipped and used (UNexusWeaponComponent). */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Weapon")
    FNexusWeaponStats Weapon;

    bool IsEquippable() const { return Weapon.Style != ENexusWeaponStyle::None; }

    /** Most of one stack this item allows (1 when not stackable). */
    int32 StackLimit() const { return bStackable ? FMath::Max(1, MaxStack) : 1; }

    /** "Weapon", "Ammo", ... */
    static FText KindName(ENexusItemKind Kind);
};
