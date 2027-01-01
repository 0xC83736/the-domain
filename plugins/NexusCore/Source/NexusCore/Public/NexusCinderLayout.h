#pragma once

#include "CoreMinimal.h"

/**
 * FNexusCinderLayout
 *
 * One Cinderreach, worked out from a seed: a volcano and smaller cones,
 * lava rivers running down from it into lakes, dunes, mountain ranges with
 * a cavern leading through each, ravines with rock bridges, a rim of cliffs,
 * where the Ember Rally camp and the loot go, and where rocks stand.
 * Pure data, no actors: ANexusCinderRealm turns it into meshes.
 *
 * World frame, cm. The ground round the arrival gate is always flat at
 * Z 0, so what is placed there by hand fits every seed. The same seed
 * always gives the same layout, and every layout can be crossed: from the
 * gate a player can walk to the camp, to each loot spot and through at
 * least one cavern (a seed that fails this is replaced by one derived from
 * it).
 */
struct NEXUSCORE_API FNexusCinderLayout
{
    /** Grid cells per side, and their size. */
    static constexpr int32 Cells = 256;
    static constexpr double CellSize = 160.0;
    static constexpr double Size = Cells * CellSize;
    /** The corner with the smallest X and Y: the gate is near the west edge. */
    static const FVector2D Min;
    /** Centre of the flat ground round the arrival gate, and its radius. */
    static const FVector2D GatePad;
    static constexpr double GatePadRadius = 2800.0;
    static constexpr double CampRadius = 1500.0;

    struct FCone
    {
        FVector2D Centre;
        double Radius = 0.0;
        double Height = 0.0;
        double CraterRadius = 0.0;
        double CraterDepth = 0.0;
    };

    /** Points a few metres apart; Level is the lava's surface there and only ever falls. */
    struct FRiver
    {
        TArray<FVector2D> Points;
        TArray<double> Level;
        /** Half the width of the lava. */
        TArray<double> HalfWidth;
        /** 1 where the lava has crusted over and can be walked across, 0 elsewhere. */
        TArray<double> Ford;
    };

    /** Mountains either side of the line from A to B. */
    struct FRange
    {
        FVector2D A;
        FVector2D B;
        /** From the line to the foot of the slope. */
        double Width = 0.0;
        double Height = 0.0;
    };

    /**
     * A way cut into the land with steep walls: open to the sky (a ravine),
     * or with rock left over it (a cavern through a mountain, or a bridge
     * across a ravine). Both ends come up to the ground at a walkable slope.
     */
    struct FRavine
    {
        TArray<FVector2D> Points;
        /** The floor. */
        TArray<double> Level;
        /** Half the width of the floor. */
        TArray<double> HalfWidth;
        /** From the floor up to the middle of the ceiling, where Roofed. */
        TArray<double> Headroom;
        TArray<bool> Roofed;
        /** Leads through a mountain range. */
        bool bPass = false;

        int32 Middle() const { return Points.Num() / 2; }
    };

    struct FLake
    {
        FVector2D Centre;
        double Radius = 0.0;
        double Level = 0.0;
    };

    struct FProp
    {
        FVector Location;
        double Size = 0.0;
        double Yaw = 0.0;
    };

    int32 Seed = 0;
    /** Cones[0] is the volcano. */
    TArray<FCone> Cones;
    TArray<FRiver> Rivers;
    /** Lakes[0] is the one in the volcano's crater. */
    TArray<FLake> Lakes;
    TArray<FRange> Ranges;
    TArray<FRavine> Ravines;
    FVector Camp = FVector::ZeroVector;
    double CampYaw = 0.0;
    /** Loot spots on the ground, all reachable on foot. */
    TArray<FVector> Loot;
    /** Middles of basalt column clusters, boulders and obsidian spikes. */
    TArray<FProp> Columns;
    TArray<FProp> Boulders;
    TArray<FProp> Spikes;

    /** (Cells + 1)^2 ground heights, X first. */
    TArray<float> Heights;
    /** The same before the ravines were cut: the top of the rock over a cavern. */
    TArray<float> Surface;
    /** Per height: in a ravine or cavern, or on its walls. */
    TArray<bool> Cut;
    /** Per height: 0 away from lava, 1 beside it. Caverns are warm too. */
    TArray<float> Heat;
    /** Per height: the lava's surface there, or -MAX_flt where there is none. */
    TArray<float> LavaTop;
    /** Per height: can be walked to from the gate. */
    TArray<bool> Reachable;

    void Generate(int32 InSeed);

    static int32 Index(int32 X, int32 Y) { return X + Y * (Cells + 1); }
    static FVector2D PointAt(int32 X, int32 Y) { return Min + FVector2D(X, Y) * CellSize; }
    /** The ground at a world XY (clamped to the realm's edge); in a cavern, its floor. */
    double GroundAt(const FVector2D& P) const { return HeightIn(Heights, P); }
    /** The ground as it was before the ravines were cut. */
    double SurfaceAt(const FVector2D& P) const { return HeightIn(Surface, P); }
    FVector OnGround(const FVector2D& P) const { return FVector(P, GroundAt(P)); }
    bool IsLava(const FVector2D& P) const;
    /** Whether someone whose feet are here stands in lava, not on a crossing or a bridge over it. */
    bool IsInLava(const FVector& Feet) const;
    bool IsCut(const FVector2D& P) const;
    bool IsReachable(const FVector2D& P) const;

private:
    bool TryGenerate(int32 InSeed);
    double BaseHeight(const FVector2D& P) const;
    void AddRiver(FRandomStream& Rng, double Angle);
    void AddRanges(FRandomStream& Rng);
    void ShapeGround();
    /** A cavern through Range. */
    bool AddPass(FRandomStream& Rng, const FRange& Range);
    bool AddRavine(FRandomStream& Rng);
    /** Whether a way this wide keeps off the lava, the gate, the camp, the edge and the other ravines. */
    bool IsClear(const TArray<FVector2D>& Points, double HalfWidth) const;
    /** Fits Ravine.Level to the ground: Want, but never above ground, and never too steep to walk. */
    void SetFloor(FRavine& Ravine, const TArray<double>& Want) const;
    /** The lowest rock surface over point I of Ravine. */
    double RockOver(const FRavine& Ravine, int32 I) const;
    void CutRavines();
    void FindReachable();
    void PlaceLoot(FRandomStream& Rng);
    void PlaceProps(FRandomStream& Rng);
    int32 NearestIndex(const FVector2D& P) const;
    static double HeightIn(const TArray<float>& Grid, const FVector2D& P);

    FVector2D NoiseOffset = FVector2D::ZeroVector;
    /** What sets one land apart from another, besides where things are. */
    FVector2D Wind = FVector2D(1.0, 0.0);
    double DuneHeight = 0.0;
    double DuneLength = 0.0;
    double Swell = 0.0;
    double Ruggedness = 0.0;
    double MesaHeight = 0.0;
};
