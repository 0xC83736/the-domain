#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "NexusZoneFFI.h"
#include "NexusSandboxZone.generated.h"

class UProceduralMeshComponent;
class UMaterialInterface;

/**
 * ANexusSandboxZone
 *
 * Editable voxel terrain volume (ADR-003 "sandbox zone"). Density lives in
 * a Rust sparse voxel octree (nexus_world) and is meshed per chunk with
 * marching cubes; each chunk becomes one section of a
 * UProceduralMeshComponent (section index = X + Y*NX + Z*NX*NY), with
 * collision so characters can walk on it.
 *
 * The zone occupies [0, ZoneSizeInChunks * 32 * VoxelSize) in actor-local
 * space (the actor's location is the zone's minimum corner, Z up). Terrain
 * is regenerated from Seed on every rebuild; edits are runtime-only and are
 * not saved.
 *
 * Meshing runs in parallel across chunks (ParallelFor) and blocks the
 * calling thread until done; collision is cooked asynchronously.
 */
UCLASS(Blueprintable, ClassGroup = (Nexus), meta = (DisplayName = "Nexus Sandbox Zone"))
class NEXUSCORE_API ANexusSandboxZone : public AActor
{
    GENERATED_BODY()

public:
    ANexusSandboxZone();

    /** Rendered + collidable terrain; one section per chunk. */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Nexus|Sandbox Zone")
    TObjectPtr<UProceduralMeshComponent> Mesh;

    /** Zone size in chunks per axis (each chunk is 32 voxels per edge). */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Nexus|Sandbox Zone",
              meta = (ClampMin = "1", ClampMax = "32", UIMin = "1", UIMax = "8"))
    FIntVector ZoneSizeInChunks = FIntVector(4, 4, 2);

    /** Edge length of one voxel, in cm. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Nexus|Sandbox Zone",
              meta = (ClampMin = "1.0", UIMin = "10.0", UIMax = "200.0", Units = "cm"))
    float VoxelSize = 50.f;

    /** Seed for the procedural terrain. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Nexus|Sandbox Zone")
    int32 Seed = 1337;

    /** Material for all chunks (engine default material if unset). */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Nexus|Sandbox Zone")
    TObjectPtr<UMaterialInterface> Material;

    /** Build the terrain in the editor viewport too, not only at BeginPlay. */
    UPROPERTY(EditAnywhere, Category = "Nexus|Sandbox Zone")
    bool bGenerateInEditor = true;

    /**
     * During play, left mouse digs and right mouse builds where the player's
     * view ray hits this zone. Handy for trying edits without any Blueprint
     * wiring; turn off once real gameplay drives ApplySphereEdit.
     */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Nexus|Sandbox Zone|Debug")
    bool bEnableMouseEditing = true;

    /** Radius used by the mouse editing above, in cm. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Nexus|Sandbox Zone|Debug",
              meta = (ClampMin = "1.0", Units = "cm"))
    float MouseEditRadius = 150.f;

    /**
     * Adds (bAdd = true) or removes a sphere of material at a world-space
     * location and re-meshes only the affected chunks. Radius is in world
     * units (non-uniform actor scale uses its largest axis).
     * During play the edit is ignored unless UNexusZoneRegistry allows
     * building at WorldLocation (a Sandbox zone volume, or a level with none).
     */
    UFUNCTION(BlueprintCallable, Category = "Nexus|Sandbox Zone")
    void ApplySphereEdit(FVector WorldLocation, float Radius, bool bAdd);

    /** Regenerates the terrain from the current properties (drops edits). */
    UFUNCTION(BlueprintCallable, CallInEditor, Category = "Nexus|Sandbox Zone")
    void RebuildZone();

    /** Zone extent in actor-local cm. */
    UFUNCTION(BlueprintPure, Category = "Nexus|Sandbox Zone")
    FVector GetZoneExtent() const;

    virtual void OnConstruction(const FTransform& Transform) override;

protected:
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
    void RemeshChunks(const FIntVector& Min, const FIntVector& Max);
    int32 SectionIndex(const FIntVector& Chunk) const;
    FIntVector ClampedChunkCounts() const;
    void HandleMouseEdit(bool bAdd);
    void OnDigPressed() { HandleMouseEdit(false); }
    void OnBuildPressed() { HandleMouseEdit(true); }

    /** Rust zone; not a UPROPERTY (rebuilt from properties on load/play). */
    FNexusVoxelZone Zone;

    /** Parameters the current Zone was built with (skip redundant rebuilds). */
    FIntVector BuiltChunks = FIntVector::ZeroValue;
    float BuiltVoxelSize = 0.f;
    int32 BuiltSeed = 0;
};
