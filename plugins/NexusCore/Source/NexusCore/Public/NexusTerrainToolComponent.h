#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "NexusTerrainToolComponent.generated.h"

class ANexusSandboxZone;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class USceneComponent;
class UStaticMesh;
class UStaticMeshComponent;

/** What the terrain tool is pointing at. */
UENUM(BlueprintType)
enum class ENexusTerrainTarget : uint8
{
    /** Nothing within reach. */
    None,
    /** Sandbox terrain where building is allowed. */
    Editable,
    /** Sandbox terrain outside a building zone (a zone volume forbids it). */
    Forbidden,
    /** Authored geometry: never editable (ADR-003). */
    NotSandbox,
};

/** Outcome of a dig or build. */
UENUM(BlueprintType)
enum class ENexusTerrainEditResult : uint8
{
    Applied,
    /** Nothing within reach. */
    NoTarget,
    /** Aimed at authored geometry, or at sandbox terrain outside a building zone. */
    NotAllowed,
    /** The edit changed no voxels (e.g. building into open air above the zone). */
    NoChange,
    /** The tool is holstered: equip it first. */
    NotEquipped,
    /**
     * Sent to the realm server, which owns this zone's terrain: the edit
     * shows when the server sends it back (or OnEditRefused says why not).
     */
    Sent,
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FNexusTerrainEditRefused, ENexusTerrainTarget, Target, const FText&,
                                             Reason);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FNexusTerrainToolEquipped, bool, bEquipped);

/**
 * UNexusTerrainToolComponent
 *
 * The player's dig and build tool for sandbox zones, an item the player
 * equips and holsters. Add it to the player's pawn. While it is equipped it
 * sits in the avatar's right hand, and every frame, for the locally
 * controlled pawn, it traces from the player's view and shows a sphere
 * preview of the brush where it lands:
 * the editable colour on sandbox terrain where building is allowed, the
 * forbidden colour anywhere else within reach. Dig() and Build() edit
 * there, through ANexusSandboxZone::ApplySphereEdit, so zone rules and
 * saving apply as usual.
 *
 * Holstered, it is hidden, points at nothing and ignores Dig, Build and
 * AdjustBrush, so those keys are free for whatever else is in hand.
 *
 * The pawn binds its input to ToggleEquipped, Dig, Build and AdjustBrush.
 */
