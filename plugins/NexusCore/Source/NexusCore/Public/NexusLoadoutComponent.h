#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "NexusInventoryComponent.h"
#include "NexusLoadoutComponent.generated.h"

class SWidget;
class UNexusItemDefinition;
class ULocalPlayer;

/** nexus_equipment's ArmorSlot, in the same order. */
UENUM(BlueprintType)
enum class ENexusArmorSlot : uint8
{
    Head,
    Chest,
    Shoulders,
    Arms,
    Hands,
    Legs,
    Feet,
    Back,
};

/** nexus_equipment's ArmorWeightClass. */
UENUM(BlueprintType)
enum class ENexusArmorWeight : uint8
{
    Light,
    Medium,
    Heavy,
};

/** nexus_equipment's WeaponClass. */
UENUM(BlueprintType)
enum class ENexusWeaponClass : uint8
{
    Melee,
    RangedProjectile,
    RangedFirearm,
    RangedEnergy,
    Magic,
};

/** nexus_equipment's ModSlotType: every weapon and armor mod slot, one enum for both sides. */
UENUM(BlueprintType)
enum class ENexusModSlotType : uint8
{
    Barrel,
    Sight,
    Underbarrel,
    Magazine,
    Stock,
    Muzzle,
    BladeOrHead,
    Guard,
    Grip,
    Pommel,
    FocusCore,
    Binding,
    Inlay,
    Catalyst,
    Plating,
    Joint,
    Visor,
    PowerCell,
    Weave,
    Trim,
    Clasp,
    PlateInsert,
    Rig,
    Optic,
    Filter,
    Ward,
    Sigil,
    Lining,
    Material,
    Charm,
};

/**
 * What the inspection card shows for any item (the ItemCard_Detail board):
 * Common..Legendary roll affixes on one shared curve; a Relic has a fixed
 * hand-authored kit and binds to the account on pickup.
 */
USTRUCT(BlueprintType)
struct NEXUSCORE_API FNexusItemInfo
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    FText DisplayName;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    ENexusItemRarity Rarity = ENexusItemRarity::Common;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    int32 ItemLevel = 1;

    /** The item's own text, for real items (UNexusItemDefinition). Those have no level or rolls yet: ItemLevel 0 hides both. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    FText Description;

    /** e.g. "Heavy / Exo-frame · Near-future era". */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    FText Subtitle;

    /** Rolled affix lines ("+14.2% Critical Strike Damage"); a Relic's fixed kit lines. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    TArray<FText> Affixes;

    /** A Legendary's unique passive or a Relic's active ability; empty hides the box. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    FText UniqueName;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    FText UniqueText;

    /** Relics bind on pickup; equipping an unbound one asks first. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    bool bAccountBound = false;

    bool IsValid() const { return !DisplayName.IsEmpty(); }
    bool IsRelic() const { return Rarity == ENexusItemRarity::Relic; }
};

/** A stat row with a bar: Value out of Max. ValueText overrides the number shown ("High"). */
USTRUCT(BlueprintType)
struct NEXUSCORE_API FNexusStatLine
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    FText Label;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    float Value = 0.f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    float Max = 100.f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    FText ValueText;
};

/** One ModSlot of a weapon or armor piece, and the mod in it, if any. */
USTRUCT(BlueprintType)
struct NEXUSCORE_API FNexusModSlotState
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    ENexusModSlotType SlotType = ENexusModSlotType::Material;

    /** Ships filled and can be swapped but never emptied (a sword's blade). */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    bool bRequired = false;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    FNexusItemInfo Mod;

    /** What the mod in this slot fits, kept so detaching it puts the same FNexusBagMod back in the bag. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    TArray<ENexusArmorWeight> ModWeights;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    TArray<ENexusWeaponClass> ModClasses;

    bool IsFilled() const { return Mod.IsValid(); }
};

/** An armor piece, equipped or in the bag. */
USTRUCT(BlueprintType)
struct NEXUSCORE_API FNexusArmorPiece
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    ENexusArmorSlot Slot = ENexusArmorSlot::Chest;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    ENexusArmorWeight Weight = ENexusArmorWeight::Medium;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    FNexusItemInfo Item;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    TArray<FNexusStatLine> Stats;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    TArray<FNexusModSlotState> Mods;

    /** The transmog layer: shown in place of this piece's mesh when bShowAppearance. Stats are unaffected. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    FText AppearanceOverride;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    bool bShowAppearance = false;

    bool IsValid() const { return Item.IsValid(); }
};

/** The equipped weapon. */
USTRUCT(BlueprintType)
struct NEXUSCORE_API FNexusWeaponLoadout
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    ENexusWeaponClass Class = ENexusWeaponClass::RangedFirearm;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    FNexusItemInfo Item;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    TArray<FNexusStatLine> Stats;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    TArray<FNexusModSlotState> Mods;

    bool IsValid() const { return Item.IsValid(); }
};

