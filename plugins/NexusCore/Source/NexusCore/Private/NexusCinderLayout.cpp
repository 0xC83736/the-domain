#include "NexusCinderLayout.h"

#include "Async/ParallelFor.h"
#include "Math/RandomStream.h"

const FVector2D FNexusCinderLayout::Min(-11000.0, -20480.0);
const FVector2D FNexusCinderLayout::GatePad(-6600.0, 0.0);

namespace
{
constexpr double RiverStep = 400.0;
constexpr double LavaDepth = 120.0;
/** The cliffs round the edge. */
constexpr double RimWidth = 1800.0;
/** Lava stays this far inside the edge. */
constexpr double LavaMargin = 4200.0;
/** Steepest ground counted as walkable: a little under the 44.8 degrees characters manage. */
constexpr double MaxSlope = 0.84;

constexpr double RavineStep = 200.0;
/** How steep a ravine's floor may be. */
constexpr double RavineSlope = 0.42;
/** Its walls rise over this distance. */
constexpr double WallWidth = 240.0;
/** Least rock over a cavern. */
constexpr double RoofThickness = 280.0;

double Smooth(double From, double To, double X)
{
    return FMath::SmoothStep(From, To, X);
}

/** Layered noise, about -1..1. */
double Fbm(const FVector2D& P, double Scale, int32 Octaves)
{
    double Sum = 0.0, Amplitude = 1.0, Total = 0.0;
    FVector2D At = P / Scale;
    for (int32 Octave = 0; Octave < Octaves; ++Octave)
    {
        Sum += Amplitude * FMath::PerlinNoise2D(At);
        Total += Amplitude;
        Amplitude *= 0.5;
        At = At * 2.03 + FVector2D(17.3, -9.1);
    }
    return Sum / Total;
}

double EdgeDistance(const FVector2D& P)
{
    const FVector2D In = P - FNexusCinderLayout::Min;
    return FMath::Min(FMath::Min(In.X, In.Y), FMath::Min(FNexusCinderLayout::Size - In.X, FNexusCinderLayout::Size - In.Y));
}

double SegmentDistance(const FVector2D& P, const FVector2D& A, const FVector2D& B)
{
    const FVector2D AB = B - A;
    const double T = FMath::Clamp(FVector2D::DotProduct(P - A, AB) / FMath::Max(AB.SizeSquared(), 1.0), 0.0, 1.0);
    return FVector2D::Distance(P, A + AB * T);
}

/** Lava's bed, then a lip just above the lava, then easing out to the ground that was there. */
double Bank(double Distance, double HalfWidth, double Level, double Ford, double Ground)
{
    const double Bed = FMath::Lerp(Level - LavaDepth, Level + 35.0, Ford);
    const double Lip = Level + 45.0;
    const double LipAt = HalfWidth + 200.0;
    if (Distance < LipAt)
    {
        return FMath::Lerp(Bed, Lip, Smooth(HalfWidth - 60.0, LipAt, Distance));
    }
    // Wide enough that the bank can be walked, however deep the channel.
    const double Reach = 500.0 + 2.2 * FMath::Abs(Ground - Lip);
    return FMath::Lerp(Lip, Ground, Smooth(LipAt, LipAt + Reach, Distance));
}
} // namespace

void FNexusCinderLayout::Generate(int32 InSeed)
{
    // Nearly every seed works first time; the last try is kept whatever it is like.
    int32 Try = InSeed;
    for (int32 Attempt = 0; Attempt < 24; ++Attempt)
    {
        if (TryGenerate(Try))
        {
            break;
        }
        Try = static_cast<int32>(HashCombineFast(static_cast<uint32>(Try), 0x9E3779B9u) & 0x7FFFFFFFu);
    }
    Seed = InSeed;
}

