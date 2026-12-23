#include "NexusSandboxZone.h"

#include "Async/ParallelFor.h"
#include "Engine/CollisionProfile.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "Materials/MaterialInterface.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "NexusZoneRegistry.h"
#include "ProceduralMeshComponent.h"
#include "TimerManager.h"

DEFINE_LOG_CATEGORY_STATIC(LogNexusSandboxZone, Log, All);

ANexusSandboxZone::ANexusSandboxZone()
{
    PrimaryActorTick.bCanEverTick = false;

    Mesh = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("Mesh"));
    Mesh->bUseAsyncCooking = true;
    Mesh->bUseComplexAsSimpleCollision = true;
    Mesh->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
    RootComponent = Mesh;
}

FIntVector ANexusSandboxZone::ClampedChunkCounts() const
{
    const int32 Max = FNexusVoxelZone::MaxChunksPerAxis;
    return FIntVector(FMath::Clamp(ZoneSizeInChunks.X, 1, Max), FMath::Clamp(ZoneSizeInChunks.Y, 1, Max),
                      FMath::Clamp(ZoneSizeInChunks.Z, 1, Max));
}

FVector ANexusSandboxZone::GetZoneExtent() const
{
    const FIntVector C = ClampedChunkCounts();
    const double Cell = static_cast<double>(FNexusVoxelZone::CellsPerChunk) * VoxelSize;
    return FVector(C.X * Cell, C.Y * Cell, C.Z * Cell);
}

int32 ANexusSandboxZone::SectionIndex(const FIntVector& Chunk) const
{
    return Chunk.X + BuiltChunks.X * (Chunk.Y + BuiltChunks.Y * Chunk.Z);
}

void ANexusSandboxZone::OnConstruction(const FTransform& Transform)
{
    Super::OnConstruction(Transform);

    // At runtime BeginPlay builds the zone (covers spawned actors and PIE
    // copies, whose Rust handle is never duplicated).
    const UWorld* World = GetWorld();
    if (!World || World->IsGameWorld())
    {
        return;
    }
    if (!bGenerateInEditor)
    {
        Zone.Reset();
        Mesh->ClearAllMeshSections();
        BuiltChunks = FIntVector::ZeroValue;
        return;
    }
    // Moving the actor re-runs construction; only rebuild on real changes.
    const bool bUpToDate = Zone.IsValid() && BuiltChunks == ClampedChunkCounts() && BuiltVoxelSize == VoxelSize &&
                           BuiltSeed == Seed && Mesh->GetNumSections() > 0;
    if (!bUpToDate)
    {
        RebuildZone();
    }
}

void ANexusSandboxZone::BeginPlay()
{
    Super::BeginPlay();
    RebuildZone();
    LoadSavedEdits();
    if (!PersistenceId.IsEmpty() && AutosaveInterval > 0.f)
    {
        GetWorldTimerManager().SetTimer(AutosaveTimer, this, &ANexusSandboxZone::Autosave, AutosaveInterval,
                                        /*bLoop=*/true);
    }

}

void ANexusSandboxZone::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
    // Leaving the level (travel, quit, end of PIE): keep what was dug.
    GetWorldTimerManager().ClearTimer(AutosaveTimer);
    if (bEditsDirty && !bServerOwned)
    {
        SaveEdits();
    }
    Zone.Reset();
    Super::EndPlay(EndPlayReason);
}

void ANexusSandboxZone::RebuildZone()
{
    Zone.Reset();
    Mesh->ClearAllMeshSections();
    BuiltChunks = FIntVector::ZeroValue;

    const FIntVector Chunks = ClampedChunkCounts();
    const uint64 RustSeed = static_cast<uint64>(static_cast<uint32>(Seed));
    if (!Zone.Create(Chunks, VoxelSize, RustSeed))
    {
        UE_LOG(LogNexusSandboxZone, Warning, TEXT("%s: failed to create zone (chunks %s, voxel size %f)"),
               *GetName(), *Chunks.ToString(), VoxelSize);
        return;
    }
    BuiltChunks = Chunks;
    BuiltVoxelSize = VoxelSize;
    BuiltSeed = Seed;

    const double StartTime = FPlatformTime::Seconds();
    RemeshChunks(FIntVector::ZeroValue, Chunks - FIntVector(1));
    UE_LOG(LogNexusSandboxZone, Log, TEXT("%s: built %d chunks in %.1f ms"), *GetName(),
           Chunks.X * Chunks.Y * Chunks.Z, (FPlatformTime::Seconds() - StartTime) * 1000.0);
}

