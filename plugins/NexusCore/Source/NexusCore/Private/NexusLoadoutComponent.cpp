#include "NexusLoadoutComponent.h"

#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "NexusConfirmDialogComponent.h"
#include "NexusItemDefinition.h"
#include "NexusUIStyle.h"
#include "NexusWeaponComponent.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SUniformGridPanel.h"
#include "Widgets/Layout/SWidgetSwitcher.h"
#include "Widgets/SOverlay.h"

#define LOCTEXT_NAMESPACE "NexusLoadout"

using namespace NexusUI;

// ---------------------------------------------------------------------------
// Names and slot layouts
// ---------------------------------------------------------------------------

TArray<ENexusModSlotType> UNexusLoadoutComponent::ArmorSlotLayout(ENexusArmorWeight Weight)
{
    // nexus_equipment groups armor mod slots by family (cloth/leather, tactical, plate/exo, arcane) and the
    // armor docs map those onto the three weight classes; arcane Ward/Sigil/Lining ride on magic gear, which
    // has no weight class of its own yet, so it isn't laid out here.
    using T = ENexusModSlotType;
    switch (Weight)
    {
    case ENexusArmorWeight::Light:
        return {T::Weave, T::Trim, T::Clasp, T::Material, T::Charm};
    case ENexusArmorWeight::Medium:
        return {T::PlateInsert, T::Rig, T::Optic, T::Filter, T::Material, T::Charm};
    default:
        return {T::Plating, T::Joint, T::Visor, T::PowerCell, T::Material, T::Charm};
    }
}

TArray<ENexusModSlotType> UNexusLoadoutComponent::WeaponSlotLayout(ENexusWeaponClass Class)
{
    using T = ENexusModSlotType;
    switch (Class)
    {
    case ENexusWeaponClass::Melee:
        return {T::BladeOrHead, T::Guard, T::Grip, T::Pommel, T::Material, T::Charm};
    case ENexusWeaponClass::Magic:
        return {T::FocusCore, T::Binding, T::Inlay, T::Catalyst, T::Material, T::Charm};
    case ENexusWeaponClass::RangedProjectile:
        return {T::Sight, T::Underbarrel, T::Stock, T::Material, T::Charm};
    case ENexusWeaponClass::RangedEnergy:
        // An energy weapon runs on a heat pool, so it has no Magazine slot (nexus_equipment's weapon.rs).
        return {T::Sight, T::Barrel, T::Muzzle, T::Underbarrel, T::Stock, T::Material, T::Charm};
    default:
        return {T::Sight, T::Barrel, T::Muzzle, T::Underbarrel, T::Magazine, T::Stock, T::Material, T::Charm};
    }
}

FText UNexusLoadoutComponent::SlotName(ENexusArmorSlot Slot)
{
    switch (Slot)
    {
    case ENexusArmorSlot::Head: return LOCTEXT("Head", "Head");
    case ENexusArmorSlot::Chest: return LOCTEXT("Chest", "Chest");
    case ENexusArmorSlot::Shoulders: return LOCTEXT("Shoulders", "Shoulders");
    case ENexusArmorSlot::Arms: return LOCTEXT("Arms", "Arms");
    case ENexusArmorSlot::Hands: return LOCTEXT("Hands", "Hands");
    case ENexusArmorSlot::Legs: return LOCTEXT("Legs", "Legs");
    case ENexusArmorSlot::Feet: return LOCTEXT("Feet", "Feet");
    default: return LOCTEXT("Back", "Back");
    }
}

FText UNexusLoadoutComponent::WeightName(ENexusArmorWeight Weight)
{
    switch (Weight)
    {
    case ENexusArmorWeight::Light: return LOCTEXT("Light", "Light");
    case ENexusArmorWeight::Medium: return LOCTEXT("Medium", "Medium");
    default: return LOCTEXT("Heavy", "Heavy");
    }
}

FText UNexusLoadoutComponent::ClassName(ENexusWeaponClass Class)
{
    switch (Class)
    {
    case ENexusWeaponClass::Melee: return LOCTEXT("Melee", "Melee");
    case ENexusWeaponClass::RangedProjectile: return LOCTEXT("Projectile", "Projectile");
    case ENexusWeaponClass::RangedEnergy: return LOCTEXT("Energy", "Energy");
    case ENexusWeaponClass::Magic: return LOCTEXT("Magic", "Magic");
    default: return LOCTEXT("Firearm", "Firearm");
    }
}

FText UNexusLoadoutComponent::ModSlotName(ENexusModSlotType Type)
{
    using T = ENexusModSlotType;
    switch (Type)
    {
    case T::Barrel: return LOCTEXT("Barrel", "Barrel");
    case T::Sight: return LOCTEXT("Sight", "Sight");
    case T::Underbarrel: return LOCTEXT("Underbarrel", "Underbarrel");
    case T::Magazine: return LOCTEXT("Magazine", "Magazine");
    case T::Stock: return LOCTEXT("Stock", "Stock");
    case T::Muzzle: return LOCTEXT("Muzzle", "Muzzle");
    case T::BladeOrHead: return LOCTEXT("Blade", "Blade");
    case T::Guard: return LOCTEXT("Guard", "Guard");
    case T::Grip: return LOCTEXT("Grip", "Grip");
    case T::Pommel: return LOCTEXT("Pommel", "Pommel");
    case T::FocusCore: return LOCTEXT("FocusCore", "Focus Core");
    case T::Binding: return LOCTEXT("Binding", "Binding");
    case T::Inlay: return LOCTEXT("Inlay", "Inlay");
    case T::Catalyst: return LOCTEXT("Catalyst", "Catalyst");
    case T::Plating: return LOCTEXT("Plating", "Plating");
    case T::Joint: return LOCTEXT("Joint", "Joint");
    case T::Visor: return LOCTEXT("Visor", "Visor");
    case T::PowerCell: return LOCTEXT("PowerCell", "Power Cell");
    case T::Weave: return LOCTEXT("Weave", "Weave");
    case T::Trim: return LOCTEXT("Trim", "Trim");
    case T::Clasp: return LOCTEXT("Clasp", "Clasp");
    case T::PlateInsert: return LOCTEXT("PlateInsert", "Plate Insert");
    case T::Rig: return LOCTEXT("Rig", "Rig");
    case T::Optic: return LOCTEXT("Optic", "Optic");
    case T::Filter: return LOCTEXT("Filter", "Filter");
    case T::Ward: return LOCTEXT("Ward", "Ward");
    case T::Sigil: return LOCTEXT("Sigil", "Sigil");
    case T::Lining: return LOCTEXT("Lining", "Lining");
    case T::Material: return LOCTEXT("Material", "Material");
    default: return LOCTEXT("Charm", "Charm");
    }
}

// ---------------------------------------------------------------------------
// State and actions
// ---------------------------------------------------------------------------

UNexusLoadoutComponent::UNexusLoadoutComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.TickGroup = TG_PostUpdateWork;
    Armor.SetNum(NumArmorSlots);
    for (int32 I = 0; I < NumArmorSlots; ++I)
    {
        Armor[I].Slot = static_cast<ENexusArmorSlot>(I);
    }
}

bool UNexusLoadoutComponent::IsLocalPlayerPawn() const
{
    const APawn* Pawn = Cast<APawn>(GetOwner());
    return Pawn && Pawn->IsLocallyControlled() && Pawn->IsPlayerControlled();
}

void UNexusLoadoutComponent::BeginPlay()
{
    Super::BeginPlay();
    const bool bEmpty = BagArmor.Num() == 0 && BagMods.Num() == 0 &&
                        !Armor.ContainsByPredicate([](const FNexusArmorPiece& P) { return P.IsValid(); });
    if (bUsePreviewData && bEmpty)
    {
        SeedPreviewData();
    }
}

void UNexusLoadoutComponent::OpenPanel()
{
    bOpen = true;
    SyncWeapon();
    // Open on the weapon unless there is only armor to show.
    const bool bAnyArmor = Armor.ContainsByPredicate([](const FNexusArmorPiece& P) { return P.IsValid(); });
    SetTab(Weapon.IsValid() || !bAnyArmor ? ENexusLoadoutTab::Weapon : ENexusLoadoutTab::Armor);
}

void UNexusLoadoutComponent::ClosePanel()
{
    bOpen = false;
    Status = FText::GetEmpty();
}

void UNexusLoadoutComponent::TogglePanel()
{
    bOpen ? ClosePanel() : OpenPanel();
}

void UNexusLoadoutComponent::SetTab(ENexusLoadoutTab NewTab)
{
    Tab = NewTab;
    SelectedModSlot = INDEX_NONE;
    Status = FText::GetEmpty();
    if (Tab == ENexusLoadoutTab::Weapon)
    {
        // Open on the first mod slot so the bag list has something to show.
        Inspect(Weapon.Item);
        SelectModSlot(0);
    }
    else
    {
        SelectArmorSlot(SelectedSlot);
    }
}

FNexusArmorPiece& UNexusLoadoutComponent::ArmorIn(ENexusArmorSlot Slot)
{
    const int32 Index = static_cast<int32>(Slot);
    if (!Armor.IsValidIndex(Index))
    {
        const int32 Old = Armor.Num();
        Armor.SetNum(NumArmorSlots);
        for (int32 I = Old; I < NumArmorSlots; ++I)
        {
            Armor[I].Slot = static_cast<ENexusArmorSlot>(I);
        }
    }
    return Armor[Index];
}

const FNexusArmorPiece& UNexusLoadoutComponent::ArmorIn(ENexusArmorSlot Slot) const
{
    static const FNexusArmorPiece Empty;
    const int32 Index = static_cast<int32>(Slot);
    return Armor.IsValidIndex(Index) ? Armor[Index] : Empty;
}

const TArray<FNexusModSlotState>* UNexusLoadoutComponent::ActiveMods() const
{
    if (Tab == ENexusLoadoutTab::Weapon)
    {
        return Weapon.IsValid() ? &Weapon.Mods : nullptr;
    }
    const FNexusArmorPiece& Piece = ArmorIn(SelectedSlot);
    return Piece.IsValid() ? &Piece.Mods : nullptr;
}