bool FNexusCinderLayout::TryGenerate(int32 InSeed)
{
    *this = FNexusCinderLayout();
    Seed = InSeed;
    FRandomStream Rng(InSeed);
    NoiseOffset = FVector2D(Rng.FRandRange(-90000.f, 90000.f), Rng.FRandRange(-90000.f, 90000.f));
    Wind = FVector2D(1.0, 0.0).GetRotated(Rng.FRandRange(0.f, 180.f));
    DuneHeight = Rng.FRandRange(30.f, 170.f);
    DuneLength = Rng.FRandRange(280.f, 520.f);
    Swell = Rng.FRandRange(500.f, 1300.f);
    Ruggedness = Rng.FRandRange(300.f, 1300.f);
    MesaHeight = FMath::Max(0.f, Rng.FRandRange(-400.f, 1100.f)); // about a quarter have none

    // The volcano, anywhere but by the gate.
    FCone Volcano;
    Volcano.Centre = FVector2D(Rng.FRandRange(6500.f, 20500.f), Rng.FRandRange(-11500.f, 11500.f));
    Volcano.Radius = Rng.FRandRange(6500.f, 9000.f);
    Volcano.Height = Volcano.Radius * Rng.FRandRange(0.45f, 0.68f);
    Volcano.CraterRadius = Rng.FRandRange(900.f, 1500.f);
    Volcano.CraterDepth = Rng.FRandRange(500.f, 800.f);
    Cones.Add(Volcano);
    for (int32 Left = Rng.RandRange(1, 4), Try = 0; Left > 0 && Try < 40; ++Try)
    {
        FCone Cone;
        Cone.Radius = Rng.FRandRange(1600.f, 3200.f);
        Cone.Height = Cone.Radius * Rng.FRandRange(0.3f, 0.45f);
        Cone.CraterRadius = Cone.Radius * 0.2;
        Cone.CraterDepth = Cone.Height * 0.25;
        Cone.Centre = Min + FVector2D(Rng.FRandRange(4500.f, Size - 4500.f), Rng.FRandRange(4500.f, Size - 4500.f));
        const bool bClear = !Cones.ContainsByPredicate([&Cone](const FCone& Other) {
            return FVector2D::Distance(Cone.Centre, Other.Centre) < Cone.Radius + Other.Radius * 0.9;
        });
        if (bClear && FVector2D::Distance(Cone.Centre, GatePad) > Cone.Radius + GatePadRadius + 1500.0)
        {
            Cones.Add(Cone);
            --Left;
        }
    }

    AddRanges(Rng);
    if (Ranges.IsEmpty())
    {
        return false;
    }

    // The camp: a walk from the gate, off the cones and the mountains.
    bool bCamp = false;
    for (int32 Try = 0; Try < 200 && !bCamp; ++Try)
    {
        const double Angle = FMath::DegreesToRadians(Rng.FRandRange(-75.f, 75.f));
        const FVector2D At = GatePad + FVector2D(FMath::Cos(Angle), FMath::Sin(Angle)) * Rng.FRandRange(6000.f, 13000.f);
        bCamp = EdgeDistance(At) > RimWidth + CampRadius * 2.0 && !Cones.ContainsByPredicate([&At](const FCone& Cone) {
            return FVector2D::Distance(At, Cone.Centre) < Cone.Radius * 0.9 + CampRadius;
        }) && !Ranges.ContainsByPredicate([&At](const FRange& Range) {
            return SegmentDistance(At, Range.A, Range.B) < Range.Width * 0.9 + CampRadius;
        });
        Camp = FVector(At, 0.0);
    }
    if (!bCamp)
    {
        return false;
    }
    Camp.Z = BaseHeight(FVector2D(Camp));
    CampYaw = Rng.FRandRange(0.f, 360.f);

    // The crater's lake, then rivers down the flanks, spread round it.
    Lakes.Add({Volcano.Centre, Volcano.CraterRadius * 0.7,
               BaseHeight(Volcano.Centre + FVector2D(Volcano.CraterRadius, 0.0)) - Volcano.CraterDepth * 0.6});
    const int32 Count = Rng.RandRange(2, 6);
    const double Turn = Rng.FRandRange(0.f, 2.f * PI);
    for (int32 River = 0; River < Count; ++River)
    {
        AddRiver(Rng, Turn + 2.0 * PI * (River + Rng.FRandRange(-0.25f, 0.25f)) / Count);
    }

    if (Rivers.Num() < 2)
    {
        return false;
    }

    ShapeGround();
    for (const FRange& Range : Ranges)
    {
        AddPass(Rng, Range);
    }
    if (Ravines.IsEmpty())
    {
        return false;
    }
    for (int32 Left = Rng.RandRange(1, 3), Try = 0; Left > 0 && Try < 60; ++Try)
    {
        Left -= AddRavine(Rng);
    }
    CutRavines();
    FindReachable();
    int32 Open = 0;
    for (const bool bReached : Reachable)
    {
        Open += bReached;
    }
    if (!IsReachable(FVector2D(Camp)) || Open < Reachable.Num() * 0.35 ||
        !Ravines.ContainsByPredicate([this](const FRavine& Each) { return Each.bPass && IsReachable(Each.Points[Each.Middle()]); }))
    {
        return false;
    }
    PlaceLoot(Rng);
    PlaceProps(Rng);
    return Loot.Num() >= 5;
}

