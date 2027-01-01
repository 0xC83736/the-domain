#include "NexusCinderRealm.h"

#include "Components/BoxComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/CollisionProfile.h"
#include "Engine/DirectionalLight.h"
#include "Engine/ExponentialHeightFog.h"
#include "Engine/GameInstance.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInterface.h"
#include "GameFramework/Character.h"
#include "GameFramework/PlayerController.h"
#include "Math/RandomStream.h"
#include "Misc/CommandLine.h"
#include "Misc/CoreMisc.h"
#include "NexusHealthComponent.h"
#include "NexusItemDefinition.h"
#include "NexusNetSubsystem.h"
#include "NexusWorldItem.h"
#include "ProceduralMeshComponent.h"
#include "TimerManager.h"
#include "UObject/ConstructorHelpers.h"

DEFINE_LOG_CATEGORY_STATIC(LogNexusCinder, Log, All);

const FName ANexusCinderRealm::CampTag(TEXT("CinderCamp"));

namespace
{
TAutoConsoleVariable<int32> CVarSeed(TEXT("nexus.CinderSeed"), 0,
                                     TEXT("Cinderreach's seed the next time it is entered (0: a new one, as the level says)."));

constexpr float CraterCandelas = 5000.f;
constexpr float RiverCandelas = 700.f;
constexpr float CavernCandelas = 60.f;
constexpr float RavineCandelas = 35.f;
constexpr float CoolTime = 6.f;
constexpr float FlareTime = 5.f;

/** Triangles for one mesh section. */
struct FMeshBuild
{
    TArray<FVector> Points;
    TArray<int32> Triangles;
    TArray<FVector> Normals;
    TArray<FVector2D> UVs;
    TArray<FColor> Colors;

    int32 Add(const FVector& P, const FVector& Normal, const FVector2D& UV, const FColor& Color = FColor(0, 128, 0))
    {
        Normals.Add(Normal);
        UVs.Add(UV);
        Colors.Add(Color);
        return Points.Add(P);
    }

    /** Winds the triangle to be seen from the side Facing points to. */
    void Tri(int32 A, int32 B, int32 C, const FVector& Facing)
    {
        const bool bFlip = FVector::DotProduct(FVector::CrossProduct(Points[B] - Points[A], Points[C] - Points[A]), Facing) > 0.0;
        Triangles.Append({A, bFlip ? C : B, bFlip ? B : C});
    }

    /** A flat-shaded triangle facing away from Inside. */
    void Facet(const FVector& A, const FVector& B, const FVector& C, const FVector& Inside, const FColor& Color)
    {
        FVector Normal = FVector::CrossProduct(B - A, C - A).GetSafeNormal();
        if (FVector::DotProduct(Normal, (A + B + C) / 3.0 - Inside) < 0.0)
        {
            Normal = -Normal;
        }
        const int32 First = Add(A, Normal, FVector2D(A.X, A.Y) / 100.0, Color);
        Add(B, Normal, FVector2D(B.X, B.Y) / 100.0, Color);
        Add(C, Normal, FVector2D(C.X, C.Y) / 100.0, Color);
        Tri(First, First + 1, First + 2, Normal);
    }

    void Into(UProceduralMeshComponent* Mesh, bool bCollision) const
    {
        if (Mesh && !Triangles.IsEmpty())
        {
            Mesh->CreateMeshSection(0, Points, Triangles, Normals, UVs, Colors, TArray<FProcMeshTangent>(), bCollision);
        }
    }
};

/** A leaning prism or, with Taper, a spike: Sides corners round Foot, its top at Foot + Axis. */
void AddPrism(FMeshBuild& Out, const FVector& Foot, const FVector& Axis, double Radius, double Taper, int32 Sides, double Yaw,
              const FVector& TopNormal, const FColor& Color)
{
    const FVector Top = Foot + Axis, Middle = Foot + Axis * 0.5;
    TArray<FVector, TInlineAllocator<8>> Low, High;
    for (int32 Side = 0; Side < Sides; ++Side)
    {
        const double Angle = FMath::DegreesToRadians(Yaw) + 2.0 * PI * Side / Sides;
        const FVector Out2D(FMath::Cos(Angle) * Radius, FMath::Sin(Angle) * Radius, 0.0);
        Low.Add(Foot + Out2D);
        const FVector Corner = Out2D * Taper;
        High.Add(Top + Corner - FVector(0.0, 0.0, (Corner.X * TopNormal.X + Corner.Y * TopNormal.Y) / TopNormal.Z));
    }
    for (int32 Side = 0; Side < Sides; ++Side)
    {
        const int32 Next = (Side + 1) % Sides;
        Out.Facet(Low[Side], Low[Next], High[Side], Middle, Color);
        Out.Facet(Low[Next], High[Next], High[Side], Middle, Color);
        Out.Facet(High[Side], High[Next], Top, Middle, Color);
    }
}

/** A lumpy, flat-sided rock. */
void AddBoulder(FMeshBuild& Out, const FVector& Centre, const FVector& Radii, double Yaw, double Lump, const FColor& Color)
{
    // An octahedron, each face cut into 9.
    static const FVector Corners[] = {{1, 0, 0}, {0, 1, 0}, {-1, 0, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    const FQuat Turn(FVector::UpVector, FMath::DegreesToRadians(Yaw));
    auto Shape = [&](const FVector& Direction) {
        const FVector D = Direction.GetSafeNormal();
        const double Bulge = 1.0 + 0.38 * FMath::PerlinNoise3D(D * 1.7 + FVector(Lump, -Lump, Lump * 0.7));
        return Centre + Turn.RotateVector(D * Radii * Bulge);
    };
    constexpr int32 Cuts = 3;
    for (int32 Face = 0; Face < 8; ++Face)
    {
        const FVector A = Corners[Face % 4], B = Corners[(Face + 1) % 4], C = Corners[Face < 4 ? 4 : 5];
        auto At = [&](int32 I, int32 J) { return Shape(A + (B - A) * (double(I) / Cuts) + (C - A) * (double(J) / Cuts)); };
        for (int32 J = 0; J < Cuts; ++J)
        {
            for (int32 I = 0; I + J < Cuts; ++I)
            {
                Out.Facet(At(I, J), At(I + 1, J), At(I, J + 1), Centre, Color);
                if (I + J + 1 < Cuts)
                {
                    Out.Facet(At(I + 1, J), At(I + 1, J + 1), At(I, J + 1), Centre, Color);
                }
            }
        }
    }
}
} // namespace

ANexusCinderRealm::ANexusCinderRealm()
{
    PrimaryActorTick.bCanEverTick = true;
    RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));

