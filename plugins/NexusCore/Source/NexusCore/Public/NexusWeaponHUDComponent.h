#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "NexusWeaponHUDComponent.generated.h"

class SWidget;

/** Which resource readout the equipped weapon shows — one at a time, per class. */
UENUM(BlueprintType)
enum class ENexusWeaponResourceKind : uint8
{
    /** No weapon equipped, or one with no resource readout (e.g. melee). */
    None,
    /** Ammo counter with a reload radial. */
    Ammo,
    /** A heat gauge that overheats past 1. */
    Heat,
    /** A Focus/Mana bar with a cast-cost notch. */
    Focus,
};

/**
 * UNexusWeaponHUDComponent
 *
 * The equipped weapon's resource readout, at the end of the HUD's hotbar
 * row (UNexusHUDComponent draws it there with BuildReadout): an ammo
 * counter with a reload ring, a heat gauge, or a Focus/Mana bar with a
 * cast-cost notch, depending on ResourceKind — one readout at a time,
 * matching the Weapon HUD board's "by class" framing. Hidden entirely
 * while ResourceKind is None.
 *
 * Local UI state only — nexus_combat/nexus_equipment aren't wired to the
 * UE5 client yet; SetAmmo/SetHeat/SetFocus are the seam a real
 * weapon-state push will call through.
 */
UCLASS(ClassGroup = (Nexus), meta = (BlueprintSpawnableComponent))
class NEXUSCORE_API UNexusWeaponHUDComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    UNexusWeaponHUDComponent();

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "WeaponHUD")
    ENexusWeaponResourceKind ResourceKind = ENexusWeaponResourceKind::None;

    // --- Ammo ---
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "WeaponHUD|Ammo")
    int32 AmmoInMag = 0;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "WeaponHUD|Ammo")
    int32 MagSize = 0;

    /** Rounds in the bag that a reload could use, shown after the magazine; negative (free reloads) shows MagSize instead. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "WeaponHUD|Ammo")
    int32 ReserveAmmo = -1;

    /** 0: not reloading. Counts down from 1 to 0 over the reload — the radial drains as it completes. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "WeaponHUD|Ammo", meta = (ClampMin = "0", ClampMax = "1"))
    float ReloadRemaining01 = 0.f;

    // --- Heat ---
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "WeaponHUD|Heat", meta = (ClampMin = "0", ClampMax = "1"))
    float Heat01 = 0.f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "WeaponHUD|Heat")
    bool bOverheated = false;

    // --- Focus / Mana ---
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "WeaponHUD|Focus")
    float Focus = 0.f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "WeaponHUD|Focus")
    float MaxFocus = 100.f;

    /** Where the next cast's cost notch sits, 0..1 of MaxFocus. Negative hides the notch. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "WeaponHUD|Focus")
    float NextCastCost = -1.f;

    UFUNCTION(BlueprintPure, Category = "WeaponHUD")
    float GetFocus01() const { return MaxFocus > 0.f ? FMath::Clamp(Focus / MaxFocus, 0.f, 1.f) : 0.f; }

    /** Where the cost notch draws, 0..1; negative when NextCastCost is hidden or MaxFocus is non-positive. */
    UFUNCTION(BlueprintPure, Category = "WeaponHUD")
    float GetCastCostNotch01() const { return (NextCastCost >= 0.f && MaxFocus > 0.f) ? FMath::Clamp(NextCastCost / MaxFocus, 0.f, 1.f) : -1.f; }

    UFUNCTION(BlueprintPure, Category = "WeaponHUD")
    bool IsHUDVisible() const;

    /** The readout itself, laid out in board pixels and bound live to this component. */
    TSharedRef<SWidget> BuildReadout() const;
};
