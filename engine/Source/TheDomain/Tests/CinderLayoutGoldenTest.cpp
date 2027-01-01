// The realm server builds Cinderreach's land with a Rust port of
// FNexusCinderLayout (core/nexus_worldgen/src/cinder.rs, ADR-039), so NPCs
// stand on the ground the player sees. This test pins the two together: it
// generates a few seeds and checks them against
// core/nexus_worldgen/tests/data/cinder_golden.json, which the Rust side
// checks its port against too (core/nexus_worldgen/tests/cinder_golden.rs).
// When the file is missing, or -CinderGoldenWrite is on the command line,
// it writes the file instead (after a deliberate change to the layout).
//
// Run headless:
//   UnrealEditor-Cmd.exe TheDomain.uproject -ExecCmds="Automation RunTests TheDomain.World.CinderLayoutGolden; Quit"
//       -unattended -nullrhi -nosplash

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "NexusCinderLayout.h"
#include "Tests/AutomationCommon.h"

namespace
{
/** Every this many grid points is written. Prime, so the samples spread over both axes. */
constexpr int32 HeightStride = 13;
/** A fixed moment, to pin the clock rule the client and server share. */
constexpr int64 ClockUnix = 1798761600;

FString Num(double Value)
{
    return FString::Printf(TEXT("%.17g"), Value);
}

FString Vec(std::initializer_list<double> Values)
{
    TArray<FString> Parts;
    for (const double Value : Values)
    {
        Parts.Add(Num(Value));
    }
    return TEXT("[") + FString::Join(Parts, TEXT(",")) + TEXT("]");
}

FString Props(const TArray<FNexusCinderLayout::FProp>& In)
{
    TArray<FString> Parts;
    for (const FNexusCinderLayout::FProp& Prop : In)
    {
        Parts.Add(Vec({Prop.Location.X, Prop.Location.Y, Prop.Location.Z, Prop.Size, Prop.Yaw}));
    }
    return TEXT("[") + FString::Join(Parts, TEXT(",")) + TEXT("]");
}

FString Dump(const FNexusCinderLayout& L)
{
    TArray<FString> Fields;
    Fields.Add(FString::Printf(TEXT("\"seed\":%d"), L.Seed));
    TArray<FString> Items;
    for (const FNexusCinderLayout::FCone& Cone : L.Cones)
    {
        Items.Add(Vec({Cone.Centre.X, Cone.Centre.Y, Cone.Radius, Cone.Height, Cone.CraterRadius, Cone.CraterDepth}));
    }
    Fields.Add(TEXT("\"cones\":[") + FString::Join(Items, TEXT(",")) + TEXT("]"));
    Items.Reset();
    for (const FNexusCinderLayout::FRange& Range : L.Ranges)
    {
        Items.Add(Vec({Range.A.X, Range.A.Y, Range.B.X, Range.B.Y, Range.Width, Range.Height}));
    }
    Fields.Add(TEXT("\"ranges\":[") + FString::Join(Items, TEXT(",")) + TEXT("]"));
    Fields.Add(TEXT("\"camp\":") + Vec({L.Camp.X, L.Camp.Y, L.Camp.Z, L.CampYaw}));
    Items.Reset();
    for (const FNexusCinderLayout::FRiver& River : L.Rivers)
    {
        Items.Add(FString::Printf(TEXT("%d"), River.Points.Num()));
    }
    Fields.Add(TEXT("\"river_points\":[") + FString::Join(Items, TEXT(",")) + TEXT("]"));
    Items.Reset();
    for (const FNexusCinderLayout::FLake& Lake : L.Lakes)
    {
        Items.Add(Vec({Lake.Centre.X, Lake.Centre.Y, Lake.Radius, Lake.Level}));
    }
    Fields.Add(TEXT("\"lakes\":[") + FString::Join(Items, TEXT(",")) + TEXT("]"));
    Items.Reset();
    for (const FNexusCinderLayout::FRavine& Ravine : L.Ravines)
    {
        int32 Roofed = 0;
        for (const bool bRoofed : Ravine.Roofed)
        {
            Roofed += bRoofed;
        }
        Items.Add(FString::Printf(TEXT("[%d,%d,%d]"), Ravine.Points.Num(), Ravine.bPass ? 1 : 0, Roofed));
    }
    Fields.Add(TEXT("\"ravines\":[") + FString::Join(Items, TEXT(",")) + TEXT("]"));
    Items.Reset();
    for (const FVector& Spot : L.Loot)
    {
        Items.Add(Vec({Spot.X, Spot.Y, Spot.Z}));
    }
    Fields.Add(TEXT("\"loot\":[") + FString::Join(Items, TEXT(",")) + TEXT("]"));
    Fields.Add(TEXT("\"columns\":") + Props(L.Columns));
    Fields.Add(TEXT("\"boulders\":") + Props(L.Boulders));
    Fields.Add(TEXT("\"spikes\":") + Props(L.Spikes));
    int32 Reached = 0, Cut = 0, Lava = 0;
    double Heat = 0.0;
    for (int32 I = 0; I < L.Heights.Num(); ++I)
    {
        Reached += L.Reachable[I];
        Cut += L.Cut[I];
        Lava += L.LavaTop[I] > -MAX_flt;
        Heat += L.Heat[I];
    }
    Fields.Add(FString::Printf(TEXT("\"reachable\":%d,\"cut\":%d,\"lava\":%d,\"heat_sum\":%s"), Reached, Cut, Lava, *Num(Heat)));
    Items.Reset();
    for (int32 I = 0; I < L.Heights.Num(); I += HeightStride)
    {
        Items.Add(Num(L.Heights[I]));
    }
    Fields.Add(FString::Printf(TEXT("\"height_stride\":%d,\"heights\":["), HeightStride) + FString::Join(Items, TEXT(",")) + TEXT("]"));
    return TEXT("{") + FString::Join(Fields, TEXT(",")) + TEXT("}");
}
} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCinderLayoutGoldenTest, "TheDomain.World.CinderLayoutGolden",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FCinderLayoutGoldenTest::RunTest(const FString& Parameters)
{
    // The same rule as ANexusCinderRealm::ChooseSeed, at a fixed time.
    const int64 Period = ClockUnix / 3600;
    const int32 ClockSeed = static_cast<int32>(HashCombineFast(GetTypeHash(Period), 0x43494E44u) & 0x7FFFFFFFu);

    TArray<FString> Layouts;
    for (const int32 Seed : {7, 42, 1234, 987654321, ClockSeed})
    {
        FNexusCinderLayout Layout;
        Layout.Generate(Seed);
        Layouts.Add(Dump(Layout));
    }
    const FString Json = FString::Printf(TEXT("{\"clock_unix\":%lld,\"clock_seed\":%d,\"layouts\":[\n"), ClockUnix, ClockSeed) +
                         FString::Join(Layouts, TEXT(",\n")) + TEXT("\n]}\n");

    const FString Path = FPaths::ConvertRelativePathToFull(
        FPaths::Combine(FPaths::ProjectDir(), TEXT(".."), TEXT("core/nexus_worldgen/tests/data/cinder_golden.json")));
    FString Existing;
    if (FParse::Param(FCommandLine::Get(), TEXT("CinderGoldenWrite")) || !FFileHelper::LoadFileToString(Existing, *Path))
    {
        TestTrue(TEXT("golden file written"), FFileHelper::SaveStringToFile(Json, *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM));
        AddInfo(FString::Printf(TEXT("Wrote %s"), *Path));
        return true;
    }
    Existing.ReplaceInline(TEXT("\r\n"), TEXT("\n"));
    TestTrue(TEXT("FNexusCinderLayout still gives what core/nexus_worldgen/tests/data/cinder_golden.json holds "
                  "(rerun with -CinderGoldenWrite after a deliberate change, and keep the Rust port in step)"),
             Existing == Json);
    return true;
}

#endif
