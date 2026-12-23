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
 * is regenerated from Seed on every rebuild. With a PersistenceId, edits
 * made during play are saved to disk (as the Rust edit log) and replayed on
 * top of the regenerated terrain the next time play starts; without one
 * they are lost when play ends. The editor viewport never loads or saves
 * edits.
 *
 * Online (connected to a realm server that knows the zone), the server
 * owns the edits (ADR-012): the zone is regenerated and the server's edit
 * log replayed onto it, edits are sent to the server rather than applied,
 * and arrive back with everyone else's in the server's order. Nothing is
 * saved locally then; leaving the server goes back to the local save.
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
     * Saves this zone's edits under this id (e.g. "Regolith.DigSite"), so
     * they survive leaving the level. The edits are replayed on top of the
     * seeded terrain when play starts. Leave empty for a zone whose edits
     * should be thrown away when play ends. Each id must be unique.
     */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Nexus|Sandbox Zone|Saving")
    FString PersistenceId;

    /** Seconds between saves while edits are pending (0 = only when play ends). */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Nexus|Sandbox Zone|Saving",
              meta = (ClampMin = "0.0", Units = "s"))
    float AutosaveInterval = 10.f;

    /**
     * Writes the edits to this zone's save file now. Returns false if the
     * zone has no PersistenceId or the write failed.
     */
    UFUNCTION(BlueprintCallable, Category = "Nexus|Sandbox Zone|Saving")
    bool SaveEdits();

    /** Deletes this zone's save file and regenerates the untouched terrain. */
    UFUNCTION(BlueprintCallable, Category = "Nexus|Sandbox Zone|Saving")
    void ClearSavedEdits();

    /** Edits made (or loaded) since the terrain was generated. */
    UFUNCTION(BlueprintPure, Category = "Nexus|Sandbox Zone|Saving")
    int32 GetEditCount() const { return Zone.GetEditCount(); }

    /** True if edits were made since the last save. */
    UFUNCTION(BlueprintPure, Category = "Nexus|Sandbox Zone|Saving")
    bool HasUnsavedEdits() const { return bEditsDirty; }

    /** Where this zone's edits are saved, or empty without a PersistenceId. */
    FString GetSaveFilePath() const;

    /** Folder holding every zone's save file: <Project>/Saved/SandboxZones. */
    static FString GetSaveDirectory();

    /**
     * Adds (bAdd = true) or removes a sphere of material at a world-space
     * location and re-meshes only the affected chunks. Radius is in world
     * units (non-uniform actor scale uses its largest axis).
     * During play the edit is ignored unless UNexusZoneRegistry allows
     * building at WorldLocation (a Sandbox zone volume, or a level with none).
     * Returns true if any voxel changed. Players edit through
     * UNexusTerrainToolComponent, which calls this.
     */
    UFUNCTION(BlueprintCallable, Category = "Nexus|Sandbox Zone")
    bool ApplySphereEdit(FVector WorldLocation, float Radius, bool bAdd);

    /** True while a realm server owns this zone's edits. */
    UFUNCTION(BlueprintPure, Category = "Nexus|Sandbox Zone")
    bool IsServerOwned() const { return bServerOwned; }

    /**
     * Hands the zone's edits to a realm server: stops saving locally (and
     * saves what was pending first). The server's log arrives next.
     */
    void BeginServerSync();

    /** The server's log follows from the start: regenerate from the seed. */
    void ResetForServer();

    /**
     * Applies an edit the server sent (centre in cm from the zone's minimum
     * corner, the server's frame), noting the chunks to re-mesh on the next
     * FlushServerEdits. Index is its place in the server's log: edits
     * already applied are skipped. Returns true if it was applied.
     */
    bool ApplyServerEdit(int32 Index, FVector ZoneLocalCenter, float Radius, bool bAdd);

    /** Re-meshes the chunks server edits changed since the last flush. */
    void FlushServerEdits();

    /** Back to playing alone: regenerate and load the local save. */
    void EndServerSync();

    /** A world location in the server's frame for this zone: cm from its minimum corner. */
    FVector ToZoneLocal(FVector WorldLocation) const;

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
    void LoadSavedEdits();
    void Autosave();

    /** Edits made since the last save. */
    bool bEditsDirty = false;
    bool bServerOwned = false;
    /** Chunks server edits changed, not yet re-meshed (Min.X > Max.X: none). */
    FIntVector PendingMin = FIntVector(INT32_MAX);
    FIntVector PendingMax = FIntVector(INT32_MIN);
    FTimerHandle AutosaveTimer;

    /** Rust zone; not a UPROPERTY (rebuilt from properties on load/play). */
    FNexusVoxelZone Zone;

    /** Parameters the current Zone was built with (skip redundant rebuilds). */
    FIntVector BuiltChunks = FIntVector::ZeroValue;
    float BuiltVoxelSize = 0.f;
    int32 BuiltSeed = 0;
};