TArray<FNexusModSlotState>* UNexusLoadoutComponent::ActiveMods()
{
    return const_cast<TArray<FNexusModSlotState>*>(static_cast<const UNexusLoadoutComponent*>(this)->ActiveMods());
}

bool UNexusLoadoutComponent::ModFits(const FNexusBagMod& Mod, const FNexusModSlotState& Slot) const
{
    if (Mod.SlotType != Slot.SlotType)
    {
        return false;
    }
    if (Tab == ENexusLoadoutTab::Weapon)
    {
        return Mod.CompatibleWeights.Num() == 0 && (Mod.CompatibleClasses.Num() == 0 || Mod.CompatibleClasses.Contains(Weapon.Class));
    }
    const FNexusArmorPiece& Piece = ArmorIn(SelectedSlot);
    return Mod.CompatibleClasses.Num() == 0 && (Mod.CompatibleWeights.Num() == 0 || Mod.CompatibleWeights.Contains(Piece.Weight));
}

TArray<int32> UNexusLoadoutComponent::GetCandidates(bool& bOutAreMods) const
{
    TArray<int32> Out;
    const TArray<FNexusModSlotState>* Mods = ActiveMods();
    bOutAreMods = Mods && Mods->IsValidIndex(SelectedModSlot);
    if (bOutAreMods)
    {
        for (int32 I = 0; I < BagMods.Num(); ++I)
        {
            if (ModFits(BagMods[I], (*Mods)[SelectedModSlot]))
            {
                Out.Add(I);
            }
        }
    }
    else if (Tab == ENexusLoadoutTab::Armor)
    {
        for (int32 I = 0; I < BagArmor.Num(); ++I)
        {
            if (BagArmor[I].Slot == SelectedSlot)
            {
                Out.Add(I);
            }
        }
    }
    return Out;
}

void UNexusLoadoutComponent::SelectArmorSlot(ENexusArmorSlot Slot)
{
    SelectedSlot = Slot;
    SelectedModSlot = INDEX_NONE;
    const FNexusArmorPiece& Piece = ArmorIn(Slot);
    Inspect(Piece.Item);
}

void UNexusLoadoutComponent::SelectModSlot(int32 Index)
{
    const TArray<FNexusModSlotState>* Mods = ActiveMods();
    if (!Mods || !Mods->IsValidIndex(Index))
    {
        SelectedModSlot = INDEX_NONE;
        return;
    }
    // Clicking the selected armor mod slot again goes back to the piece itself; a weapon always has one selected.
    if (SelectedModSlot == Index && Tab == ENexusLoadoutTab::Armor)
    {
        SelectedModSlot = INDEX_NONE;
        Inspect(ArmorIn(SelectedSlot).Item);
        return;
    }
    SelectedModSlot = Index;
    if ((*Mods)[Index].IsFilled())
    {
        Inspect((*Mods)[Index].Mod);
    }
}

void UNexusLoadoutComponent::Inspect(const FNexusItemInfo& Item)
{
    Inspected = Item;
}

void UNexusLoadoutComponent::ConfirmBindThen(const FNexusItemInfo& Item, TFunction<void()> Then)
{
    UNexusConfirmDialogComponent* Dialog = GetOwner() ? GetOwner()->FindComponentByClass<UNexusConfirmDialogComponent>() : nullptr;
    if (!Item.IsRelic() || Item.bAccountBound || !Dialog)
    {
        Then();
        return;
    }
    FNexusConfirmRequest Request;
    Request.Style = ENexusConfirmStyle::Relic;
    Request.Title = LOCTEXT("BindTitle", "Account-Bound Item");
    Request.Body = FText::Format(LOCTEXT("BindBody",
                                         "{0} is a Relic: a hand-authored kit, not a rolled item. Once equipped it binds to your account and "
                                         "can never be traded, sold, mailed or listed on the Exchange. This cannot be undone."),
                                 Item.DisplayName);
    Request.ItemName = Item.DisplayName;
    Request.ItemSubtitle = Item.UniqueName.IsEmpty() ? Item.Subtitle
                                                     : FText::Format(LOCTEXT("BindAbility", "Binds on equip · active ability: {0}"), Item.UniqueName);
    Request.ItemRarity = Item.Rarity;
    Request.CancelLabel = LOCTEXT("LeaveIt", "Leave It");
    Request.ConfirmLabel = LOCTEXT("BindEquip", "Equip — Bind to Account");
    Dialog->Show(Request, MoveTemp(Then));
}

void UNexusLoadoutComponent::RequestEquipArmor(int32 BagIndex)
{
    if (!BagArmor.IsValidIndex(BagIndex))
    {
        return;
    }
    const FNexusItemInfo Item = BagArmor[BagIndex].Item;
    TWeakObjectPtr<UNexusLoadoutComponent> Self(this);
    ConfirmBindThen(Item, [Self, BagIndex, Item]() {
        // The bag may have changed while the dialog was up: only go ahead if the same piece is still there.
        if (!Self.IsValid() || !Self->BagArmor.IsValidIndex(BagIndex) || !Self->BagArmor[BagIndex].Item.DisplayName.EqualTo(Item.DisplayName))
        {
            return;
        }
        FNexusArmorPiece Piece = Self->BagArmor[BagIndex];
        Piece.Item.bAccountBound |= Piece.Item.IsRelic();
        Self->BagArmor.RemoveAt(BagIndex);
        FNexusArmorPiece& Target = Self->ArmorIn(Piece.Slot);
        if (Target.IsValid())
        {
            Self->BagArmor.Add(Target);
        }
        Target = Piece;
        Self->SelectedSlot = Piece.Slot;
        Self->SelectedModSlot = INDEX_NONE;
        Self->Inspect(Piece.Item);
        Self->Status = FText::Format(LOCTEXT("Equipped", "{0} equipped to {1}."), Piece.Item.DisplayName, SlotName(Piece.Slot));
    });
}

void UNexusLoadoutComponent::RequestUnequipArmor(ENexusArmorSlot Slot)
{
    FNexusArmorPiece& Piece = ArmorIn(Slot);
    if (!Piece.IsValid())
    {
        return;
    }
    Status = FText::Format(LOCTEXT("Unequipped", "{0} moved to your bag."), Piece.Item.DisplayName);
    BagArmor.Add(Piece);
    Piece = FNexusArmorPiece();
    Piece.Slot = Slot;
    SelectedModSlot = INDEX_NONE;
}

void UNexusLoadoutComponent::RequestAttachMod(int32 BagIndex, int32 ModSlotIndex)
{
    TArray<FNexusModSlotState>* Mods = ActiveMods();
    if (!BagMods.IsValidIndex(BagIndex) || !Mods || !Mods->IsValidIndex(ModSlotIndex) || !ModFits(BagMods[BagIndex], (*Mods)[ModSlotIndex]))
    {
        return;
    }
    const FNexusItemInfo Item = BagMods[BagIndex].Item;
    const ENexusLoadoutTab ForTab = Tab;
    const ENexusArmorSlot ForSlot = SelectedSlot;
    TWeakObjectPtr<UNexusLoadoutComponent> Self(this);
    ConfirmBindThen(Item, [Self, BagIndex, ModSlotIndex, Item, ForTab, ForSlot]() {
        if (!Self.IsValid() || Self->Tab != ForTab || Self->SelectedSlot != ForSlot || !Self->BagMods.IsValidIndex(BagIndex) ||
            !Self->BagMods[BagIndex].Item.DisplayName.EqualTo(Item.DisplayName))
        {
            return;
        }
        TArray<FNexusModSlotState>* Mods = Self->ActiveMods();
        if (!Mods || !Mods->IsValidIndex(ModSlotIndex))
        {
            return;
        }
        FNexusModSlotState& Slot = (*Mods)[ModSlotIndex];
        FNexusBagMod Incoming = Self->BagMods[BagIndex];
        Incoming.Item.bAccountBound |= Incoming.Item.IsRelic();
        Self->BagMods.RemoveAt(BagIndex);
        if (Slot.IsFilled())
        {
            FNexusBagMod Old;
            Old.SlotType = Slot.SlotType;
            Old.Item = Slot.Mod;
            Old.CompatibleWeights = Slot.ModWeights;
            Old.CompatibleClasses = Slot.ModClasses;
            Self->BagMods.Add(Old);
        }
        Slot.Mod = Incoming.Item;
        Slot.ModWeights = Incoming.CompatibleWeights;
        Slot.ModClasses = Incoming.CompatibleClasses;
        Self->Inspect(Slot.Mod);
        Self->Status = FText::Format(LOCTEXT("Attached", "{0} attached to {1}."), Slot.Mod.DisplayName, ModSlotName(Slot.SlotType));
    });
}

void UNexusLoadoutComponent::RequestDetachMod(int32 ModSlotIndex)
{
    TArray<FNexusModSlotState>* Mods = ActiveMods();
    if (!Mods || !Mods->IsValidIndex(ModSlotIndex) || !(*Mods)[ModSlotIndex].IsFilled())
    {
        return;
    }
    FNexusModSlotState& Slot = (*Mods)[ModSlotIndex];
    if (Slot.bRequired)
    {
        Status = FText::Format(LOCTEXT("Required", "The {0} slot can't be left empty: attach another mod to swap it."), ModSlotName(Slot.SlotType));
        return;
    }
    FNexusBagMod Old;
    Old.SlotType = Slot.SlotType;
    Old.Item = Slot.Mod;
    Old.CompatibleWeights = Slot.ModWeights;
    Old.CompatibleClasses = Slot.ModClasses;
    BagMods.Add(Old);
    Status = FText::Format(LOCTEXT("Detached", "{0} moved to your bag."), Slot.Mod.DisplayName);
    Slot.Mod = FNexusItemInfo();
    Slot.ModWeights.Reset();
    Slot.ModClasses.Reset();
}

void UNexusLoadoutComponent::ToggleAppearanceOverride(ENexusArmorSlot Slot)
{
    FNexusArmorPiece& Piece = ArmorIn(Slot);
    if (Piece.IsValid() && !Piece.AppearanceOverride.IsEmpty())
    {
        Piece.bShowAppearance = !Piece.bShowAppearance;
    }
}

// ---------------------------------------------------------------------------
// Preview kit: the concept boards' example items
// ---------------------------------------------------------------------------

