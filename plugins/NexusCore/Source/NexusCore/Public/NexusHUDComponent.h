#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "NexusHUDComponent.generated.h"

class SWidget;
class UInputAction;
class UInputMappingContext;
class ULocalPlayer;
class UNexusItemDefinition;

/** A key hint in the HUD's corner, e.g. "P  Avatar". */
USTRUCT(BlueprintType)
struct NEXUSCORE_API FNexusHUDHint
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD")
    TObjectPtr<UInputAction> Action;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD")
    FText Label;
};

/**
 * One of up to four ability slots on the hotbar, after the terrain
 * tool's and the weapon's, which have gameplay behind them already.
 */
USTRUCT(BlueprintType)
struct NEXUSCORE_API FNexusAbilitySlot
{
    GENERATED_BODY()

    /** Named for its key hint, the same way Hints reads a label from Controls. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD")
    TObjectPtr<UInputAction> Action;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD")
    FText DisplayName;

    /** Dashed and dim until unlocked — matches the skill tree's gate convention. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD")
    bool bUnlocked = false;

    /** 0: ready. 1: just used; the ring drains from full to empty as it recovers. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD", meta = (ClampMin = "0", ClampMax = "1"))
    float CooldownRemaining01 = 0.f;
};

/** A nearby player's dot on the minimap, relative to this player. */
USTRUCT(BlueprintType)
struct NEXUSCORE_API FNexusMinimapBlip
{
    GENERATED_BODY()

    /** Metres east (+X) and north (+Y) of this player — not screen pixels. */
    UPROPERTY(BlueprintReadOnly, Category = "HUD")
    FVector2D OffsetMetres = FVector2D::ZeroVector;
};

/**
 * UNexusHUDComponent
 *
 * The player's heads-up display. Put it on the player's pawn; only a locally
 * controlled player shows it. It draws:
 *  - a crosshair in the middle, coloured by what the terrain tool points at
 *    (cyan: you can dig or build there; red: you can't; white: anything else);
 *  - a compass ruler along the top (0 degrees of yaw is north), with
 *    where you are under it ("REGOLITH · DIG SITE");
 *  - the brush size and dig/build keys while aiming at ground you can edit;
 *  - a hotbar of round slots at the bottom: the terrain tool, the weapon
 *    and any AbilitySlots, each with its key and lit while in use, then
 *    the weapon's ammunition (UNexusWeaponHUDComponent);
 *  - a health bar in the bottom-left corner (Health01), and while the
 *    player burns a glow round the edges of the view (Burning01);
 *  - the tracked objective in the top-left corner (ObjectiveText),
 *    with an optional progress bar (ObjectiveProgress01);
 *  - a minimap in the bottom-right corner: a north-up ring with this
 *    player's heading and nearby players' blips (GetMinimapBlips);
 *  - the wallet's Shards balance in the top-right corner (ShardsBalance);
 *  - a contextual interact prompt just below the crosshair
 *    (InteractPromptText), one callout shared by every interaction;
 *  - key hints in the bottom-right corner (Hints).
 *
 * Key names come from Controls, the player's mapping context, so they match
 * the real bindings. The HUD hides while the avatar editor, the pause
 * menu or a full-screen panel is open. The look follows the First-Person
 * HUD board: bare bars and rings, no boxes.
 */
UCLASS(ClassGroup = (Nexus), meta = (BlueprintSpawnableComponent))
class NEXUSCORE_API UNexusHUDComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    UNexusHUDComponent();

    /** The mapping context key names are read from. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD")
    TObjectPtr<UInputMappingContext> Controls;

    /** Shown bottom-right, in order. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD")
    TArray<FNexusHUDHint> Hints;

    /** Named in the brush readout. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD")
    TObjectPtr<UInputAction> DigAction;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD")
    TObjectPtr<UInputAction> BuildAction;

    /** Named on the terrain tool's hotbar slot. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD")
    TObjectPtr<UInputAction> EquipAction;

    /** Named on the weapon's hotbar slot. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD")
    TObjectPtr<UInputAction> WeaponAction;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD")
    FLinearColor EditableColor = FLinearColor(0.13f, 0.83f, 0.93f);

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD")
    FLinearColor ForbiddenColor = FLinearColor(1.f, 0.25f, 0.2f);

    /** Hotbar slots after the terrain tool's and the weapon's. Up to four are drawn; the rest are ignored. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD")
    TArray<FNexusAbilitySlot> AbilitySlots;

    /** 0..1. Draws as the bottom-left health bar. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD", meta = (ClampMin = "0", ClampMax = "1"))
    float Health01 = 1.f;

    /** 0..1: how much of the burning effect to draw. UNexusHealthComponent sets this and Health01. */
    UPROPERTY(BlueprintReadWrite, Category = "HUD")
    float Burning01 = 0.f;

    /** The tracked objective; empty hides the whole tracker. The quest journal fills it from the active quest. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD")
    FText ObjectiveText;

    /** 0..1 draws a thin progress bar under ObjectiveText; negative hides it (text-only objective). */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD", meta = (ClampMin = "-1", ClampMax = "1"))
    float ObjectiveProgress01 = -1.f;