double FNexusCinderLayout::BaseHeight(const FVector2D& P) const
{
    const FVector2D N = P + NoiseOffset;
    // Broad swells, ridged badlands in patches, dunes across the wind between them, and mesas.
    double Height = Swell * Fbm(N, 9000.0, 3);
    const double Badlands = Smooth(-0.1, 0.35, Fbm(N + FVector2D(5100.0, 800.0), 11000.0, 2));
    Height += Badlands * Ruggedness * FMath::Square(1.0 - FMath::Abs(Fbm(N - FVector2D(2300.0, 7700.0), 3800.0, 3)));
    Height += (1.0 - Badlands) * DuneHeight * (0.4 + 0.6 * Smooth(-0.3, 0.3, Fbm(N + FVector2D(900.0, 4100.0), 7000.0, 2))) *
              FMath::Sin((FVector2D::DotProduct(P, Wind) + 1500.0 * Fbm(N, 4000.0, 2)) / DuneLength);
    Height += MesaHeight * Smooth(0.13, 0.21, Fbm(N + FVector2D(12700.0, -3300.0), 5200.0, 2)) *
              (1.0 + 0.3 * Smooth(0.27, 0.33, Fbm(N + FVector2D(12700.0, -3300.0), 5200.0, 2)));

    for (const FRange& Range : Ranges)
    {
        // The line bends and the foot is ragged: the noise moves where P seems to be.
        const FVector2D Bent = P + FVector2D(Fbm(N, 5200.0, 2), Fbm(N + FVector2D(-8800.0, 6100.0), 5200.0, 2)) * 1700.0;
        const double Out = SegmentDistance(Bent, Range.A, Range.B) / Range.Width;
        if (Out < 1.0)
        {
            // Sharp crests with spurs running down from them.
            const double Up = FMath::Pow(1.0 - Out, 1.2);
            const double Crest = 1.0 - FMath::Min(1.0, 2.6 * FMath::Abs(Fbm(N + FVector2D(3700.0, 9200.0), 3000.0, 4)));
            Height = FMath::Lerp(Height, Height * 0.4, Up) + Range.Height * Up * (0.68 + 0.45 * Crest);
        }
    }

    for (const FCone& Cone : Cones)
    {
        const FVector2D Out = P - Cone.Centre;
        const double Distance = Out.Size();
        if (Distance >= Cone.Radius)
        {
            continue;
        }
        // Steeper towards the top, with gullies washed down the flanks.
        const double Up = FMath::Pow(1.0 - Distance / Cone.Radius, 1.45);
        const double Flank = FMath::Sin(PI * FMath::Clamp(Distance / Cone.Radius, 0.0, 1.0));
        const double Gully = Fbm(Out.GetSafeNormal() * 2.6 + Cone.Centre * 0.001, 1.0, 2);
        double Shape = Cone.Height * (Up + 0.10 * Flank * Gully);
        // Cut off at the crater's lip, then a bowl.
        const double Lip = Cone.Height * FMath::Pow(1.0 - Cone.CraterRadius / Cone.Radius, 1.45);
        if (Distance < Cone.CraterRadius)
        {
            Shape = Lip - Cone.CraterDepth * (1.0 - Smooth(0.35, 1.0, Distance / Cone.CraterRadius));
        }
        Height = FMath::Lerp(Height, Height * 0.25, Up) + Shape;
    }

    // Flat at zero round the gate.
    Height *= Smooth(GatePadRadius, GatePadRadius + 2600.0, FVector2D::Distance(P, GatePad));

    const double Edge = EdgeDistance(P);
    if (Edge < RimWidth)
    {
        const double Up = Smooth(0.0, 1.0, 1.0 - Edge / RimWidth);
        Height += Up * (2600.0 + 900.0 * Fbm(N, 1500.0, 3));
    }
    return Height;
}

void FNexusCinderLayout::AddRiver(FRandomStream& Rng, double Angle)
{
    const FCone& Volcano = Cones[0];
    FRiver River;
    FVector2D Heading(FMath::Cos(Angle), FMath::Sin(Angle));
    FVector2D At = Volcano.Centre + Heading * (Volcano.CraterRadius * 1.15);
    double Level = BaseHeight(At) - 40.0;
    const double Wide = Rng.FRandRange(230.f, 380.f);
    const double Length = Rng.FRandRange(16000.f, 30000.f);
    const double FordEvery = Rng.FRandRange(3200.f, 4600.f);
    const double WanderPhase = Rng.FRandRange(0.f, 1000.f);
    const double PondRadius = Rng.FRandRange(700.f, 1300.f);
    int32 Joined = INDEX_NONE, JoinedAt = INDEX_NONE;

    for (double Along = 0.0; Along < Length; Along += RiverStep)
    {
        River.Points.Add(At);
        Level = FMath::Min(Level, BaseHeight(At) - 40.0);
        River.Level.Add(Level);
        River.HalfWidth.Add(Wide * (0.6 + 0.4 * Smooth(0.0, 6000.0, Along)) * (1.0 + 0.25 * FMath::PerlinNoise1D(WanderPhase + Along / 1700.0)));
        // Crossings, once it is off the steep flanks.
        const double FromFord = FMath::Abs(FMath::Fmod(Along, FordEvery) - FordEvery * 0.5);
        const bool bOffVolcano = FVector2D::Distance(At, Volcano.Centre) > Volcano.Radius * 0.6;
        River.Ford.Add(bOffVolcano ? 1.0 - Smooth(350.0, 800.0, FromFord) : 0.0);

        for (int32 Other = 0; Other < Rivers.Num() && Joined == INDEX_NONE && Along > 3000.0; ++Other)
        {
            for (int32 Point = 0; Point < Rivers[Other].Points.Num(); ++Point)
            {
                if (FVector2D::Distance(At, Rivers[Other].Points[Point]) < 1500.0)
                {
                    Joined = Other;
                    JoinedAt = Point;
                    break;
                }
            }
        }
        if (Joined != INDEX_NONE)
        {
            break;
        }

        // Downhill, wandering, and round the gate, the camp and the edge.
        const double E = 300.0;
        const FVector2D Downhill(BaseHeight(At - FVector2D(E, 0)) - BaseHeight(At + FVector2D(E, 0)),
                                 BaseHeight(At - FVector2D(0, E)) - BaseHeight(At + FVector2D(0, E)));
        FVector2D Want = Heading + Downhill / (2.0 * E) * 0.9;
        Want = Want.GetRotated(35.0 * FMath::PerlinNoise1D(WanderPhase + Along / 2600.0));
        auto Avoid = [&At, &Want](const FVector2D& From, double Within) {
            const FVector2D Away = At - From;
            const double Close = 1.0 - Away.Size() / Within;
            if (Close > 0.0)
            {
                Want += Away.GetSafeNormal() * Close * 5.0;
            }
        };
        Avoid(GatePad, GatePadRadius + 4500.0);
        Avoid(FVector2D(Camp), CampRadius + 3000.0);
        Heading = (Heading + Want.GetSafeNormal() * 0.55).GetSafeNormal();
        const FVector2D Next = At + Heading * RiverStep;
        if (EdgeDistance(Next) < LavaMargin || FVector2D::Distance(Next, GatePad) < GatePadRadius + 2600.0 ||
            FVector2D::Distance(Next, FVector2D(Camp)) < CampRadius + 1300.0 ||
            // No canyons through mountains: it pools at their foot.
            BaseHeight(Next) > Level + 1300.0 || Ranges.ContainsByPredicate([&Next](const FRange& Range) {
                return SegmentDistance(Next, Range.A, Range.B) < Range.Width * 0.85;
            }))
        {
            break;
        }
        At = Next;
    }
    if (River.Points.Num() < 12)
    {
        return;
    }

    if (Joined != INDEX_NONE)
    {
        // Run into the other river, held up to its surface if this one had sunk below it.
        const FRiver& Into = Rivers[Joined];
        const double Meets = Into.Level[JoinedAt];
        for (double& Each : River.Level)
        {
            Each = FMath::Max(Each, Meets);
        }
        River.Points.Add(Into.Points[JoinedAt]);
        River.Level.Add(Meets);
        const double LastWidth = River.HalfWidth.Last();
        River.HalfWidth.Add(LastWidth);
        River.Ford.Last() = 0.0;
        River.Ford.Add(0.0);
    }
    else
    {
        // It ends in a lake, as big as there is room for.
        const FVector2D End = River.Points.Last();
        const double Room = FMath::Min(FVector2D::Distance(End, FVector2D(Camp)) - CampRadius - 600.0,
                                       FVector2D::Distance(End, GatePad) - GatePadRadius - 1200.0);
        River.Ford.Last() = 0.0;
        Lakes.Add({End, FMath::Clamp(FMath::Min(PondRadius, Room), 400.0, 1300.0), River.Level.Last()});
    }
    Rivers.Add(MoveTemp(River));
}