namespace
{
FText T(const TCHAR* S) { return FText::FromString(S); }

FNexusItemInfo MakeItem(const TCHAR* Name, ENexusItemRarity Rarity, int32 Level, const TCHAR* Subtitle, TArray<const TCHAR*> Affixes,
                        const TCHAR* UniqueName = nullptr, const TCHAR* UniqueText = nullptr)
{
    FNexusItemInfo Item;
    Item.DisplayName = T(Name);
    Item.Rarity = Rarity;
    Item.ItemLevel = Level;
    Item.Subtitle = T(Subtitle);
    for (const TCHAR* A : Affixes)
    {
        Item.Affixes.Add(T(A));
    }
    if (UniqueName)
    {
        Item.UniqueName = T(UniqueName);
        Item.UniqueText = T(UniqueText);
    }
    return Item;
}

FNexusStatLine Stat(const TCHAR* Label, float Value, float Max, const TCHAR* ValueText = nullptr)
{
    FNexusStatLine Line;
    Line.Label = T(Label);
    Line.Value = Value;
    Line.Max = Max;
    if (ValueText)
    {
        Line.ValueText = T(ValueText);
    }
    return Line;
}

TArray<FNexusModSlotState> EmptySlots(const TArray<ENexusModSlotType>& Layout)
{
    TArray<FNexusModSlotState> Slots;
    for (ENexusModSlotType Type : Layout)
    {
        FNexusModSlotState S;
        S.SlotType = Type;
        Slots.Add(S);
    }
    return Slots;
}

void Fill(TArray<FNexusModSlotState>& Slots, ENexusModSlotType Type, FNexusItemInfo Mod, TArray<ENexusArmorWeight> Weights = {},
          TArray<ENexusWeaponClass> Classes = {})
{
    for (FNexusModSlotState& S : Slots)
    {
        if (S.SlotType == Type)
        {
            S.Mod = Mod;
            S.ModWeights = Weights;
            S.ModClasses = Classes;
            return;
        }
    }
}

FNexusArmorPiece MakePiece(ENexusArmorSlot Slot, ENexusArmorWeight Weight, FNexusItemInfo Item, float Phys, float Elem, float Mobility,
                       float Encumbrance)
{
    FNexusArmorPiece P;
    P.Slot = Slot;
    P.Weight = Weight;
    P.Item = Item;
    P.Stats = {Stat(TEXT("Physical resist"), Phys, 100.f), Stat(TEXT("Elemental resist"), Elem, 100.f), Stat(TEXT("Mobility"), Mobility, 100.f),
               Stat(TEXT("Encumbrance"), Encumbrance, 100.f, Encumbrance >= 70.f ? TEXT("High") : Encumbrance >= 40.f ? TEXT("Medium") : TEXT("Low"))};
    P.Mods = EmptySlots(UNexusLoadoutComponent::ArmorSlotLayout(Weight));
    return P;
}
} // namespace

void UNexusLoadoutComponent::SeedPreviewData()
{
    using R = ENexusItemRarity;
    using S = ENexusArmorSlot;
    using W = ENexusArmorWeight;
    using M = ENexusModSlotType;
    using C = ENexusWeaponClass;
    const TArray<W> HeavyOnly = {W::Heavy};
    const TArray<W> AnyWeight = {W::Light, W::Medium, W::Heavy};
    const TArray<C> Gunlike = {C::RangedFirearm, C::RangedEnergy, C::RangedProjectile};
    const TArray<C> AnyClass = {C::Melee, C::RangedProjectile, C::RangedFirearm, C::RangedEnergy, C::Magic};

    // Equipped: the boards' heavy exo-frame set.
    FNexusArmorPiece Chest = MakePiece(S::Chest, W::Heavy,
                                   MakeItem(TEXT("Ashveil Exo-Cuirass"), R::Legendary, 60, TEXT("Heavy / Exo-frame · Near-future era"),
                                            {TEXT("+64 Physical Resist"), TEXT("+12% Fire Resist"), TEXT("+8 Vitality"), TEXT("+5% Shield Recharge")},
                                            TEXT("Bulwark Protocol"),
                                            TEXT("Taking more than 30% of your health in one hit raises a 2s absorb shield. One fixed passive, same on every roll of this item.")),
                                   64.f, 38.f, 31.f, 82.f);
    Chest.AppearanceOverride = T(TEXT("Founder's Coat"));
    Chest.bShowAppearance = true;
    Fill(Chest.Mods, M::Plating, MakeItem(TEXT("Tungsten Plating"), R::Epic, 55, TEXT("Plating mod · Heavy"), {TEXT("+9 Physical Resist")}), HeavyOnly);
    Fill(Chest.Mods, M::Joint, MakeItem(TEXT("Servo Joint"), R::Rare, 48, TEXT("Joint mod · Heavy"), {TEXT("+6% Mobility")}), HeavyOnly);
    Fill(Chest.Mods, M::Visor, MakeItem(TEXT("Thermal Visor"), R::Legendary, 58, TEXT("Visor mod · Heavy"),
                                        {TEXT("+18% target-lead assist in low light"), TEXT("Highlights heat sources through smoke")}),
         HeavyOnly);
    Fill(Chest.Mods, M::Material, MakeItem(TEXT("Tungsten-core Alloy"), R::Legendary, 60, TEXT("Material · universal"), {TEXT("+4% all resists")}),
         AnyWeight);

    Armor[static_cast<int32>(S::Chest)] = Chest;
    Armor[static_cast<int32>(S::Head)] =
        MakePiece(S::Head, W::Heavy, MakeItem(TEXT("Ashveil Exo-Helm"), R::Epic, 57, TEXT("Heavy / Exo-frame · Near-future era"), {TEXT("+22 Physical Resist"), TEXT("+6% Stun Resist")}),
              48.f, 30.f, 52.f, 40.f);
    Armor[static_cast<int32>(S::Shoulders)] =
        MakePiece(S::Shoulders, W::Heavy, MakeItem(TEXT("Ironclad Pauldrons"), R::Rare, 50, TEXT("Heavy / Plate · Industrial era"), {TEXT("+18 Physical Resist")}),
              42.f, 20.f, 60.f, 35.f);
    Armor[static_cast<int32>(S::Hands)] =
        MakePiece(S::Hands, W::Heavy, MakeItem(TEXT("Exo Gauntlets"), R::Rare, 52, TEXT("Heavy / Exo-frame · Near-future era"), {TEXT("+4% Reload Speed")}),
              30.f, 18.f, 70.f, 25.f);
    Armor[static_cast<int32>(S::Legs)] =
        MakePiece(S::Legs, W::Heavy, MakeItem(TEXT("Ashveil Exo-Greaves"), R::Epic, 56, TEXT("Heavy / Exo-frame · Near-future era"), {TEXT("+26 Physical Resist"), TEXT("+5% Sprint Speed")}),
              52.f, 28.f, 44.f, 58.f);
    Armor[static_cast<int32>(S::Feet)] =
        MakePiece(S::Feet, W::Heavy, MakeItem(TEXT("Magstep Boots"), R::Uncommon, 40, TEXT("Heavy / Plate · Modern era"), {TEXT("+3% Mobility")}),
              24.f, 12.f, 66.f, 30.f);

    // In the bag: a Relic chest piece (to show the bind confirmation), and pieces for the empty slots.
    FNexusArmorPiece Relic = MakePiece(S::Chest, W::Heavy,
                                   MakeItem(TEXT("Warden's Last Plate"), R::Relic, 70, TEXT("Heavy / Exo-frame · Capstone kill"),
                                            {TEXT("+30 Vitality (static, every copy identical)"), TEXT("Signature VFX: ember-lit plate seams")},
                                            TEXT("Last Stand"),
                                            TEXT("Once per life, a killing blow leaves you at 1 health and grants 3s of invulnerability. A fixed kit, never rolled.")),
                                   70.f, 44.f, 28.f, 86.f);
    BagArmor.Add(Relic);
    BagArmor.Add(MakePiece(S::Back, W::Light, MakeItem(TEXT("Courier's Cloak"), R::Common, 22, TEXT("Light / Cloth · Medieval era"), {TEXT("+2% Sprint Speed")}),
                       8.f, 10.f, 92.f, 6.f));
    BagArmor.Add(MakePiece(S::Arms, W::Medium, MakeItem(TEXT("Tactical Vambraces"), R::Uncommon, 38, TEXT("Medium / Tactical · Modern era"), {TEXT("+10 Physical Resist")}),
                       26.f, 16.f, 74.f, 20.f));
    BagArmor.Add(MakePiece(S::Chest, W::Medium, MakeItem(TEXT("Runner's Carrier Rig"), R::Rare, 46, TEXT("Medium / Tactical · Modern era"), {TEXT("+14 Physical Resist"), TEXT("+8% Mobility")}),
                       40.f, 26.f, 70.f, 38.f));

    auto BagMod = [](M Type, FNexusItemInfo Item, TArray<W> Weights, TArray<C> Classes) {
        FNexusBagMod Mod;
        Mod.SlotType = Type;
        Mod.Item = Item;
        Mod.CompatibleWeights = Weights;
        Mod.CompatibleClasses = Classes;
        return Mod;
    };
    BagMods.Add(BagMod(M::Sight, MakeItem(TEXT("Iron Sight"), R::Rare, 30, TEXT("Sight · Firearm / Energy"), {TEXT("+6% Aim Speed")}), {}, Gunlike));
    BagMods.Add(BagMod(M::Sight, MakeItem(TEXT("Nightglass Scope"), R::Epic, 52, TEXT("Sight · Firearm / Energy"), {TEXT("+2x zoom"), TEXT("+10% Critical Hit Chance at range")}),
                       {}, Gunlike));
    BagMods.Add(BagMod(M::Muzzle, MakeItem(TEXT("Flash Suppressor"), R::Uncommon, 34, TEXT("Muzzle · Firearm"), {TEXT("Hides muzzle flash"), TEXT("+4 Stability")}), {},
                       {C::RangedFirearm}));
    BagMods.Add(BagMod(M::Magazine, MakeItem(TEXT("Extended Mag"), R::Rare, 44, TEXT("Magazine · Firearm"), {TEXT("+40% Magazine Size"), TEXT("-5% Reload Speed")}), {},
                       {C::RangedFirearm}));
    BagMods.Add(BagMod(M::Barrel, MakeItem(TEXT("Match Barrel"), R::Rare, 45, TEXT("Barrel · Firearm / Energy"), {TEXT("+15% Effective Range")}), {}, Gunlike));
    BagMods.Add(BagMod(M::Charm, MakeItem(TEXT("Shard Totem"), R::Uncommon, 20, TEXT("Charm · weapon"), {TEXT("+2% Shard drops")}), {}, AnyClass));
    BagMods.Add(BagMod(M::PowerCell, MakeItem(TEXT("Fusion Cell"), R::Epic, 55, TEXT("Power Cell · Heavy"), {TEXT("+12% Shield Capacity")}), HeavyOnly, {}));
    BagMods.Add(BagMod(M::Charm, MakeItem(TEXT("Warding Sigil Charm"), R::Legendary, 59, TEXT("Charm · armor"), {TEXT("+8% Arcane Resist"), TEXT("+3% all resists")}),
                       AnyWeight, {}));
    BagMods.Add(BagMod(M::Plating, MakeItem(TEXT("Reactive Plating"), R::Rare, 46, TEXT("Plating mod · Heavy"), {TEXT("+6 Physical Resist"), TEXT("+6 Shock Resist")}),
                       HeavyOnly, {}));
}