    static ConstructorHelpers::FObjectFinder<UStaticMesh> Sphere(TEXT("/Engine/BasicShapes/Sphere.Sphere"));
    BombMesh = Sphere.Object;
#if WITH_EDITORONLY_DATA
    bIsSpatiallyLoaded = false; // the ground must be there wherever the player is
#endif
}

void ANexusCinderRealm::OnConstruction(const FTransform& Transform)
{
    Super::OnConstruction(Transform);
    const UWorld* World = GetWorld();
    if (World && !World->IsGameWorld() && !IsRunningCommandlet())
    {
        Build(Seed); // what the editor shows
    }
}

void ANexusCinderRealm::BeginPlay()
{
    Super::BeginPlay();
    Build(ChooseSeed());
    MoveCamp();
    PlaceLoot();
    SetMood();
    UnburyPickups();
    // What was dropped here before is put back about now.
    GetWorldTimerManager().SetTimerForNextTick(this, &ANexusCinderRealm::UnburyPickups);
    GetWorldTimerManager().SetTimer(EruptTimer, this, &ANexusCinderRealm::Erupt, FMath::FRandRange(12.f, 25.f));

    // Playing in the editor, offline: bring Cinderreach's server up locally (ADR-040).
    UGameInstance* Game = GetGameInstance();
    UNexusNetSubsystem* Net = Game ? Game->GetSubsystem<UNexusNetSubsystem>() : nullptr;
    FString Address;
    int64 Unused = 0;
    // Editor builds only (PIE, or -game from the editor binary); never in a packaged game.
    if (WITH_EDITOR && bLocalServerInEditor && Net &&
        (GetWorld()->WorldType == EWorldType::PIE || GetWorld()->WorldType == EWorldType::Game) && !GIsAutomationTesting &&
        Net->GetState() == ENexusNetState::Offline &&
        !UNexusNetSubsystem::ParseCommandLine(FCommandLine::Get(), Address, Unused) &&
        Net->StartLocalServer(TEXT("Cinderreach"), LocalServerPort))
    {
        bOwnsLocalServer = true;
        LocalPlayerId = FMath::RandRange(1000, 1000000);
        JoinLocalAt = GetWorld()->GetTimeSeconds() + 0.5f; // let it bind its port
        JoinTries = 0;
    }
}

void ANexusCinderRealm::EndPlay(const EEndPlayReason::Type Reason)
{
    if (bOwnsLocalServer)
    {
        UGameInstance* Game = GetGameInstance();
        if (UNexusNetSubsystem* Net = Game ? Game->GetSubsystem<UNexusNetSubsystem>() : nullptr)
        {
            // Its enemies belong here, not in the next level.
            Net->Disconnect();
            Net->StopLocalServer();
        }
        bOwnsLocalServer = false;
    }
    Super::EndPlay(Reason);
}

void ANexusCinderRealm::JoinLocalServer()
{
    UGameInstance* Game = GetGameInstance();
    UNexusNetSubsystem* Net = Game ? Game->GetSubsystem<UNexusNetSubsystem>() : nullptr;
    const float Now = GetWorld()->GetTimeSeconds();
    if (!Net || Net->GetState() != ENexusNetState::Offline || Now < JoinLocalAt)
    {
        return;
    }
    if (!Net->IsLocalServerRunning() || JoinTries >= 10)
    {
        UE_LOG(LogNexusCinder, Warning, TEXT("Cinderreach: could not join the local server (%s); playing offline"),
               *Net->GetDisconnectReason());
        Net->StopLocalServer();
        bOwnsLocalServer = false;
        return;
    }
    ++JoinTries;
    JoinLocalAt = Now + 2.f;
    Net->ConnectDev(FString::Printf(TEXT("127.0.0.1:%d"), LocalServerPort), LocalPlayerId);
}