void FNexusCinderLayout::ShapeGround()
{
    const int32 Side = Cells + 1;
    Heights.SetNumUninitialized(Side * Side);
    Heat.SetNumUninitialized(Side * Side);
    LavaTop.SetNumUninitialized(Side * Side);

    ParallelFor(Side, [this, Side](int32 Y) {
        for (int32 X = 0; X < Side; ++X)
        {
            const FVector2D P = PointAt(X, Y);
            double Height = BaseHeight(P);
            double Near = TNumericLimits<double>::Max(); // to the closest lava's edge
            double Top = -MAX_flt;

            Height = FMath::Lerp(Camp.Z, Height, Smooth(CampRadius, CampRadius + 1200.0, FVector2D::Distance(P, FVector2D(Camp))));

            for (const FRiver& River : Rivers)
            {
                double Best = TNumericLimits<double>::Max();
                int32 Segment = 0;
                double Along = 0.0;
                for (int32 I = 0; I + 1 < River.Points.Num(); ++I)
                {
                    const FVector2D A = River.Points[I], AB = River.Points[I + 1] - A;
                    const double T = FMath::Clamp(FVector2D::DotProduct(P - A, AB) / FMath::Max(AB.SizeSquared(), 1.0), 0.0, 1.0);
                    const double D = (P - A - AB * T).SizeSquared();
                    if (D < Best)
                    {
                        Best = D;
                        Segment = I;
                        Along = T;
                    }
                }
                Best = FMath::Sqrt(Best);
                const double Level = FMath::Lerp(River.Level[Segment], River.Level[Segment + 1], Along);
                const double Half = FMath::Lerp(River.HalfWidth[Segment], River.HalfWidth[Segment + 1], Along);
                const double Ford = FMath::Lerp(River.Ford[Segment], River.Ford[Segment + 1], Along);
                // Where two meet, the deeper bed wins.
                const double Shaped = Bank(Best, Half, Level, Ford, Height);
                Height = Top > -MAX_flt ? FMath::Min(Height, Shaped) : Shaped;
                Near = FMath::Min(Near, Best - Half + 250.0 * Ford);
                if (Best < Half + 60.0)
                {
                    Top = FMath::Max(Top, Level);
                }
            }
            for (const FLake& Lake : Lakes)
            {
                const double D = FVector2D::Distance(P, Lake.Centre);
                const double Shaped = Bank(D, Lake.Radius, Lake.Level, 0.0, Height);
                Height = Top > -MAX_flt ? FMath::Min(Height, Shaped) : Shaped;
                Near = FMath::Min(Near, D - Lake.Radius);
                if (D < Lake.Radius + 60.0)
                {
                    Top = FMath::Max(Top, Lake.Level);
                }
            }

            // Whatever a bank reached into, these stay level: things stand on them.
            Height = FMath::Lerp(Camp.Z, Height, Smooth(CampRadius, CampRadius + 600.0, FVector2D::Distance(P, FVector2D(Camp))));
            Height *= Smooth(GatePadRadius, GatePadRadius + 600.0, FVector2D::Distance(P, GatePad));

            const int32 I = Index(X, Y);
            Heights[I] = Height;
            Heat[I] = FMath::Exp(-FMath::Max(Near, 0.0) / 420.0);
            LavaTop[I] = Top;
        }
    });
    Surface = Heights;
}