/** A loose mod in the bag, with what it fits (a mod is just an item flagged with its slot). */
USTRUCT(BlueprintType)
struct NEXUSCORE_API FNexusBagMod
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    ENexusModSlotType SlotType = ENexusModSlotType::Material;

    /** Armor mods list the weight classes they fit. A mod with neither list filled fits any weapon or armor. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    TArray<ENexusArmorWeight> CompatibleWeights;

    /** Weapon mods list the weapon classes they fit. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    TArray<ENexusWeaponClass> CompatibleClasses;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    FNexusItemInfo Item;
};

UENUM(BlueprintType)
enum class ENexusLoadoutTab : uint8
{
    Armor,
    Weapon,
};

/**
 * UNexusLoadoutComponent
 *
 * The equipment screen (I, gamepad D-pad left), built from three of the
 * UI concept boards:
 *  - Armor: the eight nexus_equipment armor slots down the left, the
 *    selected piece's stats and weight-class mod slots in the middle,
 *    with pieces and mods from the bag that fit, and the transmog toggle
 *    ("Armor Loadout — Equip & Transmog");
 *  - Weapon: the weapon UNexusWeaponComponent has equipped, its stats and
 *    rounds, and its class's mod slots plus
 *    the two universal ones (Material, Charm), with fitting mods from the
 *    bag ("Weapon Customization — Mod & Attachment System");
 *  - on both tabs, an inspection card for the last item clicked: tier,
 *    item level, rolled affixes or a Relic's fixed kit, unique passive or
 *    active ability, tradeable or account-bound ("Item Inspection").
 *
 * Equipping a Relic that is not yet bound asks first through the
 * character's UNexusConfirmDialogComponent, since binding can never be
 * undone. A required slot can be swapped but not emptied.
 *
 * Local UI state only, like the inventory panel: nexus_equipment has the
 * data tables and stat resolution but no equip/unequip requests on the
 * wire yet (ADR-021/022), so Equip/Attach/Detach move items locally and
 * are the seam a server round-trip will replace. Armor and mods can't be
 * picked up yet, so those slots stay empty; bUsePreviewData fills them with
 * the design boards' example kit.
 */