FVector ANexusCinderRealm::CampSiteFor(int32 InSeed)
{
    FNexusCinderLayout Layout;
    Layout.Generate(InSeed);
    return Layout.Camp;
}

int32 ANexusCinderRealm::ServerSeed() const
{
    const UGameInstance* Game = GetGameInstance();
    const UNexusNetSubsystem* Net = Game ? Game->GetSubsystem<UNexusNetSubsystem>() : nullptr;
    return Net ? Net->GetLayoutSeed() : 0;
}

int32 ANexusCinderRealm::ChooseSeed() const
{
    // The server walks its enemies over its own copy of the land (ADR-039).
    if (const int32 Served = ServerSeed(); Served != 0)
    {
        return Served;
    }
    if (const int32 Asked = CVarSeed.GetValueOnGameThread(); Asked != 0)
    {
        return FMath::Abs(Asked);
    }
    if (SeedMode == ENexusCinderSeed::Fixed)
    {
        return Seed;
    }
    const UGameInstance* Game = GetGameInstance();
    const UNexusNetSubsystem* Net = Game ? Game->GetSubsystem<UNexusNetSubsystem>() : nullptr;
    if (SeedMode == ENexusCinderSeed::Clock || (Net && Net->GetState() != ENexusNetState::Offline))
    {
        const int64 Period = FDateTime::UtcNow().ToUnixTimestamp() / (FMath::Max(ReshapeHours, 1) * 3600ll);
        return static_cast<int32>(HashCombineFast(GetTypeHash(Period), 0x43494E44u) & 0x7FFFFFFFu);
    }
    return FMath::RandRange(1, MAX_int32 - 1);
}

template <typename T> T* ANexusCinderRealm::AddPart()
{
    T* Part = NewObject<T>(this, NAME_None, RF_Transient);
    Part->SetupAttachment(RootComponent);
    Part->SetUsingAbsoluteLocation(true); // the layout is in world space
    Part->SetUsingAbsoluteRotation(true);
    Part->SetUsingAbsoluteScale(true);
    Parts.Add(Part);
    return Part;
}

UProceduralMeshComponent* ANexusCinderRealm::AddMesh(UMaterialInterface* Material, bool bCollision)
{
    UProceduralMeshComponent* Mesh = AddPart<UProceduralMeshComponent>();
    // Cooked before anyone can fall through it.
    Mesh->bUseAsyncCooking = false;
    Mesh->bUseComplexAsSimpleCollision = true;
    if (bCollision)
    {
        Mesh->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
    }
    else
    {
        Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Mesh->SetCastShadow(false);
    }
    Mesh->RegisterComponent();
    Mesh->SetMaterial(0, Material);
    return Mesh;
}

UPointLightComponent* ANexusCinderRealm::AddLight(const FVector& At, float Candelas, float Radius)
{
    UPointLightComponent* Light = AddPart<UPointLightComponent>();
    Light->SetWorldLocation(At);
    Light->SetIntensityUnits(ELightUnits::Candelas);
    Light->SetIntensity(Candelas);
    Light->SetAttenuationRadius(Radius);
    Light->SetLightColor(FLinearColor(1.f, 0.32f, 0.07f));
    Light->SetCastShadows(false);
    Light->RegisterComponent();
    return Light;
}

void ANexusCinderRealm::Build(int32 InSeed)
{
    for (UActorComponent* Part : Parts)
    {
        if (Part)
        {
            Part->DestroyComponent();
        }
    }
    Parts.Reset();
    LavaLights.Reset();
    CraterLight = nullptr;
    Bombs.Reset();

    const double Start = FPlatformTime::Seconds();
    Layout.Generate(InSeed);
    const double Shaped = FPlatformTime::Seconds();
    BuildGround();
    BuildRoofs();
    BuildLava();
    BuildRocks();
    BuildLights();
    BuildEdge();
    UE_LOG(LogNexusCinder, Log, TEXT("Cinderreach seed %d: %d cones, %d rivers, %d lakes, %d ranges, %d ravines, %d loot spots (%.0f ms to lay out, %.0f ms to build)"),
           InSeed, Layout.Cones.Num(), Layout.Rivers.Num(), Layout.Lakes.Num(), Layout.Ranges.Num(), Layout.Ravines.Num(), Layout.Loot.Num(), (Shaped - Start) * 1000.0,
           (FPlatformTime::Seconds() - Shaped) * 1000.0);
}