    /** How far the minimap's ring reaches, in metres, at MinimapRangeMetres from centre to edge. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD")
    float MinimapRangeMetres = 40.f;

    /** Every ANexusRemotePlayer within MinimapRangeMetres, as an offset from this player. */
    UFUNCTION(BlueprintPure, Category = "HUD")
    TArray<FNexusMinimapBlip> GetMinimapBlips() const;

    /** The wallet's Shards balance — a single global number, not per-realm (economy-system.md §1). */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD")
    int64 ShardsBalance = 0;

    /** Shown as the contextual interact prompt, e.g. "E   Open Chest"; empty hides it. One callout for every request_*-backed interaction. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD")
    FText InteractPromptText;

    /** "1,234,567" grouped for readability, same convention as a fuller wallet display would use. */
    UFUNCTION(BlueprintPure, Category = "HUD")
    FText GetWalletText() const;

    UFUNCTION(BlueprintPure, Category = "HUD")
    bool IsHUDVisible() const;

    UFUNCTION(BlueprintPure, Category = "HUD")
    FLinearColor GetCrosshairColor() const;

    /** The view's compass heading in degrees, 0 (north) to 360. */
    UFUNCTION(BlueprintPure, Category = "HUD")
    float GetHeading() const;

    /** "N", "NE", ... for the nearest of the eight compass points. */
    static FText HeadingLabel(float Heading);

    UFUNCTION(BlueprintPure, Category = "HUD")
    FText GetLocationText() const;

    /** Empty unless the terrain tool points at ground: the brush size and how to dig and build, or why not. */
    UFUNCTION(BlueprintPure, Category = "HUD")
    FText GetToolText() const;

    UFUNCTION(BlueprintPure, Category = "HUD")
    FText GetHintsText() const;

    /** The terrain tool's hotbar slot: its key and name, e.g. "1   Terrain Tool". Empty without a tool. */
    UFUNCTION(BlueprintPure, Category = "HUD")
    FText GetHotbarText() const;

    /** The weapon's hotbar slot, e.g. "2   M1911 Pistol"; empty (and hidden) with no weapon equipped or in the bag. */
    UFUNCTION(BlueprintPure, Category = "HUD")
    FText GetWeaponSlotText() const;

    /** The equipped weapon, else the first one in the bag that could be; null with neither. */
    const UNexusItemDefinition* GetWeaponSlotItem() const;

    /** Whether the hotbar slot is lit: the terrain tool is equipped. */
    UFUNCTION(BlueprintPure, Category = "HUD")
    bool IsToolEquipped() const;

    /** A hit that landed, as it is shown: a number floating up from where it struck. */
    struct FDamageNumber
    {
        FVector World = FVector::ZeroVector;
        float Amount = 0.f;
        bool bKill = false;
        double Start = 0.0;
        /** Sideways shift on screen, so hits in quick succession don't stack. */
        float Offset = 0.f;
    };

    /**
     * Shows a hit that landed: the hit marker round the crosshair (larger and
     * red for a kill) and Damage floating up from WorldLocation. Called for
     * each hit the realm server confirms on an NPC (UNexusNetSubsystem::OnNpcHit).
     */
    UFUNCTION(BlueprintCallable, Category = "HUD")
    void ShowHit(FVector WorldLocation, float Damage, bool bKill);

    /** How long a hit marker shows, and a kill marker, in seconds. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD")
    float HitMarkerSeconds = 0.25f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD")
    float KillMarkerSeconds = 0.5f;

    /** How long a damage number floats, in seconds. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD")
    float DamageNumberSeconds = 0.9f;

    /** 1 just after a hit, fading to 0 (none showing). */
    UFUNCTION(BlueprintPure, Category = "HUD")
    float GetHitMarker01() const;

    /** Whether the showing hit marker is for a kill. */
    UFUNCTION(BlueprintPure, Category = "HUD")
    bool IsKillMarker() const { return bKillMarker; }

    /** The damage numbers still floating. */
    const TArray<FDamageNumber>& GetDamageNumbers() const { return DamageNumbers; }

    /** Seconds on the clock hit markers and numbers use (real time, so they fade while paused too). */
    double HudNow() const;

    virtual void TickComponent(float DeltaTime, ELevelTick TickType,
                               FActorComponentTickFunction* ThisTickFunction) override;

protected:
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
    bool IsLocalPlayerPawn() const;

    /** The realm server confirmed a hit this player asked for. */
    UFUNCTION()
    void HandleNpcHit(int64 Instance, float Damage, float HealthLeft, bool bKilled, FVector Location);

    TArray<FDamageNumber> DamageNumbers;
    double HitMarkerAt = -100.0;
    bool bKillMarker = false;
    bool bListeningForHits = false;
    int32 NextNumberSide = 0;

    TSharedPtr<SWidget> Widget;
    TWeakObjectPtr<ULocalPlayer> WidgetPlayer;
};