UCLASS(ClassGroup = (Nexus), meta = (BlueprintSpawnableComponent))
class NEXUSCORE_API UNexusLoadoutComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    UNexusLoadoutComponent();

    static constexpr int32 NumArmorSlots = 8;
    static constexpr int32 MaxModSlots = 8;
    static constexpr int32 MaxCandidates = 6;
    static constexpr int32 MaxAffixes = 6;

    /** Equipped armor by ENexusArmorSlot; an entry without an item is an empty slot. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    TArray<FNexusArmorPiece> Armor;

    /** Follows the owner's UNexusWeaponComponent. */
    UPROPERTY(BlueprintReadOnly, Category = "Loadout")
    FNexusWeaponLoadout Weapon;

    /** Unequipped armor pieces carried in the bag. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    TArray<FNexusArmorPiece> BagArmor;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    TArray<FNexusBagMod> BagMods;

    /** Fill with the concept boards' example armor and mods at BeginPlay if there are none. Not things the player owns. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Loadout")
    bool bUsePreviewData = false;

    UFUNCTION(BlueprintCallable, Category = "Loadout")
    void OpenPanel();

    UFUNCTION(BlueprintCallable, Category = "Loadout")
    void ClosePanel();

    UFUNCTION(BlueprintCallable, Category = "Loadout")
    void TogglePanel();

    UFUNCTION(BlueprintPure, Category = "Loadout")
    bool IsOpen() const { return bOpen; }

    UFUNCTION(BlueprintCallable, Category = "Loadout")
    void SetTab(ENexusLoadoutTab NewTab);

    /** Puts BagArmor[BagIndex] in its slot; whatever was there goes back to the bag. */
    UFUNCTION(BlueprintCallable, Category = "Loadout")
    void RequestEquipArmor(int32 BagIndex);

    /** Takes the piece in Slot off, into the bag. */
    UFUNCTION(BlueprintCallable, Category = "Loadout")
    void RequestUnequipArmor(ENexusArmorSlot Slot);

    /** Moves BagMods[BagIndex] into mod slot ModSlotIndex of the selected armor piece (Armor tab) or the weapon (Weapon tab). */
    UFUNCTION(BlueprintCallable, Category = "Loadout")
    void RequestAttachMod(int32 BagIndex, int32 ModSlotIndex);

    UFUNCTION(BlueprintCallable, Category = "Loadout")
    void RequestDetachMod(int32 ModSlotIndex);

    UFUNCTION(BlueprintCallable, Category = "Loadout")
    void ToggleAppearanceOverride(ENexusArmorSlot Slot);

    /** Every mod slot type an armor piece of this weight class has, universal ones last. */
    static TArray<ENexusModSlotType> ArmorSlotLayout(ENexusArmorWeight Weight);
    /** Every mod slot type a weapon of this class has, universal ones last. */
    static TArray<ENexusModSlotType> WeaponSlotLayout(ENexusWeaponClass Class);

    static FText SlotName(ENexusArmorSlot Slot);
    static FText WeightName(ENexusArmorWeight Weight);
    static FText ClassName(ENexusWeaponClass Class);
    static FText ModSlotName(ENexusModSlotType Type);

    // Panel state the widget reads; plain C++, not Blueprint.
    ENexusLoadoutTab Tab = ENexusLoadoutTab::Armor;
    ENexusArmorSlot SelectedSlot = ENexusArmorSlot::Chest;
    /** INDEX_NONE: the piece itself is selected, and the candidate list shows pieces for its slot. */
    int32 SelectedModSlot = INDEX_NONE;
    FNexusItemInfo Inspected;
    FText Status;

    /** The mod slots shown for the current tab: the selected armor piece's, or the weapon's. */
    const TArray<FNexusModSlotState>* ActiveMods() const;
    TArray<FNexusModSlotState>* ActiveMods();

    /** What the candidate list shows: bag armor indices for the selected slot, or bag mod indices that fit the selected mod slot. */
    TArray<int32> GetCandidates(bool& bOutAreMods) const;

    void SelectArmorSlot(ENexusArmorSlot Slot);
    void SelectModSlot(int32 Index);
    void Inspect(const FNexusItemInfo& Item);

    FNexusArmorPiece& ArmorIn(ENexusArmorSlot Slot);
    const FNexusArmorPiece& ArmorIn(ENexusArmorSlot Slot) const;

    virtual void TickComponent(float DeltaTime, ELevelTick TickType,
                               FActorComponentTickFunction* ThisTickFunction) override;

protected:
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
    bool IsLocalPlayerPawn() const;
    /** Runs Then now, or after the player confirms binding Item to their account if it is an unbound Relic. */
    void ConfirmBindThen(const FNexusItemInfo& Item, TFunction<void()> Then);
    bool ModFits(const FNexusBagMod& Mod, const FNexusModSlotState& Slot) const;
    void SeedPreviewData();
    /** Makes Weapon match what is equipped, and its rounds up to date. */
    void SyncWeapon();

    /** What Weapon was last filled from. */
    UPROPERTY()
    TObjectPtr<UNexusItemDefinition> ShownWeapon;

    bool bOpen = false;

    TSharedPtr<SWidget> Widget;
    TWeakObjectPtr<ULocalPlayer> WidgetPlayer;
};