void ANexusCinderRealm::BuildGround()
{
    constexpr int32 Cells = FNexusCinderLayout::Cells;
    constexpr int32 PerTile = 32;
    auto Height = [this](int32 X, int32 Y) {
        return double(Layout.Heights[FNexusCinderLayout::Index(FMath::Clamp(X, 0, Cells), FMath::Clamp(Y, 0, Cells))]);
    };
    for (int32 TileY = 0; TileY < Cells; TileY += PerTile)
    {
        for (int32 TileX = 0; TileX < Cells; TileX += PerTile)
        {
            FMeshBuild Tile;
            for (int32 Y = TileY; Y <= TileY + PerTile; ++Y)
            {
                for (int32 X = TileX; X <= TileX + PerTile; ++X)
                {
                    const FVector2D P = FNexusCinderLayout::PointAt(X, Y);
                    const FVector Normal = FVector(Height(X - 1, Y) - Height(X + 1, Y), Height(X, Y - 1) - Height(X, Y + 1),
                                                   2.0 * FNexusCinderLayout::CellSize).GetSafeNormal();
                    const float Heat = Layout.Heat[FNexusCinderLayout::Index(X, Y)];
                    // Red: how near lava it is.
                    Tile.Add(FVector(P, Height(X, Y)), Normal, P / 100.0, FColor(uint8(FMath::Clamp(Heat, 0.f, 1.f) * 255.f), 128, 0));
                }
            }
            for (int32 Y = 0; Y < PerTile; ++Y)
            {
                for (int32 X = 0; X < PerTile; ++X)
                {
                    const int32 A = X + Y * (PerTile + 1), C = A + PerTile + 1;
                    Tile.Tri(A, A + 1, C, FVector::UpVector);
                    Tile.Tri(A + 1, C + 1, C, FVector::UpVector);
                }
            }
            Tile.Into(AddMesh(GroundMaterial, true), true);
        }
    }
}

void ANexusCinderRealm::BuildRoofs()
{
    // Strips across the way, each with the rock's surface on top and an arched ceiling under it.
    constexpr int32 Columns = 21;
    FMeshBuild Roof;
    for (const FNexusCinderLayout::FRavine& Ravine : Layout.Ravines)
    {
        const int32 Count = Ravine.Points.Num();
        for (int32 First = 0; First < Count; ++First)
        {
            if (!Ravine.Roofed[First])
            {
                continue;
            }
            int32 Last = First;
            while (Last + 1 < Count && Ravine.Roofed[Last + 1])
            {
                ++Last;
            }
            const int32 Rows = Last - First + 1;
            if (Rows > 1)
            {
                TArray<FVector> Tops, Undersides;
                for (int32 I = First; I <= Last; ++I)
                {
                    const FVector2D Way = (Ravine.Points[FMath::Min(I + 1, Count - 1)] - Ravine.Points[FMath::Max(I - 1, 0)]).GetSafeNormal();
                    const FVector2D Side(-Way.Y, Way.X);
                    const double Half = Ravine.HalfWidth[I];
                    for (int32 Column = 0; Column < Columns; ++Column)
                    {
                        // On past the walls, where the top dives under the ground beside it.
                        const double Across = (2.0 * Column / (Columns - 1) - 1.0) * (Half + 800.0);
                        const FVector2D P = Ravine.Points[I] + Side * Across;
                        const double Beyond = FMath::Max(0.0, FMath::Abs(Across) - Half - 520.0);
                        const double Top = Layout.SurfaceAt(P) + 5.0 - Beyond * 0.8;
                        const double Arch = FMath::Sqrt(FMath::Max(0.0, 1.0 - FMath::Square(Across / (Half + 300.0))));
                        const double Rough = FMath::PerlinNoise2D(P / 330.0) * 70.0 + FMath::PerlinNoise2D(P / 120.0) * 25.0;
                        const double Under = Ravine.Level[I] - 60.0 + Arch * (Ravine.Headroom[I] + 60.0) + Rough * Arch;
                        Tops.Add(FVector(P, Top));
                        Undersides.Add(FVector(P, FMath::Min(Under, Top - 130.0)));
                    }
                }
                auto Surface = [&](const TArray<FVector>& Points, double Facing) {
                    const int32 Base = Roof.Points.Num();
                    for (int32 Row = 0; Row < Rows; ++Row)
                    {
                        for (int32 Column = 0; Column < Columns; ++Column)
                        {
                            auto At = [&](int32 R, int32 C) { return Points[FMath::Clamp(R, 0, Rows - 1) * Columns + FMath::Clamp(C, 0, Columns - 1)]; };
                            FVector Normal = FVector::CrossProduct(At(Row + 1, Column) - At(Row - 1, Column), At(Row, Column + 1) - At(Row, Column - 1)).GetSafeNormal();
                            Normal *= FMath::Sign(Normal.Z) * Facing;
                            const FVector P = At(Row, Column);
                            const uint8 Warm = Facing < 0.0 && Ravine.bPass ? 120 : 0;
                            Roof.Add(P, Normal, FVector2D(P) / 100.0, FColor(Warm, 128, 0));
                        }
                    }
                    for (int32 Row = 0; Row + 1 < Rows; ++Row)
                    {
                        for (int32 Column = 0; Column + 1 < Columns; ++Column)
                        {
                            const int32 A = Base + Row * Columns + Column;
                            Roof.Tri(A, A + 1, A + Columns, FVector(0.0, 0.0, Facing));
                            Roof.Tri(A + 1, A + Columns + 1, A + Columns, FVector(0.0, 0.0, Facing));
                        }
                    }
                };
                Surface(Tops, 1.0);
                Surface(Undersides, -1.0);
                // The rock face over each mouth.
                for (const int32 Row : {0, Rows - 1})
                {
                    const FVector Inside = Tops[(Row == 0 ? 1 : Rows - 2) * Columns + Columns / 2];
                    for (int32 Column = 0; Column + 1 < Columns; ++Column)
                    {
                        const int32 A = Row * Columns + Column;
                        const FVector Out = (Tops[Row * Columns + Columns / 2] - Inside).GetSafeNormal2D();
                        const FVector Behind = (Tops[A] + Undersides[A]) * 0.5 - Out * 1000.0;
                        Roof.Facet(Tops[A], Tops[A + 1], Undersides[A], Behind, FColor(0, 128, 0));
                        Roof.Facet(Tops[A + 1], Undersides[A + 1], Undersides[A], Behind, FColor(0, 128, 0));
                    }
                }
            }
            First = Last;
        }
    }
    Roof.Into(AddMesh(GroundMaterial, true), true);
}