void UNexusLoadoutComponent::SyncWeapon()
{
    const UNexusWeaponComponent* Held = GetOwner() ? GetOwner()->FindComponentByClass<UNexusWeaponComponent>() : nullptr;
    UNexusItemDefinition* Item = Held ? Held->GetEquippedItem() : nullptr;
    if (Item != ShownWeapon)
    {
        const bool bWasInspected = Weapon.IsValid() && Inspected.DisplayName.EqualTo(Weapon.Item.DisplayName);
        for (int32 I = 0; I < Weapon.Mods.Num(); ++I)
        {
            if (Weapon.Mods[I].IsFilled())
            {
                FNexusBagMod& Mod = BagMods.AddDefaulted_GetRef(); // mods stay with the player, not with a dropped weapon
                Mod.SlotType = Weapon.Mods[I].SlotType;
                Mod.Item = Weapon.Mods[I].Mod;
                Mod.CompatibleWeights = Weapon.Mods[I].ModWeights;
                Mod.CompatibleClasses = Weapon.Mods[I].ModClasses;
            }
        }
        Weapon = FNexusWeaponLoadout();
        ShownWeapon = Item;
        if (Item)
        {
            const bool bFirearm = Item->Weapon.Style == ENexusWeaponStyle::Firearm;
            Weapon.Class = bFirearm ? ENexusWeaponClass::RangedFirearm : ENexusWeaponClass::Melee;
            Weapon.Item.DisplayName = Item->DisplayName;
            Weapon.Item.Rarity = Item->Rarity;
            Weapon.Item.ItemLevel = 0;
            Weapon.Item.Description = Item->Description;
            Weapon.Item.Subtitle = Item->Weapon.AmmoItem
                                       ? FText::Format(LOCTEXT("FirearmSub", "{0} · loads {1}"), ClassName(Weapon.Class), Item->Weapon.AmmoItem->DisplayName)
                                       : ClassName(Weapon.Class);
            Weapon.Mods = EmptySlots(WeaponSlotLayout(Weapon.Class));
        }
        if (Tab == ENexusLoadoutTab::Weapon)
        {
            SelectedModSlot = Item ? 0 : INDEX_NONE;
        }
        if (bWasInspected || Tab == ENexusLoadoutTab::Weapon)
        {
            Inspected = Weapon.Item;
        }
    }
    if (!Item)
    {
        return;
    }

    const FNexusWeaponStats& Stats = Item->Weapon;
    auto Line = [](const FText& Label, float Value, float Max, const FText& ValueText) {
        FNexusStatLine Out;
        Out.Label = Label;
        Out.Value = Value;
        Out.Max = Max;
        Out.ValueText = ValueText;
        return Out;
    };
    FNumberFormattingOptions OneDecimal;
    OneDecimal.SetMaximumFractionalDigits(1);
    const float Rate = Stats.Interval > 0.f ? 1.f / Stats.Interval : 0.f;
    const float Meters = Stats.Range / 100.f;
    const bool bFirearm = Stats.Style == ENexusWeaponStyle::Firearm;
    Weapon.Stats = {Line(LOCTEXT("StatDamage", "Damage"), Stats.Damage, 100.f, FText::AsNumber(FMath::RoundToInt(Stats.Damage))),
                    Line(bFirearm ? LOCTEXT("StatFireRate", "Fire rate") : LOCTEXT("StatSwingRate", "Swing rate"), Rate, bFirearm ? 12.f : 3.f,
                         FText::Format(LOCTEXT("PerSecond", "{0}/s"), FText::AsNumber(Rate, &OneDecimal))),
                    Line(bFirearm ? LOCTEXT("StatRange", "Range") : LOCTEXT("StatReach", "Reach"), Meters, bFirearm ? 100.f : 3.f,
                         FText::Format(LOCTEXT("Meters", "{0} m"), FText::AsNumber(Meters, &OneDecimal)))};
    if (bFirearm)
    {
        Weapon.Stats.Add(Line(LOCTEXT("StatMagazine", "Magazine"), Held->GetLoadedRounds(), Stats.MagazineSize,
                              FText::Format(LOCTEXT("LoadedOf", "{0} / {1}"), Held->GetLoadedRounds(), Stats.MagazineSize)));
        if (Stats.AmmoItem)
        {
            Weapon.Stats.Add(Line(LOCTEXT("StatReserve", "Rounds in your bag"), Held->GetReserveRounds(), Stats.AmmoItem->StackLimit(),
                                  FText::AsNumber(Held->GetReserveRounds())));
        }
    }
}

// ---------------------------------------------------------------------------
// The panel
// ---------------------------------------------------------------------------

namespace
{
using FSelf = TWeakObjectPtr<UNexusLoadoutComponent>;

EVisibility Shown(bool b) { return b ? EVisibility::Visible : EVisibility::Collapsed; }

FLinearColor RarityOf(const FNexusItemInfo* Item)
{
    return UNexusInventoryComponent::RarityColorOf(Item && Item->IsValid() ? Item->Rarity : ENexusItemRarity::Common);
}

/** The relic tier's prismatic edge: pink -> sky -> gold, cycling (static colour when not animated). */
FLinearColor Prismatic()
{
    const double T = FPlatformTime::Seconds() * 0.2;
    const float P3 = static_cast<float>(T - FMath::FloorToDouble(T)) * 3.f;
    const FLinearColor A = Pink(), B = Hex(TEXT("7dd3fc")), C = Gold();
    return P3 < 1.f ? FMath::Lerp(A, B, P3) : P3 < 2.f ? FMath::Lerp(B, C, P3 - 1.f) : FMath::Lerp(C, A, P3 - 2.f);
}

FLinearColor EdgeFor(const FNexusItemInfo* Item)
{
    return Item && Item->IsRelic() ? Prismatic() : RarityOf(Item);
}

/** The item the left/centre "subject" header describes: the selected armor piece, or the weapon. */
const FNexusItemInfo* SubjectItem(const FSelf& Self)
{
    if (!Self.IsValid())
    {
        return nullptr;
    }
    if (Self->Tab == ENexusLoadoutTab::Weapon)
    {
        return Self->Weapon.IsValid() ? &Self->Weapon.Item : nullptr;
    }
    const FNexusArmorPiece& Piece = Self->ArmorIn(Self->SelectedSlot);
    return Piece.IsValid() ? &Piece.Item : nullptr;
}

const TArray<FNexusStatLine>* SubjectStats(const FSelf& Self)
{
    if (!Self.IsValid())
    {
        return nullptr;
    }
    if (Self->Tab == ENexusLoadoutTab::Weapon)
    {
        return &Self->Weapon.Stats;
    }
    return &Self->ArmorIn(Self->SelectedSlot).Stats;
}

FText Upper(const FText& In) { return FText::FromString(In.ToString().ToUpper()); }

/** A pill tab in the header. */
TSharedRef<SWidget> TabPill(FSelf Self, ENexusLoadoutTab Which, FText Text, FLinearColor Accent)
{
    auto Active = [Self, Which]() { return Self.IsValid() && Self->Tab == Which; };
    return SNew(SButton)
        .ButtonStyle(FCoreStyle::Get(), "NoBorder")
        .IsFocusable(false) // Space/Enter would otherwise re-press the last button clicked (Space is also Jump)
        .ContentPadding(0.f)
        .OnClicked_Lambda([Self, Which]() {
            if (Self.IsValid())
            {
                Self->SetTab(Which);
            }
            return FReply::Handled();
        })
        [
            SNew(SBorder)
            .BorderImage(Rounded(7.f))
            .BorderBackgroundColor_Lambda([Active, Accent]() { return FSlateColor(Active() ? Accent : FLinearColor(1.f, 1.f, 1.f, 0.06f)); })
            .Padding(FMargin(16.f, 8.f))
            [
                SNew(STextBlock)
                .Text(Text)
                .Font(Font(10, true))
                .ColorAndOpacity_Lambda([Active]() { return FSlateColor(Active() ? Hex(TEXT("0a0d12")) : Dim()); })
            ]
        ];
}

/** Rarity chip + name + subtitle for an item getter. */
TSharedRef<SWidget> ItemHeader(TFunction<const FNexusItemInfo*()> Get, int32 NameSize, TFunction<FText()> Empty)
{
    return SNew(SVerticalBox)
        + SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Left)
        [
            SNew(SBox).Visibility_Lambda([Get]() { return Shown(Get() != nullptr); })
            [
                Chip(TAttribute<FText>::CreateLambda([Get]() { return Get() ? Upper(UNexusInventoryComponent::RarityName(Get()->Rarity)) : FText::GetEmpty(); }),
                     TAttribute<FSlateColor>::CreateLambda([Get]() { return FSlateColor(RarityOf(Get())); }))
            ]
        ]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 6.f, 0.f, 0.f)
        [
            Label(TAttribute<FText>::CreateLambda([Get, Empty]() { return Get() ? Get()->DisplayName : Empty(); }), NameSize,
                  TAttribute<FSlateColor>::CreateLambda([Get]() { return FSlateColor(Get() ? (Get()->IsRelic() ? Hex(TEXT("f3e8ff")) : RarityOf(Get())) : Faint()); }),
                  true, true)
        ]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 2.f, 0.f, 0.f)
        [
            Label(TAttribute<FText>::CreateLambda([Get]() { return Get() ? Get()->Subtitle : FText::GetEmpty(); }), 10, FSlateColor(Muted()), false, true)
        ];
}