void FNexusCinderLayout::AddRanges(FRandomStream& Rng)
{
    const FCone& Volcano = Cones[0];
    for (int32 Left = Rng.RandRange(1, 3), Try = 0; Left > 0 && Try < 120; ++Try)
    {
        FRange Range;
        Range.Width = Rng.FRandRange(3600.f, 5400.f);
        Range.Height = Range.Width * Rng.FRandRange(0.72f, 1.f);
        const FVector2D Along = FVector2D(1.0, 0.0).GetRotated(Rng.FRandRange(0.f, 180.f)) * Rng.FRandRange(3000.f, 8000.f);
        const FVector2D Centre = Min + FVector2D(Rng.FRandRange(6500.f, Size - 6500.f), Rng.FRandRange(6500.f, Size - 6500.f));
        Range.A = Centre - Along;
        Range.B = Centre + Along;
        if (FMath::Min(EdgeDistance(Range.A), EdgeDistance(Range.B)) < 1500.0 ||
            SegmentDistance(Volcano.Centre, Range.A, Range.B) < Volcano.Radius * 0.75 + Range.Width * 0.8 ||
            SegmentDistance(GatePad, Range.A, Range.B) < GatePadRadius + Range.Width + 1500.0 ||
            Ranges.ContainsByPredicate([&](const FRange& Other) {
                return FVector2D::Distance(Centre, (Other.A + Other.B) * 0.5) < Range.Width + Other.Width + 1500.0;
            }))
        {
            continue;
        }
        // Small cones it would bury make way.
        for (int32 Cone = Cones.Num() - 1; Cone > 0; --Cone)
        {
            if (SegmentDistance(Cones[Cone].Centre, Range.A, Range.B) < Range.Width * 0.8 + Cones[Cone].Radius * 0.6)
            {
                Cones.RemoveAt(Cone);
            }
        }
        Ranges.Add(Range);
        --Left;
    }
}

bool FNexusCinderLayout::IsClear(const TArray<FVector2D>& Points, double HalfWidth) const
{
    const double Wide = HalfWidth + WallWidth;
    for (const FVector2D& P : Points)
    {
        if (EdgeDistance(P) < RimWidth + Wide || FVector2D::Distance(P, GatePad) < GatePadRadius + Wide + 1200.0 ||
            FVector2D::Distance(P, FVector2D(Camp)) < CampRadius + Wide + 800.0)
        {
            return false;
        }
        for (const FCone& Cone : Cones)
        {
            if (FVector2D::Distance(P, Cone.Centre) < Cone.Radius * 0.7 + Wide)
            {
                return false;
            }
        }
        for (const FLake& Lake : Lakes)
        {
            if (FVector2D::Distance(P, Lake.Centre) < Lake.Radius + Wide + 700.0)
            {
                return false;
            }
        }
        for (const FRiver& River : Rivers)
        {
            for (int32 I = 0; I < River.Points.Num(); ++I)
            {
                if (FVector2D::Distance(P, River.Points[I]) < River.HalfWidth[I] + Wide + 800.0)
                {
                    return false;
                }
            }
        }
        for (const FRavine& Other : Ravines)
        {
            for (int32 I = 0; I < Other.Points.Num(); I += 2)
            {
                if (FVector2D::Distance(P, Other.Points[I]) < Other.HalfWidth[I] + WallWidth + Wide + 700.0)
                {
                    return false;
                }
            }
        }
    }
    return true;
}

void FNexusCinderLayout::SetFloor(FRavine& Ravine, const TArray<double>& Want) const
{
    const int32 Last = Ravine.Points.Num() - 1;
    const double Step = RavineStep * RavineSlope;
    const double First = SurfaceAt(Ravine.Points[0]), End = SurfaceAt(Ravine.Points[Last]);
    TArray<double>& Level = Ravine.Level;
    Level.SetNum(Last + 1);
    for (int32 I = 0; I <= Last; ++I)
    {
        // Ramps down from both ends.
        Level[I] = FMath::Min(SurfaceAt(Ravine.Points[I]), FMath::Max3(Want[I], First - Step * I, End - Step * (Last - I)));
    }
    for (int32 I = 1; I <= Last; ++I)
    {
        Level[I] = FMath::Min(Level[I], Level[I - 1] + Step);
    }
    for (int32 I = Last - 1; I >= 0; --I)
    {
        Level[I] = FMath::Min(Level[I], Level[I + 1] + Step);
    }
}