void ANexusCinderRealm::BuildLava()
{
    FMeshBuild Lava;
    for (const FNexusCinderLayout::FRiver& River : Layout.Rivers)
    {
        // A ribbon; V runs along it in metres, which is the way the material flows.
        double Along = 0.0;
        for (int32 I = 0; I < River.Points.Num(); ++I)
        {
            const FVector2D Way = (River.Points[FMath::Min(I + 1, River.Points.Num() - 1)] - River.Points[FMath::Max(I - 1, 0)]).GetSafeNormal();
            const FVector2D Side = FVector2D(-Way.Y, Way.X) * (River.HalfWidth[I] + 110.0); // on under the banks
            Along += I > 0 ? FVector2D::Distance(River.Points[I], River.Points[I - 1]) : 0.0;
            for (const double Across : {-1.0, 0.0, 1.0})
            {
                Lava.Add(FVector(River.Points[I] + Side * Across, River.Level[I]), FVector::UpVector,
                         FVector2D(Across * River.HalfWidth[I], Along) / 100.0);
            }
            if (I > 0)
            {
                const int32 N = Lava.Points.Num() - 3, O = N - 3;
                for (int32 Strip = 0; Strip < 2; ++Strip)
                {
                    Lava.Tri(O + Strip, O + Strip + 1, N + Strip, FVector::UpVector);
                    Lava.Tri(O + Strip + 1, N + Strip + 1, N + Strip, FVector::UpVector);
                }
            }
        }
    }
    for (const FNexusCinderLayout::FLake& Lake : Layout.Lakes)
    {
        constexpr int32 Sides = 32;
        const FVector Centre(Lake.Centre, Lake.Level + 1.0);
        const int32 First = Lava.Add(Centre, FVector::UpVector, Lake.Centre / 100.0);
        for (int32 Side = 0; Side <= Sides; ++Side)
        {
            const double Angle = 2.0 * PI * Side / Sides;
            const FVector2D P = Lake.Centre + FVector2D(FMath::Cos(Angle), FMath::Sin(Angle)) * (Lake.Radius + 130.0);
            Lava.Add(FVector(P, Lake.Level + 1.0), FVector::UpVector, P / 100.0);
            if (Side > 0)
            {
                Lava.Tri(First, First + Side, First + Side + 1, FVector::UpVector);
            }
        }
    }
    Lava.Into(AddMesh(LavaMaterial, false), false);
}

void ANexusCinderRealm::BuildRocks()
{
    FRandomStream Rng(Layout.Seed ^ 0x5bd1e995);
    FMeshBuild Basalt, Obsidian;
    const FColor Plain(0, 128, 0);
    for (const FNexusCinderLayout::FProp& Cluster : Layout.Columns)
    {
        // Hexagons packed like a honeycomb, tallest in the middle.
        constexpr double Radius = 85.0;
        const double Tall = Cluster.Size * 1.9;
        const FVector2D Lean = FVector2D(1.0, 0.0).GetRotated(Rng.FRandRange(0.f, 360.f)) * Rng.FRandRange(0.f, 0.22f);
        const int32 Rings = FMath::CeilToInt32(Cluster.Size / (Radius * 1.75));
        for (int32 Q = -Rings; Q <= Rings; ++Q)
        {
            for (int32 R = -Rings; R <= Rings; ++R)
            {
                const FVector2D Offset(Radius * 1.732 * (Q + R * 0.5), Radius * 1.5 * R);
                const double Out = Offset.Size() / Cluster.Size;
                if (Out > 1.0 || Rng.FRand() < Out * 0.35)
                {
                    continue;
                }
                const FVector Foot = Layout.OnGround(FVector2D(Cluster.Location) + Offset) - FVector(0.0, 0.0, 120.0);
                const double Height = 120.0 + Tall * (1.0 - Out * Out * 0.85) * Rng.FRandRange(0.55f, 1.f);
                AddPrism(Basalt, Foot, FVector(Lean * Height, Height), Radius * 0.985, 1.0, 6, 30.0,
                         FVector(Rng.FRandRange(-0.12f, 0.12f), Rng.FRandRange(-0.12f, 0.12f), 1.0), Plain);
            }
        }
    }
    for (const FNexusCinderLayout::FProp& Boulder : Layout.Boulders)
    {
        const FVector Radii = Boulder.Size * FVector(Rng.FRandRange(0.75f, 1.25f), Rng.FRandRange(0.75f, 1.1f), Rng.FRandRange(0.55f, 0.95f));
        AddBoulder(Basalt, Boulder.Location + FVector(0.0, 0.0, Radii.Z * 0.35), Radii, Boulder.Yaw, Rng.FRandRange(0.f, 200.f), Plain);
    }
    for (const FNexusCinderLayout::FProp& Spike : Layout.Spikes)
    {
        for (int32 Shard = Rng.RandRange(2, 5); Shard > 0; --Shard)
        {
            const FVector2D Out = FVector2D(1.0, 0.0).GetRotated(Rng.FRandRange(0.f, 360.f));
            const double Height = Spike.Size * Rng.FRandRange(0.4f, 1.f);
            const FVector Foot = Layout.OnGround(FVector2D(Spike.Location) + Out * Spike.Size * 0.18) - FVector(0.0, 0.0, 40.0);
            AddPrism(Obsidian, Foot, FVector(Out * Height * Rng.FRandRange(0.1f, 0.5f), Height), Height * 0.13, 0.12, 5, Rng.FRandRange(0.f, 72.f),
                     FVector::UpVector, Plain);
        }
    }
    Basalt.Into(AddMesh(BasaltMaterial, true), true);
    Obsidian.Into(AddMesh(ObsidianMaterial, true), true);
}