/** Up to six stat bars from a getter. */
TSharedRef<SWidget> StatsBlock(TFunction<const TArray<FNexusStatLine>*()> Get, float Width)
{
    static const FLinearColor Colors[] = {Violet(), Green(), Red(), Gold(), Cyan(), Pink()};
    TSharedRef<SVerticalBox> Box = SNew(SVerticalBox);
    for (int32 I = 0; I < 6; ++I)
    {
        auto Line = [Get, I]() -> const FNexusStatLine* {
            const TArray<FNexusStatLine>* Stats = Get();
            return Stats && Stats->IsValidIndex(I) ? &(*Stats)[I] : nullptr;
        };
        Box->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 10.f)
        [
            SNew(SBox).Visibility_Lambda([Line]() { return Shown(Line() != nullptr); })
            [
                StatBar(TAttribute<FText>::CreateLambda([Line]() { return Line() ? Line()->Label : FText::GetEmpty(); }),
                        TAttribute<FText>::CreateLambda([Line]() {
                            const FNexusStatLine* L = Line();
                            if (!L)
                            {
                                return FText::GetEmpty();
                            }
                            return L->ValueText.IsEmpty() ? FText::AsNumber(FMath::RoundToInt(L->Value)) : L->ValueText;
                        }),
                        TAttribute<float>::CreateLambda([Line]() { return Line() && Line()->Max > 0.f ? Line()->Value / Line()->Max : 0.f; }),
                        Colors[I], Width)
            ]
        ];
    }
    return Box;
}

/** The left column on the Armor tab: one row per armor slot. */
TSharedRef<SWidget> ArmorSlotList(FSelf Self)
{
    TSharedRef<SVerticalBox> List = SNew(SVerticalBox);
    List->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 12.f)
    [
        Caps(TAttribute<FText>::CreateLambda([Self]() {
            if (!Self.IsValid())
            {
                return FText::GetEmpty();
            }
            int32 Count = 0;
            for (const FNexusArmorPiece& P : Self->Armor)
            {
                Count += P.IsValid() ? 1 : 0;
            }
            return FText::Format(LOCTEXT("EquippedCount", "EQUIPPED — {0} / {1}"), Count, UNexusLoadoutComponent::NumArmorSlots);
        }), FSlateColor(Muted()))
    ];
    for (int32 I = 0; I < UNexusLoadoutComponent::NumArmorSlots; ++I)
    {
        const ENexusArmorSlot Slot = static_cast<ENexusArmorSlot>(I);
        auto Get = [Self, Slot]() -> const FNexusItemInfo* {
            if (!Self.IsValid())
            {
                return nullptr;
            }
            const FNexusArmorPiece& P = Self->ArmorIn(Slot);
            return P.IsValid() ? &P.Item : nullptr;
        };
        auto Selected = [Self, Slot]() { return Self.IsValid() && Self->SelectedSlot == Slot; };
        List->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 6.f)
        [
            SNew(SButton)
            .ButtonStyle(FCoreStyle::Get(), "NoBorder")
        .IsFocusable(false) // Space/Enter would otherwise re-press the last button clicked (Space is also Jump)
            .ContentPadding(0.f)
            .OnClicked_Lambda([Self, Slot]() {
                if (Self.IsValid())
                {
                    Self->SelectArmorSlot(Slot);
                }
                return FReply::Handled();
            })
            [
                Outlined(TAttribute<FSlateColor>::CreateLambda([Selected]() { return FSlateColor(Selected() ? Violet() : Hairline()); }),
                         TAttribute<FSlateColor>::CreateLambda([Selected]() { return FSlateColor(Selected() ? Violet().CopyWithNewOpacity(0.12f) : FLinearColor(1.f, 1.f, 1.f, 0.03f)); }),
                         9.f, FMargin(10.f, 8.f),
                         SNew(SHorizontalBox)
                         + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 0.f, 10.f, 0.f)
                         [
                             // The rarity stripe: a filled bar for an equipped piece, a faint one for an empty slot.
                             SNew(SBox).WidthOverride(4.f).HeightOverride(30.f)
                             [
                                 SNew(SBorder).BorderImage(Rounded(2.f)).BorderBackgroundColor_Lambda([Get]() {
                                     return FSlateColor(Get() ? EdgeFor(Get()) : FLinearColor(1.f, 1.f, 1.f, 0.12f));
                                 })
                             ]
                         ]
                         + SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
                         [
                             SNew(SVerticalBox)
                             + SVerticalBox::Slot().AutoHeight()
                             [
                                 Caps(Upper(UNexusLoadoutComponent::SlotName(Slot)),
                                      TAttribute<FSlateColor>::CreateLambda([Selected]() { return FSlateColor(Selected() ? Hex(TEXT("c4b5fd")) : Dim()); }), 8)
                             ]
                             + SVerticalBox::Slot().AutoHeight().Padding(0.f, 2.f, 0.f, 0.f)
                             [
                                 Label(TAttribute<FText>::CreateLambda([Get]() { return Get() ? Get()->DisplayName : LOCTEXT("EmptySlot", "Empty"); }), 11,
                                       TAttribute<FSlateColor>::CreateLambda([Get]() { return FSlateColor(Get() ? RarityOf(Get()) : Faint()); }), true)
                             ]
                         ])
            ]
        ];
    }
    return List;
}

/** The left column on the Weapon tab: the weapon's preview card. */
TSharedRef<SWidget> WeaponSummary(FSelf Self)
{
    auto Get = [Self]() -> const FNexusItemInfo* { return Self.IsValid() && Self->Weapon.IsValid() ? &Self->Weapon.Item : nullptr; };
    return SNew(SVerticalBox)
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 12.f)
        [
            Caps(TAttribute<FText>::CreateLambda([Self]() {
                     return Self.IsValid() && Self->Weapon.IsValid()
                                ? FText::Format(LOCTEXT("WeaponHdr", "EQUIPPED WEAPON — {0}"), Upper(UNexusLoadoutComponent::ClassName(Self->Weapon.Class)))
                                : LOCTEXT("WeaponHdrNone", "EQUIPPED WEAPON");
                 }),
                 FSlateColor(Muted()))
        ]
        + SVerticalBox::Slot().AutoHeight()
        [
            ItemHeader(Get, 15, []() { return LOCTEXT("NoWeapon", "No weapon equipped"); })
        ]
        + SVerticalBox::Slot().AutoHeight()
        [
            SNew(SBox).Visibility_Lambda([Get]() { return Shown(Get() == nullptr); }).Padding(FMargin(0.f, 8.f, 0.f, 0.f))
            [
                Label(LOCTEXT("NoWeaponHint", "Equip one from your bag (B), or press 2 to draw the first one in it."), 10, FSlateColor(Dim()), false, true)
            ]
        ]
        + SVerticalBox::Slot().AutoHeight()
        [
            SNew(SBox).Visibility_Lambda([Get]() { return Shown(Get() != nullptr); })
            [
                SNew(SVerticalBox)
                + SVerticalBox::Slot().AutoHeight().Padding(0.f, 16.f)[Rule()]
                + SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 10.f)[Caps(LOCTEXT("WeaponStats", "WEAPON STATS"))]
                + SVerticalBox::Slot().AutoHeight()
                [
                    StatsBlock([Self]() { return Self.IsValid() ? &Self->Weapon.Stats : nullptr; }, 240.f)
                ]
            ]
        ];
}

/** One mod slot tile: slot name over the mod's name, outlined in the mod's rarity (or faint when empty). */
TSharedRef<SWidget> ModTile(FSelf Self, int32 Index)
{
    auto Get = [Self, Index]() -> const FNexusModSlotState* {
        const TArray<FNexusModSlotState>* Mods = Self.IsValid() ? Self->ActiveMods() : nullptr;
        return Mods && Mods->IsValidIndex(Index) ? &(*Mods)[Index] : nullptr;
    };
    auto Selected = [Self, Index]() { return Self.IsValid() && Self->SelectedModSlot == Index; };
    return SNew(SBox)
        .Visibility_Lambda([Get]() { return Get() ? EVisibility::Visible : EVisibility::Hidden; })
        .WidthOverride(124.f)
        .HeightOverride(62.f)
        .Padding(3.f)
        [
            SNew(SButton)
            .ButtonStyle(FCoreStyle::Get(), "NoBorder")
        .IsFocusable(false) // Space/Enter would otherwise re-press the last button clicked (Space is also Jump)
            .ContentPadding(0.f)
            .OnClicked_Lambda([Self, Index]() {
                if (Self.IsValid())
                {
                    Self->SelectModSlot(Index);
                }
                return FReply::Handled();
            })
            [
                Outlined(TAttribute<FSlateColor>::CreateLambda([Get, Selected]() {
                             if (Selected())
                             {
                                 return FSlateColor(FLinearColor(1.f, 1.f, 1.f, 0.85f));
                             }
                             const FNexusModSlotState* S = Get();
                             return FSlateColor(S && S->IsFilled() ? EdgeFor(&S->Mod) : FLinearColor(1.f, 1.f, 1.f, 0.16f));
                         }),
                         TAttribute<FSlateColor>::CreateLambda([Get]() {
                             const FNexusModSlotState* S = Get();
                             return FSlateColor(S && S->IsFilled() ? RarityOf(&S->Mod).CopyWithNewOpacity(0.1f) : FLinearColor(1.f, 1.f, 1.f, 0.02f));
                         }),
                         9.f, FMargin(8.f, 6.f),
                         SNew(SVerticalBox)
                         + SVerticalBox::Slot().AutoHeight()
                         [
                             Caps(TAttribute<FText>::CreateLambda([Get]() {
                                      const FNexusModSlotState* S = Get();
                                      if (!S)
                                      {
                                          return FText::GetEmpty();
                                      }
                                      const FText Name = Upper(UNexusLoadoutComponent::ModSlotName(S->SlotType));
                                      return S->bRequired ? FText::Format(LOCTEXT("ReqSlot", "{0} ·  REQ"), Name) : Name;
                                  }),
                                  TAttribute<FSlateColor>::CreateLambda([Get]() {
                                      const FNexusModSlotState* S = Get();
                                      return FSlateColor(S && S->IsFilled() ? RarityOf(&S->Mod) : Dim());
                                  }),
                                  8)
                         ]
                         + SVerticalBox::Slot().AutoHeight().Padding(0.f, 3.f, 0.f, 0.f)
                         [
                             SNew(STextBlock)
                             .Text_Lambda([Get]() {
                                 const FNexusModSlotState* S = Get();
                                 return S && S->IsFilled() ? S->Mod.DisplayName : LOCTEXT("EmptyMod", "Empty");
                             })
                             .Font(Font(9))
                             .ColorAndOpacity_Lambda([Get]() {
                                 const FNexusModSlotState* S = Get();
                                 return FSlateColor(S && S->IsFilled() ? Ink() : Faint());
                             })
                             .AutoWrapText(true)
                         ])
            ]
        ];
}

