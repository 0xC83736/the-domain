#include "NexusZoneFFI.h"

FNexusVoxelZone::~FNexusVoxelZone()
{
    Reset();
}

FNexusVoxelZone::FNexusVoxelZone(FNexusVoxelZone&& Other) noexcept
    : Handle(Other.Handle)
{
    Other.Handle = nullptr;
}

FNexusVoxelZone& FNexusVoxelZone::operator=(FNexusVoxelZone&& Other) noexcept
{
    if (this != &Other)
    {
        Reset();
        Handle = Other.Handle;
        Other.Handle = nullptr;
    }
    return *this;
}

bool FNexusVoxelZone::Create(const FIntVector& ChunkCounts, float VoxelSize, uint64 Seed)
{
    Reset();
    if (ChunkCounts.X <= 0 || ChunkCounts.Y <= 0 || ChunkCounts.Z <= 0)
    {
        return false;
    }
    NexusZoneDesc Desc;
    Desc.chunks_x = static_cast<uint32_t>(ChunkCounts.X);
    Desc.chunks_y = static_cast<uint32_t>(ChunkCounts.Y);
    Desc.chunks_z = static_cast<uint32_t>(ChunkCounts.Z);
    Desc.voxel_size = VoxelSize;
    Desc.seed = Seed;
    Handle = nexus_zone_create(&Desc);
    return Handle != nullptr;
}

void FNexusVoxelZone::Reset()
{
    if (Handle)
    {
        nexus_zone_destroy(Handle);
        Handle = nullptr;
    }
}

FIntVector FNexusVoxelZone::GetChunkCounts() const
{
    uint32_t X = 0, Y = 0, Z = 0;
    if (!nexus_zone_chunk_counts(Handle, &X, &Y, &Z))
    {
        return FIntVector::ZeroValue;
    }
    return FIntVector(static_cast<int32>(X), static_cast<int32>(Y), static_cast<int32>(Z));
}

bool FNexusVoxelZone::ApplySphere(const FVector& LocalCenter, float Radius, bool bAdd, FIntVector& OutMin,
                                  FIntVector& OutMax)
{
    NexusChunkRange Range{};
    if (!nexus_zone_apply_sphere(Handle, static_cast<float>(LocalCenter.X), static_cast<float>(LocalCenter.Y),
                                 static_cast<float>(LocalCenter.Z), Radius, bAdd, &Range))
    {
        return false;
    }
    OutMin = FIntVector(Range.min_x, Range.min_y, Range.min_z);
    OutMax = FIntVector(Range.max_x, Range.max_y, Range.max_z);
    return true;
}

bool FNexusVoxelZone::MeshChunk(const FIntVector& Chunk, FNexusChunkMeshData& Out) const
{
    Out.Positions.Reset();
    Out.Normals.Reset();
    Out.Triangles.Reset();

    NexusChunkMesh* Mesh = nexus_zone_mesh_chunk(Handle, Chunk.X, Chunk.Y, Chunk.Z);
    if (!Mesh)
    {
        return false;
    }

    NexusMeshView View{};
    if (nexus_zone_mesh_view(Mesh, &View))
    {
        const int32 NumVerts = static_cast<int32>(View.vertex_count);
        Out.Positions.SetNumUninitialized(NumVerts);
        Out.Normals.SetNumUninitialized(NumVerts);
        for (int32 i = 0; i < NumVerts; ++i)
        {
            const float* P = View.positions + 3 * i;
            const float* N = View.normals + 3 * i;
            Out.Positions[i] = FVector(P[0], P[1], P[2]);
            Out.Normals[i] = FVector(N[0], N[1], N[2]);
        }

        // Rust emits cross(b - a, c - a) pointing out of the solid; Unreal
        // front faces use the opposite order, so swap the last two indices.
        const int32 NumIndices = static_cast<int32>(View.index_count);
        Out.Triangles.SetNumUninitialized(NumIndices);
        for (int32 i = 0; i + 2 < NumIndices; i += 3)
        {
            Out.Triangles[i] = static_cast<int32>(View.indices[i]);
            Out.Triangles[i + 1] = static_cast<int32>(View.indices[i + 2]);
            Out.Triangles[i + 2] = static_cast<int32>(View.indices[i + 1]);
        }
    }

    nexus_zone_mesh_destroy(Mesh);
    return true;
}

int32 FNexusVoxelZone::GetEditCount() const
{
    return static_cast<int32>(nexus_zone_edit_count(Handle));
}

bool FNexusVoxelZone::SaveEdits(TArray<uint8>& OutBytes) const
{
    OutBytes.Reset();
    const size_t Size = nexus_zone_save_edits(Handle, nullptr, 0);
    if (Size == 0 || Size > static_cast<size_t>(MAX_int32))
    {
        return false;
    }
    OutBytes.SetNumUninitialized(static_cast<int32>(Size));
    return nexus_zone_save_edits(Handle, OutBytes.GetData(), Size) == Size;
}

FNexusVoxelZone::ELoadResult FNexusVoxelZone::LoadEdits(const TArray<uint8>& Bytes, int32& OutEditCount)
{
    OutEditCount = 0;
    const int64_t Result = nexus_zone_load_edits(Handle, Bytes.GetData(), static_cast<size_t>(Bytes.Num()));
    if (Result >= 0)
    {
        OutEditCount = static_cast<int32>(Result);
        return ELoadResult::Loaded;
    }
    return Result == NEXUS_ZONE_LOAD_CONFIG_MISMATCH ? ELoadResult::ConfigMismatch : ELoadResult::Corrupt;
}
