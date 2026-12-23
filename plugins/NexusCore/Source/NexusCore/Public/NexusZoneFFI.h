#pragma once

#include "CoreMinimal.h"
#include <cstdint>

/**
 * C ABI of the Rust sandbox-zone library (core/nexus_world/src/ffi.rs),
 * plus FNexusVoxelZone, an RAII C++ wrapper over it.
 *
 * Ownership (mirrors the Rust docs):
 *  - nexus_zone_create      -> owned zone, release with nexus_zone_destroy.
 *  - nexus_zone_mesh_chunk  -> owned mesh, release with nexus_zone_mesh_destroy.
 *  - nexus_zone_mesh_view   -> pointers BORROW the mesh; copy before destroy.
 * Every function is null-safe. A zone has no internal locking: meshing may
 * run on several threads at once, but never concurrently with an edit or
 * destroy of the same zone.
 *
 * Prefer FNexusVoxelZone over calling these directly.
 */
extern "C"
{
    /** Opaque Rust nexus_world::Zone. */
    struct NexusZone;
    /** Opaque Rust nexus_world::ChunkMesh. */
    struct NexusChunkMesh;

    struct NexusZoneDesc
    {
        uint32_t chunks_x;
        uint32_t chunks_y;
        uint32_t chunks_z;
        /** Voxel edge length in world units (cm). */
        float voxel_size;
        uint64_t seed;
    };

    struct NexusChunkRange
    {
        int32_t min_x, min_y, min_z;
        int32_t max_x, max_y, max_z;
    };

    /**
     * Positions/normals: vertex_count * 3 floats each (xyz interleaved,
     * zone-local cm). Indices: index_count u32s; triangles are wound so
     * cross(b - a, c - a) points out of the solid (the opposite of what
     * Unreal treats as front-facing — FNexusVoxelZone swaps them).
     */
    struct NexusMeshView
    {
        const float* positions;
        const float* normals;
        uint32_t vertex_count;
        const uint32_t* indices;
        uint32_t index_count;
    };

    NexusZone* nexus_zone_create(const NexusZoneDesc* desc);
    void nexus_zone_destroy(NexusZone* zone);
    bool nexus_zone_chunk_counts(const NexusZone* zone, uint32_t* out_x, uint32_t* out_y, uint32_t* out_z);
    bool nexus_zone_apply_sphere(NexusZone* zone, float x, float y, float z, float radius, bool add,
                                 NexusChunkRange* out_range);
    NexusChunkMesh* nexus_zone_mesh_chunk(const NexusZone* zone, int32_t cx, int32_t cy, int32_t cz);
    bool nexus_zone_mesh_view(const NexusChunkMesh* mesh, NexusMeshView* out_view);
    void nexus_zone_mesh_destroy(NexusChunkMesh* mesh);

    /** Edits in the zone's log (core/nexus_world/src/persist.rs). */
    uint32_t nexus_zone_edit_count(const NexusZone* zone);
    /** Writes the edit save if capacity is enough; always returns its size (0 = null zone). */
    size_t nexus_zone_save_edits(const NexusZone* zone, uint8_t* out, size_t capacity);
    /** Replays a save; returns the edit count, or a NEXUS_ZONE_LOAD_* code (zone unchanged). */
    int64_t nexus_zone_load_edits(NexusZone* zone, const uint8_t* data, size_t len);
}

/** nexus_zone_load_edits results (mirror the Rust constants). */
constexpr int64_t NEXUS_ZONE_LOAD_BAD_ARGS = -1;
constexpr int64_t NEXUS_ZONE_LOAD_CORRUPT = -2;
constexpr int64_t NEXUS_ZONE_LOAD_CONFIG_MISMATCH = -3;

static_assert(sizeof(NexusZoneDesc) == 24, "NexusZoneDesc must match the Rust #[repr(C)] layout");
static_assert(sizeof(NexusChunkRange) == 24, "NexusChunkRange must match the Rust #[repr(C)] layout");
static_assert(sizeof(void*) != 8 || sizeof(NexusMeshView) == 40, "NexusMeshView must match the Rust #[repr(C)] layout");

/** One chunk's mesh, copied into UE containers and wound for Unreal. */
struct NEXUSCORE_API FNexusChunkMeshData
{
    TArray<FVector> Positions;
    TArray<FVector> Normals;
    TArray<int32> Triangles;
};

/**
 * Move-only RAII owner of a Rust sandbox zone.
 *
 * Coordinates are zone-local world units (cm): the zone spans
 * [0, ChunkCounts * CellsPerChunk * VoxelSize) on each axis, Z up.
 */
class NEXUSCORE_API FNexusVoxelZone
{
public:
    /** Cells per chunk edge; mirrors nexus_world::CHUNK_SIZE. */
    static constexpr int32 CellsPerChunk = 32;
    /** Max chunks per axis accepted by Rust (MAX_CHUNKS_PER_AXIS). */
    static constexpr int32 MaxChunksPerAxis = 32;

    FNexusVoxelZone() = default;
    ~FNexusVoxelZone();
    FNexusVoxelZone(const FNexusVoxelZone&) = delete;
    FNexusVoxelZone& operator=(const FNexusVoxelZone&) = delete;
    FNexusVoxelZone(FNexusVoxelZone&& Other) noexcept;
    FNexusVoxelZone& operator=(FNexusVoxelZone&& Other) noexcept;

    /** (Re)creates the zone with procedural terrain. Returns false on invalid parameters. */
    bool Create(const FIntVector& ChunkCounts, float VoxelSize, uint64 Seed);
    /** Destroys the zone (if any). */
    void Reset();
    bool IsValid() const { return Handle != nullptr; }
    /** Chunk counts per axis, or zero if invalid. */
    FIntVector GetChunkCounts() const;

    /**
     * Adds or removes a sphere of material (zone-local cm). Returns true if
     * any voxel changed; OutMin/OutMax then hold the inclusive chunk range
     * that must be re-meshed.
     */
    bool ApplySphere(const FVector& LocalCenter, float Radius, bool bAdd, FIntVector& OutMin, FIntVector& OutMax);

    /**
     * Meshes one chunk into Out (cleared first), with Unreal winding.
     * Const and thread-safe w.r.t. other MeshChunk calls on this zone.
     */
    bool MeshChunk(const FIntVector& Chunk, FNexusChunkMeshData& Out) const;

    /** Edits that changed the zone since it was created (each one is saved). */
    int32 GetEditCount() const;

    /** The zone's config and edit log in the nexus_world save format. False if invalid. */
    bool SaveEdits(TArray<uint8>& OutBytes) const;

    enum class ELoadResult : uint8
    {
        Loaded,
        /** Not a valid save (or no zone). */
        Corrupt,
        /** Saved for a zone with another size, voxel size or seed. */
        ConfigMismatch,
    };

    /**
     * Replays a save onto the zone (meant for a freshly created one). On
     * anything but Loaded the zone is unchanged. Re-mesh every chunk after.
     */
    ELoadResult LoadEdits(const TArray<uint8>& Bytes, int32& OutEditCount);

private:
    NexusZone* Handle = nullptr;
};