/** The bag list for whatever is selected: armor pieces for the slot, or mods that fit the selected mod slot. */
TSharedRef<SWidget> Candidates(FSelf Self)
{
    TSharedRef<SVerticalBox> List = SNew(SVerticalBox);
    List->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 10.f)
    [
        Caps(TAttribute<FText>::CreateLambda([Self]() {
            if (!Self.IsValid())
            {
                return FText::GetEmpty();
            }
            const TArray<FNexusModSlotState>* Mods = Self->ActiveMods();
            if (Mods && Mods->IsValidIndex(Self->SelectedModSlot))
            {
                return FText::Format(LOCTEXT("ModsFit", "MODS IN YOUR BAG THAT FIT — {0}"),
                                     Upper(UNexusLoadoutComponent::ModSlotName((*Mods)[Self->SelectedModSlot].SlotType)));
            }
            if (Self->Tab == ENexusLoadoutTab::Weapon)
            {
                return Self->Weapon.IsValid() ? LOCTEXT("PickModSlot", "PICK A MOD SLOT ABOVE") : FText::GetEmpty();
            }
            return FText::Format(LOCTEXT("PiecesFit", "IN YOUR BAG FOR {0} — OR PICK A MOD SLOT ABOVE"), Upper(UNexusLoadoutComponent::SlotName(Self->SelectedSlot)));
        }))
    ];
    for (int32 Row = 0; Row < UNexusLoadoutComponent::MaxCandidates; ++Row)
    {
        // Each row re-reads the candidate list, so rows always match the current bag and selection.
        auto Entry = [Self, Row](bool& bMod) -> int32 {
            if (!Self.IsValid())
            {
                return INDEX_NONE;
            }
            const TArray<int32> C = Self->GetCandidates(bMod);
            return C.IsValidIndex(Row) ? C[Row] : INDEX_NONE;
        };
        auto Item = [Self, Entry]() -> const FNexusItemInfo* {
            bool bMod = false;
            const int32 I = Entry(bMod);
            if (I == INDEX_NONE)
            {
                return nullptr;
            }
            return bMod ? &Self->BagMods[I].Item : &Self->BagArmor[I].Item;
        };
        List->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 6.f)
        [
            SNew(SBox).Visibility_Lambda([Item]() { return Shown(Item() != nullptr); })
            [
                Outlined(FSlateColor(Hairline()), FSlateColor(FLinearColor(1.f, 1.f, 1.f, 0.03f)), 8.f, FMargin(10.f, 6.f),
                         SNew(SHorizontalBox)
                         + SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
                         [
                             SNew(SButton)
                             .ButtonStyle(FCoreStyle::Get(), "NoBorder")
        .IsFocusable(false) // Space/Enter would otherwise re-press the last button clicked (Space is also Jump)
                             .ContentPadding(0.f)
                             .ToolTipText(LOCTEXT("InspectTip", "Inspect"))
                             .OnClicked_Lambda([Self, Item]() {
                                 if (Self.IsValid() && Item())
                                 {
                                     Self->Inspect(*Item());
                                 }
                                 return FReply::Handled();
                             })
                             [
                                 SNew(SHorizontalBox)
                                 + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 0.f, 10.f, 0.f)
                                 [
                                     SNew(SBox).WidthOverride(24.f).HeightOverride(24.f)
                                     [
                                         SNew(SBorder).BorderImage(Rounded(6.f)).BorderBackgroundColor_Lambda([Item]() {
                                             return FSlateColor(EdgeFor(Item()).CopyWithNewOpacity(0.3f));
                                         })
                                     ]
                                 ]
                                 + SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
                                 [
                                     SNew(SVerticalBox)
                                     + SVerticalBox::Slot().AutoHeight()
                                     [
                                         Label(TAttribute<FText>::CreateLambda([Item]() { return Item() ? Item()->DisplayName : FText::GetEmpty(); }), 11,
                                               TAttribute<FSlateColor>::CreateLambda([Item]() { return FSlateColor(RarityOf(Item())); }), true)
                                     ]
                                     + SVerticalBox::Slot().AutoHeight()
                                     [
                                         Label(TAttribute<FText>::CreateLambda([Item]() {
                                                   return Item() ? FText::Format(LOCTEXT("CandSub", "{0} · iLvl {1}"),
                                                                                 UNexusInventoryComponent::RarityName(Item()->Rarity), Item()->ItemLevel)
                                                                 : FText::GetEmpty();
                                               }),
                                               9, FSlateColor(Dim()))
                                     ]
                                 ]
                             ]
                         ]
                         + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
                         [
                             Button(TAttribute<FText>::CreateLambda([Self]() {
                                        const TArray<FNexusModSlotState>* Mods = Self.IsValid() ? Self->ActiveMods() : nullptr;
                                        return Mods && Mods->IsValidIndex(Self->SelectedModSlot) ? LOCTEXT("Attach", "Attach") : LOCTEXT("Equip", "Equip");
                                    }),
                                    Violet(), FOnClicked::CreateLambda([Self, Entry]() {
                                        bool bMod = false;
                                        const int32 I = Entry(bMod);
                                        if (Self.IsValid() && I != INDEX_NONE)
                                        {
                                            bMod ? Self->RequestAttachMod(I, Self->SelectedModSlot) : Self->RequestEquipArmor(I);
                                        }
                                        return FReply::Handled();
                                    }),
                                    true, false, 10)
                         ])
            ]
        ];
    }
    // The empty state, shown when nothing in the bag fits.
    List->AddSlot().AutoHeight()
    [
        SNew(SBox).Visibility_Lambda([Self]() {
            if (!Self.IsValid())
            {
                return EVisibility::Collapsed;
            }
            bool bMod = false;
            const TArray<int32> C = Self->GetCandidates(bMod);
            return Shown(C.Num() == 0 && (bMod || Self->Tab == ENexusLoadoutTab::Armor));
        })
        [
            Label(LOCTEXT("NothingFits", "Nothing in your bag fits here."), 10, FSlateColor(Faint()))
        ]
    ];
    return List;
}

