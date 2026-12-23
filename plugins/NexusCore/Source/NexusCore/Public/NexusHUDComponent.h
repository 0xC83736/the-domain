#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "NexusHUDComponent.generated.h"

class SWidget;
class UInputAction;
class UInputMappingContext;
class ULocalPlayer;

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
 * UNexusHUDComponent
 *
 * The player's heads-up display. Put it on the player's pawn; only a locally
 * controlled player shows it. It draws:
 *  - a crosshair in the middle, coloured by what the terrain tool points at
 *    (cyan: you can dig or build there; red: you can't; white: anything else);
 *  - a compass strip along the top (0 degrees of yaw is north);
 *  - where you are in the top-left corner ("Regolith · Dig Site");
 *  - the brush size and dig/build keys while aiming at ground you can edit;
 *  - a hotbar slot at the bottom for the terrain tool, lit while it is
 *    equipped, with the key that equips it;
 *  - key hints in the bottom-right corner (Hints).
 *
 * Key names come from Controls, the player's mapping context, so they match
 * the real bindings. The HUD hides while the avatar editor or the pause
 * menu is open.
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

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD")
    FLinearColor EditableColor = FLinearColor(0.13f, 0.83f, 0.93f);

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD")
    FLinearColor ForbiddenColor = FLinearColor(1.f, 0.25f, 0.2f);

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

    /** Whether the hotbar slot is lit: the terrain tool is equipped. */
    UFUNCTION(BlueprintPure, Category = "HUD")
    bool IsToolEquipped() const;

    virtual void TickComponent(float DeltaTime, ELevelTick TickType,
                               FActorComponentTickFunction* ThisTickFunction) override;

protected:
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
    bool IsLocalPlayerPawn() const;

    TSharedPtr<SWidget> Widget;
    TWeakObjectPtr<ULocalPlayer> WidgetPlayer;
};
