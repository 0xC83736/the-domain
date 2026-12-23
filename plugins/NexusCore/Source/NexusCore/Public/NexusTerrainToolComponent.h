#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "NexusTerrainToolComponent.generated.h"

class ANexusSandboxZone;
class UMaterialInstanceDynamic;
class UMaterialInterface;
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
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FNexusTerrainEditRefused, ENexusTerrainTarget, Target, const FText&,
                                             Reason);

/**
 * UNexusTerrainToolComponent
 *
 * The player's dig and build tool for sandbox zones. Add it to the player's
 * pawn. Every frame, for the locally controlled pawn, it traces from the
 * player's view and shows a sphere preview of the brush where it lands:
 * the editable colour on sandbox terrain where building is allowed, the
 * forbidden colour anywhere else within reach. Dig() and Build() edit
 * there, through ANexusSandboxZone::ApplySphereEdit, so zone rules and
 * saving apply as usual.
 *
 * The pawn binds its input to Dig, Build and AdjustBrush.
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
    bool IsLocallyControlled() const;
    void UpdatePreview();

    UPROPERTY(Transient)
    TObjectPtr<UStaticMeshComponent> Preview;

    UPROPERTY(Transient)
    TObjectPtr<UMaterialInstanceDynamic> PreviewMID;

    UPROPERTY(Transient)
    TWeakObjectPtr<ANexusSandboxZone> TargetZone;

    ENexusTerrainTarget Target = ENexusTerrainTarget::None;
    FVector TargetLocation = FVector::ZeroVector;
};