/** The centre column: the subject's header and actions, mod slot tiles, then the bag list. */
TSharedRef<SWidget> Workbench(FSelf Self)
{
    TSharedRef<SUniformGridPanel> Tiles = SNew(SUniformGridPanel).SlotPadding(0.f);
    for (int32 I = 0; I < UNexusLoadoutComponent::MaxModSlots; ++I)
    {
        Tiles->AddSlot(I % 4, I / 4)[ModTile(Self, I)];
    }
    auto IsArmor = [Self]() { return Self.IsValid() && Self->Tab == ENexusLoadoutTab::Armor; };
    auto Piece = [Self]() -> const FNexusArmorPiece* { return Self.IsValid() ? &Self->ArmorIn(Self->SelectedSlot) : nullptr; };
    auto SelectedMod = [Self]() -> const FNexusModSlotState* {
        const TArray<FNexusModSlotState>* Mods = Self.IsValid() ? Self->ActiveMods() : nullptr;
        return Mods && Mods->IsValidIndex(Self->SelectedModSlot) ? &(*Mods)[Self->SelectedModSlot] : nullptr;
    };

    return SNew(SVerticalBox)
        // Armor tab only: the selected piece, its stats and transmog.
        + SVerticalBox::Slot().AutoHeight()
        [
            SNew(SBox).Visibility_Lambda([IsArmor]() { return Shown(IsArmor()); })
            [
                SNew(SVerticalBox)
                + SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 10.f)
                [
                    Caps(TAttribute<FText>::CreateLambda([Self]() {
                             return Self.IsValid() ? FText::Format(LOCTEXT("SelSlot", "SELECTED SLOT — {0}"), Upper(UNexusLoadoutComponent::SlotName(Self->SelectedSlot)))
                                                   : FText::GetEmpty();
                         }),
                         FSlateColor(Hex(TEXT("c4b5fd"))))
                ]
                + SVerticalBox::Slot().AutoHeight()
                [
                    SNew(SHorizontalBox)
                    + SHorizontalBox::Slot().FillWidth(1.f)
                    [
                        ItemHeader([Self]() { return SubjectItem(Self); }, 15, []() { return LOCTEXT("NothingEquipped", "Nothing equipped"); })
                    ]
                    + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
                    [
                        SNew(SBox).Visibility_Lambda([Piece]() { return Shown(Piece() && Piece()->IsValid()); })
                        [
                            Button(LOCTEXT("Unequip", "Unequip"), Muted(), FOnClicked::CreateLambda([Self]() {
                                       if (Self.IsValid())
                                       {
                                           Self->RequestUnequipArmor(Self->SelectedSlot);
                                       }
                                       return FReply::Handled();
                                   }),
                                   true, true, 10)
                        ]
                    ]
                ]
                + SVerticalBox::Slot().AutoHeight().Padding(0.f, 14.f, 0.f, 0.f)
                [
                    SNew(SBox).Visibility_Lambda([Piece]() { return Shown(Piece() && Piece()->IsValid()); })
                    [
                        StatsBlock([Self]() { return SubjectStats(Self); }, 500.f)
                    ]
                ]
                // Transmog: stats and mods are unaffected, only the rendered mesh changes.
                + SVerticalBox::Slot().AutoHeight().Padding(0.f, 2.f, 0.f, 0.f)
                [
                    SNew(SBox).Visibility_Lambda([Piece]() { return Shown(Piece() && Piece()->IsValid() && !Piece()->AppearanceOverride.IsEmpty()); })
                    [
                        Outlined(FSlateColor(Hairline()), FSlateColor(FLinearColor(1.f, 1.f, 1.f, 0.03f)), 9.f, FMargin(12.f, 8.f),
                                 SNew(SHorizontalBox)
                                 + SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
                                 [
                                     SNew(SVerticalBox)
                                     + SVerticalBox::Slot().AutoHeight()[Caps(LOCTEXT("Transmog", "APPEARANCE — TRANSMOG"), FSlateColor(Muted()), 8)]
                                     + SVerticalBox::Slot().AutoHeight().Padding(0.f, 2.f, 0.f, 0.f)
                                     [
                                         Label(TAttribute<FText>::CreateLambda([Piece]() {
                                                   const FNexusArmorPiece* P = Piece();
                                                   if (!P)
                                                   {
                                                       return FText::GetEmpty();
                                                   }
                                                   return P->bShowAppearance ? FText::Format(LOCTEXT("ShownAs", "Shown as {0} · stats unchanged"), P->AppearanceOverride)
                                                                             : FText::Format(LOCTEXT("ShownActual", "Showing the real piece · {0} available"), P->AppearanceOverride);
                                               }),
                                               10, TAttribute<FSlateColor>::CreateLambda([Piece]() {
                                                   return FSlateColor(Piece() && Piece()->bShowAppearance ? Hex(TEXT("6ee7b7")) : Muted());
                                               }))
                                     ]
                                 ]
                                 + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
                                 [
                                     Button(TAttribute<FText>::CreateLambda([Piece]() {
                                                return Piece() && Piece()->bShowAppearance ? LOCTEXT("TransmogOn", "Override: On") : LOCTEXT("TransmogOff", "Override: Off");
                                            }),
                                            Green(), FOnClicked::CreateLambda([Self]() {
                                                if (Self.IsValid())
                                                {
                                                    Self->ToggleAppearanceOverride(Self->SelectedSlot);
                                                }
                                                return FReply::Handled();
                                            }),
                                            true, true, 9)
                                 ])
                    ]
                ]
                + SVerticalBox::Slot().AutoHeight().Padding(0.f, 14.f)[Rule()]
            ]
        ]
        // Both tabs: the mod slots.
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 8.f)
        [
            SNew(SHorizontalBox)
            + SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
            [
                Caps(TAttribute<FText>::CreateLambda([Self]() {
                    if (!Self.IsValid())
                    {
                        return FText::GetEmpty();
                    }
                    if (Self->Tab == ENexusLoadoutTab::Weapon)
                    {
                        return Self->Weapon.IsValid()
                                   ? FText::Format(LOCTEXT("WeaponSlots", "MOD SLOTS — {0}"), Upper(UNexusLoadoutComponent::ClassName(Self->Weapon.Class)))
                                   : LOCTEXT("NoWeaponSlots", "MOD SLOTS — EQUIP A WEAPON FIRST");
                    }
                    const FNexusArmorPiece& P = Self->ArmorIn(Self->SelectedSlot);
                    return P.IsValid() ? FText::Format(LOCTEXT("ArmorSlots", "MOD SLOTS — {0}"), Upper(UNexusLoadoutComponent::WeightName(P.Weight)))
                                       : LOCTEXT("NoSlots", "MOD SLOTS — EQUIP A PIECE FIRST");
                }))
            ]
            + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
            [
                SNew(SBox).Visibility_Lambda([SelectedMod]() { return Shown(SelectedMod() && SelectedMod()->IsFilled()); })
                [
                    Button(LOCTEXT("Detach", "Detach to Bag"), Muted(), FOnClicked::CreateLambda([Self]() {
                               if (Self.IsValid())
                               {
                                   Self->RequestDetachMod(Self->SelectedModSlot);
                               }
                               return FReply::Handled();
                           }),
                           true, true, 9)
                ]
            ]
        ]
        + SVerticalBox::Slot().AutoHeight()[Tiles]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 6.f, 0.f, 0.f)
        [
            Label(LOCTEXT("TileLegend", "Outlined: a mod is fitted, in its rarity's colour · faint: empty · REQ: can be swapped, never emptied."), 9,
                  FSlateColor(Faint()), false, true)
        ]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 14.f)[Rule()]
        + SVerticalBox::Slot().AutoHeight()[Candidates(Self)];
}

/** The right column: the ItemCard_Detail tooltip for the last item clicked. */
TSharedRef<SWidget> InspectCard(FSelf Self)
{
    auto Get = [Self]() -> const FNexusItemInfo* { return Self.IsValid() && Self->Inspected.IsValid() ? &Self->Inspected : nullptr; };
    TSharedRef<SVerticalBox> Affixes = SNew(SVerticalBox);
    for (int32 I = 0; I < UNexusLoadoutComponent::MaxAffixes; ++I)
    {
        Affixes->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 7.f)
        [
            SNew(SBox).Visibility_Lambda([Get, I]() { return Shown(Get() && Get()->Affixes.IsValidIndex(I)); })
            [
                Label(TAttribute<FText>::CreateLambda([Get, I]() { return Get() && Get()->Affixes.IsValidIndex(I) ? Get()->Affixes[I] : FText::GetEmpty(); }), 11,
                      FSlateColor(Hex(TEXT("dce3eb"))), false, true)
            ]
        ];
    }

    // Real items have no level, rolls or trading rules yet: leave those parts out rather than make them up.
    auto Rolls = [Get]() { return Shown(Get() && Get()->ItemLevel > 0); };

    const TSharedRef<SWidget> Body =
        SNew(SVerticalBox)
        + SVerticalBox::Slot().AutoHeight()
        [
            SNew(SHorizontalBox)
            + SHorizontalBox::Slot().FillWidth(1.f).HAlign(HAlign_Left)
            [
                Chip(TAttribute<FText>::CreateLambda([Get]() { return Get() ? Upper(UNexusInventoryComponent::RarityName(Get()->Rarity)) : FText::GetEmpty(); }),
                     TAttribute<FSlateColor>::CreateLambda([Get]() { return FSlateColor(Get() && Get()->IsRelic() ? Hex(TEXT("f3e8ff")) : RarityOf(Get())); }))
            ]
            + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
            [
                Label(TAttribute<FText>::CreateLambda([Get]() {
                          return Get() && Get()->ItemLevel > 0 ? FText::Format(LOCTEXT("ItemLevel", "Item Level {0}"), Get()->ItemLevel) : FText::GetEmpty();
                      }),
                      10, FSlateColor(Dim()))
            ]
        ]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 14.f, 0.f, 0.f)
        [
            Label(TAttribute<FText>::CreateLambda([Get]() { return Get() ? Get()->DisplayName : FText::GetEmpty(); }), 17,
                  TAttribute<FSlateColor>::CreateLambda([Get]() { return FSlateColor(Get() && Get()->IsRelic() ? Prismatic() : RarityOf(Get())); }), true, true)
        ]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 3.f, 0.f, 0.f)
        [
            Label(TAttribute<FText>::CreateLambda([Get]() { return Get() ? Get()->Subtitle : FText::GetEmpty(); }), 10,
                  TAttribute<FSlateColor>::CreateLambda([Get]() { return FSlateColor(Get() && Get()->IsRelic() ? Hex(TEXT("9684b3")) : RarityOf(Get()).CopyWithNewOpacity(0.75f)); }),
                  false, true)
        ]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 16.f)[Rule()]
        + SVerticalBox::Slot().AutoHeight()
        [
            SNew(SBox).Visibility_Lambda([Get]() { return Shown(Get() && !Get()->Description.IsEmpty()); })
            [
                Label(TAttribute<FText>::CreateLambda([Get]() { return Get() ? Get()->Description : FText::GetEmpty(); }), 11,
                      FSlateColor(Hex(TEXT("dce3eb"))), false, true)
            ]
        ]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 10.f)
        [
            SNew(SBox).Visibility_Lambda(Rolls)
            [
                Caps(TAttribute<FText>::CreateLambda([Get]() {
                    if (!Get())
                    {
                        return FText::GetEmpty();
                    }
                    return Get()->IsRelic() ? LOCTEXT("FixedKit", "FIXED KIT — NO ROLLED AFFIXES")
                                            : FText::Format(LOCTEXT("Rolled", "ROLLED AFFIXES — {0}"), Get()->Affixes.Num());
                }))
            ]
        ]
        + SVerticalBox::Slot().AutoHeight()[Affixes]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 8.f, 0.f, 0.f)
        [
            SNew(SBox).Visibility_Lambda([Get]() { return Shown(Get() && !Get()->UniqueName.IsEmpty()); })
            [
                Outlined(TAttribute<FSlateColor>::CreateLambda([Get]() { return FSlateColor((Get() && Get()->IsRelic() ? Violet() : RarityOf(Get())).CopyWithNewOpacity(0.3f)); }),
                         TAttribute<FSlateColor>::CreateLambda([Get]() { return FSlateColor((Get() && Get()->IsRelic() ? Violet() : RarityOf(Get())).CopyWithNewOpacity(0.1f)); }),
                         9.f, FMargin(12.f),
                         SNew(SVerticalBox)
                         + SVerticalBox::Slot().AutoHeight()
                         [
                             Label(TAttribute<FText>::CreateLambda([Get]() {
                                       if (!Get())
                                       {
                                           return FText::GetEmpty();
                                       }
                                       return FText::Format(Get()->IsRelic() ? LOCTEXT("ActiveAbility", "Active Ability — {0}") : LOCTEXT("UniquePassive", "Unique — {0}"),
                                                            Get()->UniqueName);
                                   }),
                                   11, TAttribute<FSlateColor>::CreateLambda([Get]() { return FSlateColor(Get() && Get()->IsRelic() ? Hex(TEXT("f3e8ff")) : RarityOf(Get())); }), true)
                         ]
                         + SVerticalBox::Slot().AutoHeight().Padding(0.f, 5.f, 0.f, 0.f)
                         [
                             Label(TAttribute<FText>::CreateLambda([Get]() { return Get() ? Get()->UniqueText : FText::GetEmpty(); }), 10,
                                   FSlateColor(Hex(TEXT("d8cce8"))), false, true)
                         ])
            ]
        ]
        + SVerticalBox::Slot().AutoHeight()
        [
            SNew(SBox).Visibility_Lambda(Rolls)
            [
                SNew(SVerticalBox)
                + SVerticalBox::Slot().AutoHeight().Padding(0.f, 16.f)[Rule()]
                + SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Left)
                [
                    SNew(SHorizontalBox)
                    + SHorizontalBox::Slot().AutoWidth().Padding(0.f, 0.f, 8.f, 0.f)
                    [
                        Chip(TAttribute<FText>::CreateLambda([Get]() {
                                 if (!Get())
                                 {
                                     return FText::GetEmpty();
                                 }
                                 if (Get()->IsRelic())
                                 {
                                     return Get()->bAccountBound ? LOCTEXT("Bound", "ACCOUNT-BOUND") : LOCTEXT("BindsOnEquip", "BINDS ON EQUIP");
                                 }
                                 return LOCTEXT("Tradeable", "TRADEABLE");
                             }),
                             TAttribute<FSlateColor>::CreateLambda([Get]() { return FSlateColor(Get() && Get()->IsRelic() ? Hex(TEXT("c4b5fd")) : Hex(TEXT("6ee7b7"))); }))
                    ]
                    + SHorizontalBox::Slot().AutoWidth()
                    [
                        SNew(SBox).Visibility_Lambda([Get]() { return Shown(Get() && Get()->Rarity == ENexusItemRarity::Legendary); })
                        [
                            Chip(LOCTEXT("HighFee", "HIGH LISTING-FEE TIER"), FSlateColor(Gold()))
                        ]
                    ]
                ]
                + SVerticalBox::Slot().AutoHeight().Padding(0.f, 12.f, 0.f, 0.f)
                [
                    Label(TAttribute<FText>::CreateLambda([Get]() {
                              if (!Get())
                              {
                                  return FText::GetEmpty();
                              }
                              if (Get()->IsRelic())
                              {
                                  return LOCTEXT("RelicNote", "Not listable, not tradeable. Binding, not drop odds, is what keeps this tier rare: the Exchange can never sell endgame power.");
                              }
                              if (Get()->Rarity == ENexusItemRarity::Legendary)
                              {
                                  return LOCTEXT("LegendNote", "Every tier up to Legendary rolls on one shared affix curve. Listing on the Exchange costs the high fee tier: 2% to list, 5% of the sale.");
                              }
                              return LOCTEXT("TradeNote", "Rolled on the shared affix curve. Tradeable and listable on the Exchange.");
                          }),
                          9, FSlateColor(Dim()), false, true)
                ]
            ]
        ];

    return SNew(SBorder)
        .BorderImage(Rounded(14.f))
        .BorderBackgroundColor_Lambda([Get]() { return FSlateColor(Get() ? EdgeFor(Get()).CopyWithNewOpacity(Get()->IsRelic() ? 1.f : 0.7f) : Hairline()); })
        .Padding(1.5f)
        [
            SNew(SBorder)
            .BorderImage(Rounded(13.f))
            .BorderBackgroundColor_Lambda([Get]() {
                return FSlateColor(Get() && !Get()->IsRelic() ? FMath::Lerp(Card(), RarityOf(Get()), 0.012f).CopyWithNewOpacity(0.97f)
                                                             : Hex(TEXT("0b0c10"), 0.97f));
            })
            .Padding(22.f)
            [
                SNew(SOverlay)
                + SOverlay::Slot()
                [
                    SNew(SBox).Visibility_Lambda([Get]() { return Shown(Get() != nullptr); })[Body]
                ]
                + SOverlay::Slot().VAlign(VAlign_Center).HAlign(HAlign_Center)
                [
                    SNew(SBox).Visibility_Lambda([Get]() { return Shown(Get() == nullptr); })
                    [
                        Label(LOCTEXT("InspectHint", "Click any item to inspect it."), 11, FSlateColor(Faint()))
                    ]
                ]
            ]
        ];
}
} // namespace

void UNexusLoadoutComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
    Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
    if (bOpen)
    {
        SyncWeapon();
    }
    if (Widget.IsValid() || !IsLocalPlayerPawn())
    {
        return;
    }
    const APlayerController* PC = Cast<APlayerController>(CastChecked<APawn>(GetOwner())->GetController());
    UGameViewportClient* Viewport = GetWorld() ? GetWorld()->GetGameViewport() : nullptr;
    if (!PC || !PC->GetLocalPlayer() || !Viewport)
    {
        return;
    }

    FSelf Self(this);
    auto IsArmor = [Self]() { return Self.IsValid() && Self->Tab == ENexusLoadoutTab::Armor; };

    const TSharedRef<SWidget> Header =
        SNew(SHorizontalBox)
        + SHorizontalBox::Slot().FillWidth(1.f)
        [
            SNew(SVerticalBox)
            + SVerticalBox::Slot().AutoHeight()
            [
                Caps(TAttribute<FText>::CreateLambda([IsArmor]() { return IsArmor() ? LOCTEXT("ArmorKicker", "ARMOR & EQUIPMENT") : LOCTEXT("WeaponKicker", "WEAPON CUSTOMIZATION"); }),
                     FSlateColor(Dim()), 9)
            ]
            + SVerticalBox::Slot().AutoHeight().Padding(0.f, 3.f, 0.f, 0.f)
            [
                Label(TAttribute<FText>::CreateLambda([IsArmor]() {
                          return IsArmor() ? LOCTEXT("ArmorTitle", "Loadout — Equip & Transmog") : LOCTEXT("WeaponTitle", "Mod & Attachment System");
                      }),
                      17, FSlateColor(Ink()), true)
            ]
        ]
        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 0.f, 8.f, 0.f)
        [
            TabPill(Self, ENexusLoadoutTab::Armor, LOCTEXT("ArmorTab", "Armor"), Violet())
        ]
        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 0.f, 18.f, 0.f)
        [
            TabPill(Self, ENexusLoadoutTab::Weapon, LOCTEXT("WeaponTab", "Weapon"), Cyan())
        ]
        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
        [
            Button(LOCTEXT("Close", "Close"), Muted(), FOnClicked::CreateLambda([Self]() {
                       if (Self.IsValid())
                       {
                           Self->ClosePanel();
                       }
                       return FReply::Handled();
                   }),
                   true, true, 10)
        ];

    const TSharedRef<SWidget> Left =
        SNew(SWidgetSwitcher)
        .WidgetIndex_Lambda([IsArmor]() { return IsArmor() ? 0 : 1; })
        + SWidgetSwitcher::Slot()[ArmorSlotList(Self)]
        + SWidgetSwitcher::Slot()[WeaponSummary(Self)];

    const TSharedRef<SWidget> Body =
        SNew(SHorizontalBox)
        + SHorizontalBox::Slot().AutoWidth()
        [
            SNew(SBox).WidthOverride(280.f).HeightOverride(660.f)
            [
                Panel(Left)
            ]
        ]
        + SHorizontalBox::Slot().AutoWidth().Padding(16.f, 0.f)
        [
            SNew(SBox).WidthOverride(560.f).HeightOverride(660.f)
            [
                Panel(SNew(SScrollBox).ScrollBarThickness(FVector2f(4.f, 4.f)) + SScrollBox::Slot()[Workbench(Self)],
                      TAttribute<FSlateColor>::CreateLambda([IsArmor]() {
                          return FSlateColor((IsArmor() ? Violet() : Cyan()).CopyWithNewOpacity(0.25f));
                      }),
                      FMargin(22.f))
            ]
        ]
        + SHorizontalBox::Slot().AutoWidth()
        [
            SNew(SBox).WidthOverride(360.f).HeightOverride(660.f)
            [
                InspectCard(Self)
            ]
        ];

    const TSharedRef<SWidget> Footer =
        SNew(SHorizontalBox)
        + SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
        [
            Label(TAttribute<FText>::CreateLambda([Self]() { return Self.IsValid() ? Self->Status : FText::GetEmpty(); }), 11, FSlateColor(Hex(TEXT("6ee7b7"))))
        ]
        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
        [
            Label(LOCTEXT("Help", "Click a slot to see what fits · click an item to inspect it · I or Esc to close"), 10, FSlateColor(Dim()))
        ];

    Widget = SNew(SOverlay)
        .Visibility_Lambda([Self]() {
            return Self.IsValid() && Self->IsOpen() && Self->IsLocalPlayerPawn() ? EVisibility::Visible : EVisibility::Collapsed;
        })
        + SOverlay::Slot()
        [
            SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).BorderBackgroundColor(FLinearColor(0.f, 0.f, 0.f, 0.55f))
        ]
        + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
        [
            SNew(SBorder)
            .BorderImage(Rounded(16.f))
            .BorderBackgroundColor(Backdrop())
            .Padding(FMargin(28.f, 22.f))
            [
                SNew(SVerticalBox)
                + SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 18.f)[Header]
                + SVerticalBox::Slot().AutoHeight()[Body]
                + SVerticalBox::Slot().AutoHeight().Padding(0.f, 14.f, 0.f, 0.f)[Footer]
            ]
        ];

    WidgetPlayer = PC->GetLocalPlayer();
    Viewport->AddViewportWidgetForPlayer(PC->GetLocalPlayer(), Widget.ToSharedRef(), 10);
}

void UNexusLoadoutComponent::EndPlay(const EEndPlayReason::Type Reason)
{
    UGameViewportClient* Viewport = GetWorld() ? GetWorld()->GetGameViewport() : nullptr;
    if (Widget.IsValid() && Viewport && WidgetPlayer.IsValid())
    {
        Viewport->RemoveViewportWidgetForPlayer(WidgetPlayer.Get(), Widget.ToSharedRef());
    }
    Widget.Reset();
    WidgetPlayer.Reset();
    Super::EndPlay(Reason);
}

#undef LOCTEXT_NAMESPACE