UCLASS(ClassGroup = (Nexus), meta = (BlueprintSpawnableComponent, DisplayName = "Nexus Terrain Tool"))
class NEXUSCORE_API UNexusTerrainToolComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    UNexusTerrainToolComponent();

    /** Brush radius in cm. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Nexus|Terrain Tool", meta = (Units = "cm"))
    float BrushRadius = 150.f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Nexus|Terrain Tool", meta = (Units = "cm"))
    float MinBrushRadius = 50.f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Nexus|Terrain Tool", meta = (Units = "cm"))
    float MaxBrushRadius = 600.f;

    /** How much one AdjustBrush step grows or shrinks the brush, in cm. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Nexus|Terrain Tool", meta = (Units = "cm"))
    float BrushStep = 50.f;

    /** How far from the view point the tool reaches, in cm. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Nexus|Terrain Tool", meta = (Units = "cm"))
    float Reach = 2500.f;

    /** Shape of the brush preview (a 1 m sphere, scaled to the brush). */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Nexus|Terrain Tool|Preview")
    TObjectPtr<UStaticMesh> PreviewMesh;

    /**
     * Material of the brush preview. A "Color" vector parameter, if it has
     * one, is set to EditableColor or ForbiddenColor.
     */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Nexus|Terrain Tool|Preview")
    TObjectPtr<UMaterialInterface> PreviewMaterial;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Nexus|Terrain Tool|Preview")
    FLinearColor EditableColor = FLinearColor(0.13f, 0.83f, 0.93f);

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Nexus|Terrain Tool|Preview")
    FLinearColor ForbiddenColor = FLinearColor(1.f, 0.12f, 0.08f);

    /** Takes the tool out: it appears in the hand and starts aiming. */
    UFUNCTION(BlueprintCallable, Category = "Nexus|Terrain Tool")
    void Equip();

    /** Puts the tool away. */
    UFUNCTION(BlueprintCallable, Category = "Nexus|Terrain Tool")
    void Holster();

    UFUNCTION(BlueprintCallable, Category = "Nexus|Terrain Tool")
    void ToggleEquipped();

    UFUNCTION(BlueprintPure, Category = "Nexus|Terrain Tool")
    bool IsEquipped() const { return bEquipped; }

    /** Raised when the tool is equipped or holstered. */
    UPROPERTY(BlueprintAssignable, Category = "Nexus|Terrain Tool")
    FNexusTerrainToolEquipped OnEquippedChanged;

    /** The player-facing name of the tool, e.g. on the HUD's hotbar. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Nexus|Terrain Tool")
    FText DisplayName;

    /** Bone or socket of the owner's body the held tool attaches to. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Nexus|Terrain Tool|Held Model")
    FName HandBone = TEXT("hand_r");

    /** Where the held tool sits relative to HandBone. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Nexus|Terrain Tool|Held Model")
    FTransform HeldOffset;

    /** Removes a sphere of material where the tool points. */
    UFUNCTION(BlueprintCallable, Category = "Nexus|Terrain Tool")
    ENexusTerrainEditResult Dig();

    /** Adds a sphere of material where the tool points. */
    UFUNCTION(BlueprintCallable, Category = "Nexus|Terrain Tool")
    ENexusTerrainEditResult Build();

    /** Grows (Steps > 0) or shrinks the brush by Steps * BrushStep, within the limits. */
    UFUNCTION(BlueprintCallable, Category = "Nexus|Terrain Tool")
    void AdjustBrush(float Steps);

    /** What the tool pointed at on its last update. */
    UFUNCTION(BlueprintPure, Category = "Nexus|Terrain Tool")
    ENexusTerrainTarget GetTarget() const { return Target; }

    /** Where the tool pointed on its last update (valid unless the target is None). */
    UFUNCTION(BlueprintPure, Category = "Nexus|Terrain Tool")
    FVector GetTargetLocation() const { return TargetLocation; }

    /** Re-traces from the player's view now (also runs every tick). */
    UFUNCTION(BlueprintCallable, Category = "Nexus|Terrain Tool")
    void UpdateTarget();

    /**
     * Raised when a dig or build is refused. The tool also shows Reason as a
     * notice on the owner's UNexusZoneBannerComponent, if it has one.
     */
    UPROPERTY(BlueprintAssignable, Category = "Nexus|Terrain Tool")
    FNexusTerrainEditRefused OnEditRefused;

    /** Why editing is refused at the given target (empty if it is allowed). */
    static FText RefusalReason(ENexusTerrainTarget InTarget);

protected:
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
    virtual void TickComponent(float DeltaTime, ELevelTick TickType,
                               FActorComponentTickFunction* ThisTickFunction) override;

private:
    ENexusTerrainEditResult Edit(bool bAdd);
    /** Raises OnEditRefused and shows Reason to the player. */
    void ShowRefusal(ENexusTerrainTarget InTarget, const FText& Reason);
    /** The server refused an edit (ours, if we sent RequestId). */
    UFUNCTION()
    void HandleServerRefusal(int32 RequestId, const FString& Reason);
    bool IsLocallyControlled() const;
    void UpdatePreview();
    void SetEquipped(bool bNew);
    /** Builds the held tool in each of the owner's hands that lack one, and matches its visibility to the hand. */
    void UpdateHeldModel();

    UPROPERTY(Transient)
    bool bEquipped = false;

    /** One held tool per body mesh (third-person body, first-person arms): the root of its parts. */
    UPROPERTY(Transient)
    TArray<TObjectPtr<USceneComponent>> HeldModels;

    UPROPERTY(Transient)
    TArray<TObjectPtr<UStaticMeshComponent>> HeldParts;

    /** The emitter's glow, coloured like the brush preview. */
    UPROPERTY(Transient)
    TArray<TObjectPtr<UMaterialInstanceDynamic>> EmitterMIDs;

    UPROPERTY(Transient)
    TObjectPtr<UStaticMeshComponent> Preview;

    UPROPERTY(Transient)
    TObjectPtr<UMaterialInstanceDynamic> PreviewMID;

    UPROPERTY(Transient)
    TWeakObjectPtr<ANexusSandboxZone> TargetZone;

    /** Edits sent to the realm server and not yet answered. */
    TSet<int32> PendingServerEdits;

    ENexusTerrainTarget Target = ENexusTerrainTarget::None;
    FVector TargetLocation = FVector::ZeroVector;
};