double FNexusCinderLayout::RockOver(const FRavine& Ravine, int32 I) const
{
    const FVector2D Way = (Ravine.Points[FMath::Min(I + 1, Ravine.Points.Num() - 1)] - Ravine.Points[FMath::Max(I - 1, 0)]).GetSafeNormal();
    const FVector2D Side = FVector2D(-Way.Y, Way.X) * Ravine.HalfWidth[I];
    double Lowest = TNumericLimits<double>::Max();
    for (const double Across : {-1.0, -0.5, 0.0, 0.5, 1.0})
    {
        Lowest = FMath::Min(Lowest, SurfaceAt(Ravine.Points[I] + Side * Across));
    }
    return Lowest;
}

bool FNexusCinderLayout::AddPass(FRandomStream& Rng, const FRange& Range)
{
    const FVector2D Spine = (Range.B - Range.A).GetSafeNormal();
    for (int32 Try = 0; Try < 60; ++Try)
    {
        FRavine Pass;
        Pass.bPass = true;
        const FVector2D Centre = FMath::Lerp(Range.A, Range.B, double(Rng.FRandRange(0.1f, 0.9f)));
        const FVector2D Way = FVector2D(-Spine.Y, Spine.X).GetRotated(Rng.FRandRange(-30.f, 30.f));
        const FVector2D Side(-Way.Y, Way.X);
        const double Reach = Range.Width * Rng.FRandRange(0.95f, 1.15f) + 700.0;
        const double Narrow = Rng.FRandRange(390.f, 480.f), Chamber = Rng.FRandRange(450.f, 850.f);
        const double Sway = Rng.FRandRange(700.f, 1500.f), Phase = Rng.FRandRange(0.f, 1000.f);
        const int32 Half = FMath::CeilToInt32(Reach / RavineStep);
        for (int32 I = -Half; I <= Half; ++I)
        {
            const double Out = double(I) / Half;
            const double Turn = Sway * (1.0 - Out * Out) * 2.0 * FMath::PerlinNoise1D(Phase + I * RavineStep / 4600.0);
            Pass.Points.Add(Centre + Way * (I * RavineStep) + Side * Turn);
            // It opens into a hall in the middle.
            Pass.HalfWidth.Add(Narrow + Chamber * FMath::Exp(-FMath::Square(I * RavineStep / 1100.0)));
        }
        if (!IsClear(Pass.Points, Narrow))
        {
            continue;
        }
        const int32 Last = Pass.Points.Num() - 1;
        const double From = SurfaceAt(Pass.Points[0]), To = SurfaceAt(Pass.Points[Last]);
        TArray<double> Want;
        for (int32 I = 0; I <= Last; ++I)
        {
            Want.Add(FMath::Lerp(From, To, double(I) / Last) - 250.0 * FMath::Sin(PI * I / Last));
        }
        SetFloor(Pass, Want);

        int32 Longest = 0;
        for (int32 I = 0, Run = 0; I <= Last; ++I)
        {
            Pass.Headroom.Add(330.0 + 0.6 * Pass.HalfWidth[I]);
            Pass.Roofed.Add(RockOver(Pass, I) > Pass.Level[I] + Pass.Headroom[I] + RoofThickness);
            Run = Pass.Roofed[I] ? Run + 1 : 0;
            Longest = FMath::Max(Longest, Run);
        }
        // Under rock in the middle, and for 24 m on end.
        if (Longest >= 12 && Pass.Roofed[Pass.Middle()])
        {
            Ravines.Add(MoveTemp(Pass));
            return true;
        }
    }
    return false;
}

bool FNexusCinderLayout::AddRavine(FRandomStream& Rng)
{
    FRavine Ravine;
    FVector2D At = Min + FVector2D(Rng.FRandRange(3000.f, Size - 3000.f), Rng.FRandRange(3000.f, Size - 3000.f));
    const double Course = Rng.FRandRange(0.f, 360.f), Phase = Rng.FRandRange(0.f, 1000.f);
    const double Wide = Rng.FRandRange(400.f, 680.f), Depth = Rng.FRandRange(1000.f, 2100.f);
    const int32 Count = FMath::RoundToInt32(Rng.FRandRange(8500.f, 16000.f) / RavineStep);
    for (int32 I = 0; I < Count; ++I)
    {
        Ravine.Points.Add(At);
        Ravine.HalfWidth.Add(Wide * (1.0 + 0.3 * FMath::PerlinNoise1D(Phase + 50.0 + I * RavineStep / 1300.0)));
        At += FVector2D(1.0, 0.0).GetRotated(Course + 110.0 * FMath::PerlinNoise1D(Phase + I * RavineStep / 4200.0)) * RavineStep;
    }
    if (!IsClear(Ravine.Points, Wide))
    {
        return false;
    }

    TArray<double> Want;
    for (int32 I = 0; I < Count; ++I)
    {
        // Follows the lie of the land, not each dune.
        double Sum = 0.0;
        int32 Samples = 0;
        for (int32 Near = FMath::Max(0, I - 8); Near <= FMath::Min(Count - 1, I + 8); Near += 2, ++Samples)
        {
            Sum += SurfaceAt(Ravine.Points[Near]);
        }
        Want.Add(Sum / Samples - Depth);
    }
    SetFloor(Ravine, Want);

    int32 Deep = 0;
    for (int32 I = 0; I < Count; ++I)
    {
        const double Under = RockOver(Ravine, I) - Ravine.Level[I];
        Deep += Under > 700.0;
        Ravine.Headroom.Add(FMath::Clamp(Under - RoofThickness - 40.0, 0.0, 1500.0));
        Ravine.Roofed.Add(false);
    }
    if (Deep < Count * 0.4)
    {
        return false;
    }
    // Rock bridges, where it is deep enough to walk under them.
    for (int32 Bridge = Rng.RandRange(1, 3); Bridge > 0; --Bridge)
    {
        const int32 First = Rng.RandRange(Count / 4, Count * 3 / 4), Long = Rng.RandRange(3, 6);
        bool bFits = true;
        for (int32 I = First - 3; I <= First + Long + 3; ++I)
        {
            bFits &= Ravine.Headroom.IsValidIndex(I) && Ravine.Headroom[I] > 420.0 && !Ravine.Roofed[I];
        }
        for (int32 I = First; bFits && I < First + Long; ++I)
        {
            Ravine.Roofed[I] = true;
        }
    }
    Ravines.Add(MoveTemp(Ravine));
    return true;
}