void ANexusCinderRealm::BuildLights()
{
    const FNexusCinderLayout::FLake& Crater = Layout.Lakes[0];
    CraterLight = AddLight(FVector(Crater.Centre, Crater.Level + 700.0), CraterCandelas, 6000.f);
    for (int32 Lake = 1; Lake < Layout.Lakes.Num(); ++Lake)
    {
        LavaLights.Add(AddLight(FVector(Layout.Lakes[Lake].Centre, Layout.Lakes[Lake].Level + 300.0), RiverCandelas * 1.5f, 2800.f));
    }
    // Caverns, and ravines where little daylight comes down, are lit by the embers in their walls.
    for (const FNexusCinderLayout::FRavine& Ravine : Layout.Ravines)
    {
        for (int32 I = 3; I < Ravine.Points.Num() - 3; I += Ravine.bPass ? 5 : 8)
        {
            if (Ravine.Roofed[I] || !Ravine.bPass)
            {
                const FVector2D Way = (Ravine.Points[I] - Ravine.Points[I - 1]).GetSafeNormal();
                const FVector2D Side = FVector2D(-Way.Y, Way.X) * Ravine.HalfWidth[I] * (I % 2 ? 0.6 : -0.6);
                AddLight(FVector(Ravine.Points[I] + Side, Ravine.Level[I] + 130.0), Ravine.Roofed[I] ? CavernCandelas : RavineCandelas, 1500.f);
            }
        }
    }
    // Spread along the rivers, up to a fixed number whatever their length.
    int32 Points = 0;
    for (const FNexusCinderLayout::FRiver& River : Layout.Rivers)
    {
        Points += River.Points.Num();
    }
    const int32 Every = FMath::Max(5, FMath::DivideAndRoundUp(Points, 26));
    for (const FNexusCinderLayout::FRiver& River : Layout.Rivers)
    {
        for (int32 I = Every / 2; I < River.Points.Num(); I += Every)
        {
            if (River.Ford[I] < 0.5)
            {
                LavaLights.Add(AddLight(FVector(River.Points[I], River.Level[I] + 220.0), RiverCandelas, 2200.f));
            }
        }
    }
}

void ANexusCinderRealm::BuildEdge()
{
    // The cliffs are too steep to climb; walls stop whoever gets up them anyway.
    const FVector2D Middle = FNexusCinderLayout::Min + FVector2D(FNexusCinderLayout::Size * 0.5);
    const double Out = FNexusCinderLayout::Size * 0.5 - 150.0;
    for (const FVector2D Side : {FVector2D(1, 0), FVector2D(-1, 0), FVector2D(0, 1), FVector2D(0, -1)})
    {
        UBoxComponent* Wall = AddPart<UBoxComponent>();
        Wall->SetBoxExtent(FVector(Side.X != 0.0 ? 100.0 : Out, Side.Y != 0.0 ? 100.0 : Out, 15000.0), false);
        Wall->SetWorldLocation(FVector(Middle + Side * Out, 10000.0));
        Wall->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
        Wall->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
        Wall->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
        Wall->SetCanEverAffectNavigation(false);
        Wall->RegisterComponent();
    }
}

void ANexusCinderRealm::MoveCamp()
{
    const FTransform From(CampNow.Get(FTransform(CampPlacedAt))), To(FRotator(0.0, Layout.CampYaw, 0.0), Layout.Camp);
    CampNow = To;
    for (TActorIterator<AActor> It(GetWorld()); It; ++It)
    {
        if (It->ActorHasTag(CampTag))
        {
            It->SetActorTransform(It->GetActorTransform().GetRelativeTransform(From) * To, false, nullptr, ETeleportType::TeleportPhysics);
        }
    }
}