void ANexusSandboxZone::RemeshChunks(const FIntVector& Min, const FIntVector& Max)
{
    if (!Zone.IsValid())
    {
        return;
    }

    TArray<FIntVector> Chunks;
    for (int32 Z = Min.Z; Z <= Max.Z; ++Z)
    {
        for (int32 Y = Min.Y; Y <= Max.Y; ++Y)
        {
            for (int32 X = Min.X; X <= Max.X; ++X)
            {
                Chunks.Emplace(X, Y, Z);
            }
        }
    }

    // Meshing only reads the zone, so chunks can be meshed concurrently.
    TArray<FNexusChunkMeshData> Results;
    Results.SetNum(Chunks.Num());
    TArray<TArray<FVector2D>> UVs;
    UVs.SetNum(Chunks.Num());
    ParallelFor(Chunks.Num(), [&](int32 i) {
        Zone.MeshChunk(Chunks[i], Results[i]);
        // Simple top-down planar UVs (1 tile per metre).
        UVs[i].SetNumUninitialized(Results[i].Positions.Num());
        for (int32 v = 0; v < Results[i].Positions.Num(); ++v)
        {
            const FVector& P = Results[i].Positions[v];
            UVs[i][v] = FVector2D(P.X / 100.0, P.Y / 100.0);
        }
    });

    const TArray<FColor> NoColors;
    const TArray<FProcMeshTangent> NoTangents;
    for (int32 i = 0; i < Chunks.Num(); ++i)
    {
        const int32 Section = SectionIndex(Chunks[i]);
        const FNexusChunkMeshData& Data = Results[i];
        if (Data.Triangles.Num() == 0)
        {
            Mesh->ClearMeshSection(Section);
            continue;
        }
        Mesh->CreateMeshSection(Section, Data.Positions, Data.Triangles, Data.Normals, UVs[i], NoColors, NoTangents,
                                /*bCreateCollision=*/true);
        if (Material)
        {
            Mesh->SetMaterial(Section, Material);
        }
    }
}

FVector ANexusSandboxZone::ToZoneLocal(FVector WorldLocation) const
{
    return GetActorTransform().InverseTransformPosition(WorldLocation);
}

void ANexusSandboxZone::BeginServerSync()
{
    if (bServerOwned)
    {
        return;
    }
    if (bEditsDirty)
    {
        SaveEdits(); // what was dug alone stays in the local save
    }
    bServerOwned = true;
    UE_LOG(LogNexusSandboxZone, Log, TEXT("%s: the realm server owns %s's edits now"), *GetName(), *PersistenceId);
}

void ANexusSandboxZone::ResetForServer()
{
    RebuildZone();
    bEditsDirty = false;
    PendingMin = FIntVector(INT32_MAX);
    PendingMax = FIntVector(INT32_MIN);
}

bool ANexusSandboxZone::ApplyServerEdit(int32 Index, FVector ZoneLocalCenter, float Radius, bool bAdd)
{
    if (!bServerOwned || !Zone.IsValid())
    {
        return false;
    }
    const int32 Have = Zone.GetEditCount();
    if (Index < Have)
    {
        return false; // already applied
    }
    UE_CLOG(Index > Have, LogNexusSandboxZone, Warning, TEXT("%s: server edit %d arrived after %d: some are missing"),
            *GetName(), Index, Have);
    FIntVector Min, Max;
    if (!Zone.ApplySphere(ZoneLocalCenter, Radius, bAdd, Min, Max))
    {
        // The server applies only edits that change something, so this
        // shouldn't happen; keep the log aligned anyway.
        UE_LOG(LogNexusSandboxZone, Warning, TEXT("%s: server edit %d changed nothing here"), *GetName(), Index);
        return false;
    }
    PendingMin = PendingMin.ComponentMin(Min);
    PendingMax = PendingMax.ComponentMax(Max);
    return true;
}

void ANexusSandboxZone::FlushServerEdits()
{
    if (PendingMin.X <= PendingMax.X)
    {
        RemeshChunks(PendingMin, PendingMax);
    }
    PendingMin = FIntVector(INT32_MAX);
    PendingMax = FIntVector(INT32_MIN);
}

void ANexusSandboxZone::EndServerSync()
{
    if (!bServerOwned)
    {
        return;
    }
    bServerOwned = false;
    RebuildZone();
    bEditsDirty = false;
    LoadSavedEdits();
    UE_LOG(LogNexusSandboxZone, Log, TEXT("%s: back to the local save"), *GetName());
}