void FNexusCinderLayout::CutRavines()
{
    const int32 Side = Cells + 1;
    Cut.Init(false, Heights.Num());
    for (const FRavine& Ravine : Ravines)
    {
        FBox2D Bounds(Ravine.Points);
        Bounds = Bounds.ExpandBy(FMath::Max(Ravine.HalfWidth) + WallWidth + 200.0);
        for (int32 I = 0; I < Heights.Num(); ++I)
        {
            const FVector2D P = PointAt(I % Side, I / Side);
            if (!Bounds.IsInside(P))
            {
                continue;
            }
            double Best = TNumericLimits<double>::Max(), Along = 0.0;
            int32 Segment = 0;
            for (int32 S = 0; S + 1 < Ravine.Points.Num(); ++S)
            {
                const FVector2D A = Ravine.Points[S], AB = Ravine.Points[S + 1] - A;
                const double T = FMath::Clamp(FVector2D::DotProduct(P - A, AB) / FMath::Max(AB.SizeSquared(), 1.0), 0.0, 1.0);
                const double D = (P - A - AB * T).SizeSquared();
                if (D < Best)
                {
                    Best = D;
                    Segment = S;
                    Along = T;
                }
            }
            Best = FMath::Sqrt(Best);
            const double Half = FMath::Lerp(Ravine.HalfWidth[Segment], Ravine.HalfWidth[Segment + 1], Along);
            const double Level = FMath::Lerp(Ravine.Level[Segment], Ravine.Level[Segment + 1], Along);
            if (Best > Half + WallWidth || Heights[I] <= Level)
            {
                continue;
            }
            Heights[I] = FMath::Lerp(Level, double(Heights[I]), Smooth(Half, Half + WallWidth, Best));
            Cut[I] = true;
            // Embers glow in the cracks along the foot of the walls, most of all in a cavern.
            const double Warm = Ravine.Roofed[Segment] && Ravine.bPass ? 0.3 : 0.0;
            Heat[I] = FMath::Max(Heat[I], float(Warm + 0.5 * Smooth(Half - 380.0, Half, Best)) * (1.f - 0.6f * float(Smooth(Half, Half + WallWidth, Best))));
        }
    }
}

void FNexusCinderLayout::FindReachable()
{
    Reachable.Init(false, Heights.Num());
    TArray<int32> Open{NearestIndex(GatePad)};
    Reachable[Open[0]] = true;
    while (!Open.IsEmpty())
    {
        const int32 From = Open.Pop(EAllowShrinking::No);
        const int32 X = From % (Cells + 1), Y = From / (Cells + 1);
        for (const FIntPoint Step : {FIntPoint(1, 0), FIntPoint(-1, 0), FIntPoint(0, 1), FIntPoint(0, -1)})
        {
            const int32 NX = X + Step.X, NY = Y + Step.Y;
            if (NX < 2 || NY < 2 || NX > Cells - 2 || NY > Cells - 2)
            {
                continue;
            }
            const int32 To = Index(NX, NY);
            // The ground's own steepness at To, not only along this step.
            const double SlopeX = (Heights[Index(NX + 1, NY)] - Heights[Index(NX - 1, NY)]) / (2.0 * CellSize);
            const double SlopeY = (Heights[Index(NX, NY + 1)] - Heights[Index(NX, NY - 1)]) / (2.0 * CellSize);
            if (!Reachable[To] && LavaTop[To] < Heights[To] && FMath::Square(SlopeX) + FMath::Square(SlopeY) < MaxSlope * MaxSlope &&
                FMath::Abs(Heights[To] - Heights[From]) < MaxSlope * CellSize)
            {
                Reachable[To] = true;
                Open.Add(To);
            }
        }
    }
}

