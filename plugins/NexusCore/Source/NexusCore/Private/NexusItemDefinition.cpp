#include "NexusItemDefinition.h"

#define LOCTEXT_NAMESPACE "NexusItem"

FText UNexusItemDefinition::KindName(ENexusItemKind Kind)
{
    switch (Kind)
    {
    case ENexusItemKind::Weapon:
        return LOCTEXT("KindWeapon", "Weapon");
    case ENexusItemKind::Armor:
        return LOCTEXT("KindArmor", "Armor");
    case ENexusItemKind::Ammo:
        return LOCTEXT("KindAmmo", "Ammo");
    case ENexusItemKind::Material:
        return LOCTEXT("KindMaterial", "Material");
    case ENexusItemKind::Consumable:
        return LOCTEXT("KindConsumable", "Consumable");
    default:
        return LOCTEXT("KindGear", "Gear");
    }
}

#undef LOCTEXT_NAMESPACE