void ANexusCinderRealm::PlaceLoot()
{
    float Total = 0.f;
    for (const FNexusCinderLoot& Entry : LootTable)
    {
        Total += FMath::Max(Entry.Weight, 0.f);
    }
    if (Total <= 0.f)
    {
        return;
    }
    FRandomStream Rng(Layout.Seed ^ 0x1b873593);
    for (int32 Spot = 0; Spot < Layout.Loot.Num(); ++Spot)
    {
        // The first is the summit's: worth the climb.
        for (int32 Pile = Spot == 0 ? 3 : Rng.RandRange(1, 2); Pile > 0; --Pile)
        {
            float Pick = Rng.FRand() * Total;
            const FNexusCinderLoot* Chosen = &LootTable.Last();
            for (const FNexusCinderLoot& Entry : LootTable)
            {
                Pick -= FMath::Max(Entry.Weight, 0.f);
                if (Pick <= 0.f)
                {
                    Chosen = &Entry;
                    break;
                }
            }
            const int32 Count = Rng.RandRange(Chosen->MinCount, FMath::Max(Chosen->MinCount, Chosen->MaxCount));
            const FVector2D Beside = FVector2D(70.0, 0.0).GetRotated(120.0 * Pile);
            UNexusItemDefinition* Item = Chosen->Item.LoadSynchronous();
            if (!Item)
            {
                continue;
            }
            const FTransform At(FRotator(0.0, Rng.FRandRange(0.f, 360.f), 0.0),
                                Layout.OnGround(FVector2D(Layout.Loot[Spot]) + Beside) + FVector(0.0, 0.0, 40.0));
            // Named for the seed: what was taken stays taken while this land lasts.
            FActorSpawnParameters Params;
            Params.Name = FName(*FString::Printf(TEXT("CinderLoot_%d_%d_%d"), Layout.Seed, Spot, Pile));
            Params.NameMode = FActorSpawnParameters::ESpawnActorNameMode::Requested;
            Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
            Params.bDeferConstruction = true;
            if (ANexusWorldItem* Pickup = GetWorld()->SpawnActor<ANexusWorldItem>(ANexusWorldItem::StaticClass(), At, Params))
            {
                Pickup->Item = Item;
                Pickup->Count = Count;
                Pickup->FinishSpawning(At);
            }
        }
    }
}

void ANexusCinderRealm::SetMood()
{
    // The sun comes from elsewhere and the ash hangs thicker or thinner.
    FRandomStream Rng(Layout.Seed ^ 0x27d4eb2f);
    for (TActorIterator<ADirectionalLight> It(GetWorld()); It; ++It)
    {
        It->AddActorWorldRotation(FRotator(0.0, Rng.FRandRange(0.f, 360.f), 0.0));
    }
    for (TActorIterator<AExponentialHeightFog> It(GetWorld()); It; ++It)
    {
        It->GetComponent()->SetFogDensity(It->GetComponent()->FogDensity * Rng.FRandRange(0.35f, 1.1f));
    }
}

void ANexusCinderRealm::Reshape(int32 InSeed)
{
    UE_LOG(LogNexusCinder, Log, TEXT("Cinderreach: the server's land is seed %d, not %d: building it"), InSeed, Layout.Seed);
    // The old land's loot goes with it.
    const FString OldLoot = FString::Printf(TEXT("CinderLoot_%d_"), Layout.Seed);
    for (TActorIterator<ANexusWorldItem> It(GetWorld()); It; ++It)
    {
        if (It->GetName().StartsWith(OldLoot))
        {
            It->Destroy();
        }
    }
    Build(InSeed);
    MoveCamp();
    PlaceLoot();
    UnburyPickups();
    // Whoever is here stands on the new ground, not in it.
    for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
    {
        APawn* Pawn = It->Get() ? It->Get()->GetPawn() : nullptr;
        if (!Pawn)
        {
            continue;
        }
        const FVector At = Pawn->GetActorLocation();
        const double Feet = Layout.GroundAt(FVector2D(At)) + Pawn->GetDefaultHalfHeight() + 5.0;
        if (At.Z < Feet)
        {
            Pawn->SetActorLocation(FVector(At.X, At.Y, Feet), false, nullptr, ETeleportType::TeleportPhysics);
        }
    }
}

void ANexusCinderRealm::UnburyPickups()
{
    for (TActorIterator<ANexusWorldItem> It(GetWorld()); It; ++It)
    {
        const FVector At = It->GetActorLocation();
        if (const double Ground = Layout.GroundAt(FVector2D(At)); At.Z < Ground)
        {
            It->SetActorLocation(FVector(At.X, At.Y, Ground + 40.0), false, nullptr, ETeleportType::TeleportPhysics);
        }
    }
}