void FNexusCinderLayout::PlaceLoot(FRandomStream& Rng)
{
    // One at the top of what can be climbed on the volcano, the rest anywhere, well apart.
    const FCone& Volcano = Cones[0];
    int32 Highest = INDEX_NONE;
    for (int32 I = 0; I < Heights.Num(); ++I)
    {
        const FVector2D P = PointAt(I % (Cells + 1), I / (Cells + 1));
        if (Reachable[I] && FVector2D::Distance(P, Volcano.Centre) < Volcano.Radius && (Highest == INDEX_NONE || Heights[I] > Heights[Highest]))
        {
            Highest = I;
        }
    }
    if (Highest != INDEX_NONE)
    {
        Loot.Add(OnGround(PointAt(Highest % (Cells + 1), Highest / (Cells + 1))));
    }
    // Something in every cavern's hall and at the bottom of every ravine.
    for (const FRavine& Ravine : Ravines)
    {
        const FVector2D P = Ravine.Points[Ravine.Middle()];
        if (IsReachable(P) && !IsLava(P))
        {
            Loot.Add(OnGround(P));
        }
    }
    const int32 Wanted = Loot.Num() + Rng.RandRange(5, 8);
    for (int32 Try = 0; Try < 600 && Loot.Num() < Wanted; ++Try)
    {
        const FVector2D P = PointAt(Rng.RandRange(8, Cells - 8), Rng.RandRange(8, Cells - 8));
        if (IsReachable(P) && FVector2D::Distance(P, GatePad) > GatePadRadius + 1500.0 &&
            FVector2D::Distance(P, FVector2D(Camp)) > CampRadius + 500.0 &&
            !Loot.ContainsByPredicate([&P](const FVector& Other) { return FVector2D::Distance(P, FVector2D(Other)) < 4500.0; }))
        {
            Loot.Add(OnGround(P));
        }
    }
}

void FNexusCinderLayout::PlaceProps(FRandomStream& Rng)
{
    auto Scatter = [this, &Rng](TArray<FProp>& Out, int32 Count, double Clear, double MinSize, double MaxSize, double MinHeat, bool bInRavines) {
        for (int32 Try = 0; Try < Count * 12 && Out.Num() < Count; ++Try)
        {
            const FVector2D P = Min + FVector2D(Rng.FRandRange(1500.f, Size - 1500.f), Rng.FRandRange(1500.f, Size - 1500.f));
            const double Hot = Heat[NearestIndex(P)];
            // Clear of the gate, the camp, the loot, the lava and its crossings.
            if (IsLava(P) || (!bInRavines && IsCut(P)) || Hot > 0.75 || Hot < MinHeat || FVector2D::Distance(P, GatePad) < GatePadRadius + Clear ||
                FVector2D::Distance(P, FVector2D(Camp)) < CampRadius + Clear ||
                Loot.ContainsByPredicate([&P, Clear](const FVector& Spot) { return FVector2D::Distance(P, FVector2D(Spot)) < Clear + 150.0; }))
            {
                continue;
            }
            // Many small, few large.
            const double Big = FMath::Pow(Rng.FRand(), 2.5f);
            Out.Add({OnGround(P), FMath::Lerp(MinSize, MaxSize, Big), Rng.FRandRange(0.f, 360.f)});
        }
    };
    Scatter(Columns, Rng.RandRange(12, 22), 600.0, 260.0, 620.0, 0.0, false);
    Scatter(Boulders, Rng.RandRange(110, 190), 200.0, 45.0, 330.0, 0.0, false);
    Scatter(Spikes, Rng.RandRange(30, 70), 250.0, 120.0, 520.0, 0.12, true);
}

int32 FNexusCinderLayout::NearestIndex(const FVector2D& P) const
{
    const FVector2D In = (P - Min) / CellSize;
    return Index(FMath::Clamp(FMath::RoundToInt32(In.X), 0, Cells), FMath::Clamp(FMath::RoundToInt32(In.Y), 0, Cells));
}

double FNexusCinderLayout::HeightIn(const TArray<float>& Grid, const FVector2D& P)
{
    if (Grid.IsEmpty())
    {
        return 0.0;
    }
    const FVector2D In = (P - Min) / CellSize;
    const double X = FMath::Clamp(In.X, 0.0, Cells - 0.001), Y = FMath::Clamp(In.Y, 0.0, Cells - 0.001);
    const int32 IX = FMath::FloorToInt32(X), IY = FMath::FloorToInt32(Y);
    const double FX = X - IX, FY = Y - IY;
    // The same two triangles the mesh has.
    const double A = Grid[Index(IX, IY)], B = Grid[Index(IX + 1, IY)], C = Grid[Index(IX, IY + 1)], D = Grid[Index(IX + 1, IY + 1)];
    return FX + FY <= 1.0 ? A + (B - A) * FX + (C - A) * FY : D + (C - D) * (1.0 - FX) + (B - D) * (1.0 - FY);
}

bool FNexusCinderLayout::IsLava(const FVector2D& P) const
{
    return !LavaTop.IsEmpty() && LavaTop[NearestIndex(P)] > GroundAt(P);
}

bool FNexusCinderLayout::IsInLava(const FVector& Feet) const
{
    // The surface is level across the flow, so the nearest grid point's will do.
    return !LavaTop.IsEmpty() && Feet.Z < LavaTop[NearestIndex(FVector2D(Feet))];
}

bool FNexusCinderLayout::IsCut(const FVector2D& P) const
{
    return !Cut.IsEmpty() && Cut[NearestIndex(P)];
}

bool FNexusCinderLayout::IsReachable(const FVector2D& P) const
{
    return !Reachable.IsEmpty() && Reachable[NearestIndex(P)];
}