bool ANexusSandboxZone::ApplySphereEdit(FVector WorldLocation, float Radius, bool bAdd)
{
    if (bServerOwned)
    {
        return false; // edits go through the server (UNexusNetSubsystem::RequestTerrainEdit)
    }
    // ADR-003: voxel edits are only legal inside a sandbox zone volume.
    if (const UNexusZoneRegistry* Registry = UNexusZoneRegistry::Get(this))
    {
        if (!Registry->IsBuildingAllowedAt(WorldLocation))
        {
            return false;
        }
    }
    if (!Zone.IsValid())
    {
        RebuildZone();
        if (!Zone.IsValid())
        {
            return false;
        }
    }
    const FTransform& ActorXf = GetActorTransform();
    const FVector Local = ActorXf.InverseTransformPosition(WorldLocation);
    const double Scale = FMath::Max(ActorXf.GetScale3D().GetAbsMax(), UE_KINDA_SMALL_NUMBER);
    const float LocalRadius = static_cast<float>(Radius / Scale);

    FIntVector Min, Max;
    if (Zone.ApplySphere(Local, LocalRadius, bAdd, Min, Max))
    {
        bEditsDirty = true;
        RemeshChunks(Min, Max);
        return true;
    }
    return false;
}

FString ANexusSandboxZone::GetSaveDirectory()
{
    return FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("SandboxZones")));
}

FString ANexusSandboxZone::GetSaveFilePath() const
{
    if (PersistenceId.IsEmpty())
    {
        return FString();
    }
    return FPaths::Combine(GetSaveDirectory(), FPaths::MakeValidFileName(PersistenceId) + TEXT(".nxze"));
}

void ANexusSandboxZone::LoadSavedEdits()
{
    const FString Path = GetSaveFilePath();
    if (Path.IsEmpty() || !Zone.IsValid() || !IFileManager::Get().FileExists(*Path))
    {
        return;
    }
    TArray<uint8> Bytes;
    if (!FFileHelper::LoadFileToArray(Bytes, *Path))
    {
        UE_LOG(LogNexusSandboxZone, Warning, TEXT("%s: could not read %s"), *GetName(), *Path);
        return;
    }

    int32 Count = 0;
    switch (Zone.LoadEdits(Bytes, Count))
    {
    case FNexusVoxelZone::ELoadResult::Loaded:
    {
        const double StartTime = FPlatformTime::Seconds();
        RemeshChunks(FIntVector::ZeroValue, BuiltChunks - FIntVector(1));
        UE_LOG(LogNexusSandboxZone, Log, TEXT("%s: loaded %d edits from %s (%.1f ms to re-mesh)"), *GetName(), Count,
               *Path, (FPlatformTime::Seconds() - StartTime) * 1000.0);
        return;
    }
    case FNexusVoxelZone::ELoadResult::ConfigMismatch:
        // The zone's size, voxel size or seed changed since the save, so the
        // edits would carve the wrong shapes. Keep the old file aside rather
        // than overwrite it with the next save.
        UE_LOG(LogNexusSandboxZone, Warning,
               TEXT("%s: %s was saved for a different zone size, voxel size or seed; starting fresh and "
                    "keeping it as .stale"),
               *GetName(), *Path);
        break;
    default:
        UE_LOG(LogNexusSandboxZone, Warning, TEXT("%s: %s is not a valid zone save; starting fresh and keeping it "
                                                  "as .stale"),
               *GetName(), *Path);
        break;
    }
    IFileManager::Get().Move(*(Path + TEXT(".stale")), *Path, /*bReplace=*/true);
}

bool ANexusSandboxZone::SaveEdits()
{
    if (bServerOwned)
    {
        return false; // the server keeps these
    }
    const FString Path = GetSaveFilePath();
    TArray<uint8> Bytes;
    if (Path.IsEmpty() || !Zone.SaveEdits(Bytes))
    {
        return false;
    }
    // Write beside the old file, then swap, so a crash mid-write cannot
    // leave a half-written save.
    const FString Temp = Path + TEXT(".tmp");
    if (!FFileHelper::SaveArrayToFile(Bytes, *Temp) || !IFileManager::Get().Move(*Path, *Temp, /*bReplace=*/true))
    {
        UE_LOG(LogNexusSandboxZone, Warning, TEXT("%s: could not save edits to %s"), *GetName(), *Path);
        return false;
    }
    bEditsDirty = false;
    UE_LOG(LogNexusSandboxZone, Verbose, TEXT("%s: saved %d edits to %s"), *GetName(), Zone.GetEditCount(), *Path);
    return true;
}

void ANexusSandboxZone::Autosave()
{
    if (bEditsDirty && !bServerOwned)
    {
        SaveEdits();
    }
}

void ANexusSandboxZone::ClearSavedEdits()
{
    const FString Path = GetSaveFilePath();
    if (!Path.IsEmpty())
    {
        IFileManager::Get().Delete(*Path, /*bRequireExists=*/false, /*bEvenReadOnly=*/true, /*bQuiet=*/true);
    }
    bEditsDirty = false;
    if (!bServerOwned) // online, the terrain shown is the server's
    {
        RebuildZone();
    }
}