void ANexusCinderRealm::Erupt()
{
    GetWorldTimerManager().SetTimer(EruptTimer, this, &ANexusCinderRealm::Erupt, FMath::Max(5.f, FMath::FRandRange(float(EruptEvery.X), float(EruptEvery.Y))));
    if (Layout.Lakes.IsEmpty())
    {
        return;
    }
    Flare = FlareTime;
    const FNexusCinderLayout::FLake& Crater = Layout.Lakes[0];
    const FVector From(Crater.Centre, Crater.Level);
    const double Gravity = GetWorld()->GetGravityZ();
    for (int32 Count = FMath::RandRange(10, 18), Try = 0; Count > 0 && Try < 80; ++Try)
    {
        const FVector2D To = Crater.Centre + FVector2D(1.0, 0.0).GetRotated(FMath::FRandRange(0.f, 360.f)) * FMath::FRandRange(1800.f, 9500.f);
        const FVector2D In = To - FNexusCinderLayout::Min;
        if (In.GetMin() < 600.0 || In.GetMax() > FNexusCinderLayout::Size - 600.0 ||
            Layout.IsCut(To) || FVector2D::Distance(To, FNexusCinderLayout::GatePad) < FNexusCinderLayout::GatePadRadius + 800.0 ||
            FVector2D::Distance(To, FVector2D(Layout.Camp)) < FNexusCinderLayout::CampRadius + 500.0)
        {
            continue;
        }
        --Count;
        FBomb& Bomb = Bombs.AddDefaulted_GetRef();
        Bomb.Land = Layout.OnGround(To);
        Bomb.Left = FMath::FRandRange(3.2f, 5.5f);
        Bomb.Scale = FMath::FRandRange(0.5f, 1.7f);
        Bomb.Velocity = (Bomb.Land - From) / Bomb.Left - FVector(0.0, 0.0, 0.5 * Gravity * Bomb.Left);
        UStaticMeshComponent* Mesh = NewObject<UStaticMeshComponent>(this, NAME_None, RF_Transient);
        Mesh->SetStaticMesh(BombMesh);
        Mesh->SetMaterial(0, LavaMaterial);
        Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Mesh->SetCastShadow(false);
        Mesh->SetupAttachment(RootComponent);
        Mesh->RegisterComponent();
        Mesh->SetWorldLocation(From);
        Mesh->SetWorldScale3D(FVector(Bomb.Scale));
        Bomb.Mesh = Mesh;
    }
}

void ANexusCinderRealm::BurnPlayers() const
{
    for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
    {
        const APlayerController* Player = It->Get();
        const APawn* Pawn = Player && Player->IsLocalController() ? Player->GetPawn() : nullptr;
        UNexusHealthComponent* Health = Pawn ? Pawn->FindComponentByClass<UNexusHealthComponent>() : nullptr;
        if (Health && Layout.IsInLava(Pawn->GetActorLocation() - FVector(0.0, 0.0, Pawn->GetDefaultHalfHeight())))
        {
            Health->Ignite(BurnSeconds, BurnDamagePerSecond, FlameMaterial);
        }
    }
}

void ANexusCinderRealm::Tick(float DeltaTime)
{
    Super::Tick(DeltaTime);
    if (bOwnsLocalServer)
    {
        JoinLocalServer();
    }
    if (const int32 Served = ServerSeed(); Served != 0 && Served != Layout.Seed)
    {
        Reshape(Served);
    }
    BurnPlayers();
    const float Now = GetWorld()->GetTimeSeconds();
    Flare = FMath::Max(0.f, Flare - DeltaTime);
    if (CraterLight)
    {
        const float Burst = Flare / FlareTime;
        CraterLight->SetIntensity(CraterCandelas * (1.f + 0.2f * FMath::PerlinNoise1D(Now * 1.7f) + 6.f * Burst * Burst));
    }
    for (int32 I = 0; I < LavaLights.Num(); ++I)
    {
        if (LavaLights[I])
        {
            LavaLights[I]->SetIntensity(RiverCandelas * (1.f + 0.35f * FMath::PerlinNoise1D(Now * 0.9f + I * 7.3f)));
        }
    }

    const double Gravity = GetWorld()->GetGravityZ();
    for (int32 I = Bombs.Num() - 1; I >= 0; --I)
    {
        FBomb& Bomb = Bombs[I];
        UStaticMeshComponent* Mesh = Bomb.Mesh.Get();
        Bomb.Left -= DeltaTime;
        if (!Mesh || Bomb.Left < -CoolTime)
        {
            if (Mesh)
            {
                Mesh->DestroyComponent();
            }
            Bombs.RemoveAtSwap(I);
            continue;
        }
        if (Bomb.Left > 0.f)
        {
            Mesh->AddWorldOffset(Bomb.Velocity * DeltaTime + FVector(0.0, 0.0, 0.5 * Gravity * DeltaTime * DeltaTime));
            Bomb.Velocity.Z += Gravity * DeltaTime;
        }
        else
        {
            // Splashes flat, then sinks away.
            const float Cooled = -Bomb.Left / CoolTime;
            const float Spread = Bomb.Scale * (1.f + 0.8f * FMath::Min(Cooled * 6.f, 1.f)) * (1.f - Cooled);
            Mesh->SetWorldLocation(Bomb.Land);
            Mesh->SetWorldScale3D(FVector(Spread, Spread, Spread * 0.25f));
        }
    }
}
