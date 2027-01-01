// Cinderreach's generated land. The layout half needs no level: many seeds
// must each give a different realm that is flat at the gate and can be
// crossed on foot. The realm half plays /Game/Maps/L_Cinderreach: the player
// lands on the ground at the gate, the camp and loot stand on the ground, an
// eruption throws lava that cools away, caverns have a roof, lava sets the
// player alight for a few seconds, one who runs out of health wakes at the
// gate, and coming back finds another land.
//
// Run headless:
//   UnrealEditor-Cmd.exe TheDomain.uproject -ExecCmds="Automation RunTests TheDomain.World.Cinder; Quit"
//       -unattended -nullrhi -nosplash

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Engine/DamageEvents.h"
#include "EngineUtils.h"
#include "NexusCinderLayout.h"
#include "NexusCinderRealm.h"
#include "NexusHUDComponent.h"
#include "NexusHealthComponent.h"
#include "NexusWorldItem.h"
#include "RealmTravelTestHelpers.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCinderLayoutTest, "TheDomain.World.CinderLayout",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FCinderLayoutTest::RunTest(const FString& Parameters)
{
    using FLayout = FNexusCinderLayout;
    TArray<FVector2D> Volcanoes;
    int32 Open = 0, OpenReached = 0;
    for (int32 Seed = 1; Seed <= 40; ++Seed)
    {
        FLayout Land;
        Land.Generate(Seed);
        const FString Name = FString::Printf(TEXT("seed %d: "), Seed);
        TestEqual(Name + TEXT("keeps its seed"), Land.Seed, Seed);

        double Highest = 0.0;
        for (double Angle = 0.0; Angle < 360.0; Angle += 15.0)
        {
            for (double Out = 0.0; Out <= FLayout::GatePadRadius - 200.0; Out += 200.0)
            {
                Highest = FMath::Max(Highest, FMath::Abs(Land.GroundAt(FLayout::GatePad + FVector2D(Out, 0.0).GetRotated(Angle))));
            }
        }
        TestTrue(FString::Printf(TEXT("%sflat at the gate (%.1f cm)"), *Name, Highest), Highest < 5.0);
        TestTrue(Name + TEXT("the camp can be walked to"), Land.IsReachable(FVector2D(Land.Camp)));
        TestTrue(Name + TEXT("the camp stands on its ground"), FMath::Abs(Land.GroundAt(FVector2D(Land.Camp)) - Land.Camp.Z) < 5.0);
        TestTrue(Name + TEXT("has rivers"), Land.Rivers.Num() >= 2);
        TestTrue(Name + TEXT("has loot"), Land.Loot.Num() >= 5);
        for (const FVector& Spot : Land.Loot)
        {
            TestTrue(Name + TEXT("loot can be walked to"), Land.IsReachable(FVector2D(Spot)) && !Land.IsLava(FVector2D(Spot)));
        }
        TestTrue(Name + TEXT("has mountains"), Land.Ranges.Num() >= 1);
        int32 Caverns = 0;
        for (const FLayout::FRavine& Ravine : Land.Ravines)
        {
            const FVector2D Middle = Ravine.Points[Ravine.Middle()];
            Caverns += Ravine.bPass && Ravine.Roofed[Ravine.Middle()] && Land.IsReachable(Middle);
            Open += !Ravine.bPass;
            OpenReached += !Ravine.bPass && Land.IsReachable(Middle);
            for (int32 I = 0; I < Ravine.Points.Num(); ++I)
            {
                if (Ravine.Roofed[I] && Land.SurfaceAt(Ravine.Points[I]) < Ravine.Level[I] + Ravine.Headroom[I] + 200.0)
                {
                    AddError(Name + TEXT("a roof with too little rock"));
                    break;
                }
            }
        }
        TestTrue(Name + TEXT("a cavern can be walked into"), Caverns >= 1);
        for (const FLayout::FRiver& River : Land.Rivers)
        {
            for (int32 I = 1; I < River.Level.Num(); ++I)
            {
                if (River.Level[I] > River.Level[I - 1] + 0.1)
                {
                    AddError(Name + TEXT("lava flows uphill"));
                    break;
                }
            }
        }
        for (const FVector2D& Other : Volcanoes)
        {
            TestTrue(Name + TEXT("differs from the other seeds"), FVector2D::Distance(Other, Land.Cones[0].Centre) > 1.0);
        }
        Volcanoes.Add(Land.Cones[0].Centre);
    }

    TestTrue(FString::Printf(TEXT("ravines (%d in 40 lands, %d can be walked)"), Open, OpenReached), Open >= 30 && OpenReached >= Open * 3 / 4);

    FLayout First, Again;
    First.Generate(12);
    Again.Generate(12);
    TestTrue(TEXT("a seed always gives the same land"), First.Heights == Again.Heights && First.Loot == Again.Loot);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCinderRealmTest, "TheDomain.World.CinderRealm",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FCinderRealmTest::RunTest(const FString& Parameters)
{
    using namespace RealmTravelTest;
    static const TCHAR* Map = TEXT("L_Cinderreach");
    auto Realm = []() -> ANexusCinderRealm* {
        TActorIterator<ANexusCinderRealm> It(PIEWorld());
        return It ? *It : nullptr;
    };
    TSharedRef<int32> FirstSeed = MakeShared<int32>(0);
    FAutomationTestBase* T = this;
    TArray<FStep> Steps;

    Steps.Add([T](int32 Frame) { return ArrivedIn(T, Map, Frame); });
    Steps.Add([T, Realm, FirstSeed](int32) {
        ANexusCinderRealm* Land = IsIn(Map) ? Realm() : nullptr;
        if (!T->TestNotNull(TEXT("the realm's land"), Land))
        {
            return true;
        }
        *FirstSeed = Land->GetBuiltSeed();
        const FNexusCinderLayout& Layout = Land->GetLayout();
        const FVector Feet = Character()->GetActorLocation();
        T->TestTrue(FString::Printf(TEXT("the player stands at the gate (%s)"), *Feet.ToCompactString()),
                    FVector2D::Distance(FVector2D(Feet), FNexusCinderLayout::GatePad) < FNexusCinderLayout::GatePadRadius && Feet.Z > 0.0 && Feet.Z < 200.0);

        // What can be stood on is where the layout says the ground is.
        int32 Checked = 0;
        for (const FVector& Spot : Layout.Loot)
        {
            FHitResult Hit;
            FCollisionQueryParams Params;
            for (TActorIterator<ANexusWorldItem> It(PIEWorld()); It; ++It)
            {
                Params.AddIgnoredActor(*It);
            }
            const bool bHit = PIEWorld()->LineTraceSingleByChannel(Hit, Spot + FVector(0, 0, 300), Spot - FVector(0, 0, 300), ECC_Pawn, Params);
            T->TestTrue(TEXT("solid ground at a loot spot"), bHit && FMath::Abs(Hit.ImpactPoint.Z - Spot.Z) < 10.0);
            Checked += bHit;
        }
        T->TestTrue(TEXT("loot spots checked"), Checked >= 5);

        int32 Loot = 0;
        for (TActorIterator<ANexusWorldItem> It(PIEWorld()); It; ++It)
        {
            Loot += It->GetName().StartsWith(TEXT("CinderLoot")) && It->Item != nullptr;
        }
        T->TestTrue(FString::Printf(TEXT("pickups lie about (%d)"), Loot), Loot >= 5);

        const ANexusZoneVolume* Camp = Registry()->FindZoneAt(Layout.Camp + FVector(0, 0, 100));
        T->TestTrue(TEXT("the Ember Rally moved to the camp site"), Camp && Camp->ZoneId == FName(TEXT("Cinderreach.EmberRally")));
        const FVector Far(FNexusCinderLayout::Min + FVector2D(FNexusCinderLayout::Size - 2000.0), 2000.0);
        const ANexusZoneVolume* Whole = Registry()->FindZoneAt(Far);
        T->TestTrue(TEXT("the realm's zone covers the far corner"), Whole && Whole->ZoneId == FName(TEXT("Cinderreach")));

        FCollisionQueryParams Params;
        Params.AddIgnoredActor(Character());
        for (const FNexusCinderLayout::FRavine& Ravine : Layout.Ravines)
        {
            if (!Ravine.bPass)
            {
                continue;
            }
            const FVector Floor(Ravine.Points[Ravine.Middle()], Ravine.Level[Ravine.Middle()]);
            const double Room = Ravine.Headroom[Ravine.Middle()];
            FHitResult Ceiling, Top;
            T->TestTrue(TEXT("a cavern has a ceiling"),
                        PIEWorld()->LineTraceSingleByChannel(Ceiling, Floor + FVector(0, 0, 150), Floor + FVector(0, 0, Room + 250), ECC_Pawn, Params) &&
                            Ceiling.ImpactPoint.Z > Floor.Z + Room * 0.7);
            T->TestTrue(TEXT("with the mountain on it"),
                        PIEWorld()->LineTraceSingleByChannel(Top, Floor + FVector(0, 0, 15000), Floor, ECC_Pawn, Params) &&
                            Top.ImpactPoint.Z > Ceiling.ImpactPoint.Z + 100.0);

            // No daylight through the rock, looking up from where no mouth can be seen that way.
            int32 Looked = 0, Holes = 0;
            for (int32 I = 6; I + 6 < Ravine.Points.Num(); ++I)
            {
                bool bInside = true;
                for (int32 Near = I - 6; Near <= I + 6; ++Near)
                {
                    bInside &= Ravine.Roofed[Near];
                }
                for (int32 Ray = 0; bInside && Ray < 240; ++Ray)
                {
                    const FVector From(Ravine.Points[I], Ravine.Level[I] + 160.0);
                    const FVector Way = FRotator(46.0 + 42.0 * (Ray % 10) / 9.0, 15.0 * (Ray / 10), 0.0).Vector();
                    FHitResult Rock;
                    ++Looked;
                    Holes += !PIEWorld()->LineTraceSingleByChannel(Rock, From, From + Way * 20000.0, ECC_Pawn, Params);
                }
            }
            T->TestTrue(FString::Printf(TEXT("no holes in a cavern's roof (%d of %d)"), Holes, Looked), Holes == 0);
        }

        Land->Erupt();
        T->TestTrue(TEXT("an eruption throws lava"), Land->GetBombCount() >= 8);
        return true;
    });
    Steps.Add([T, Realm](int32 Frame) {
        ANexusCinderRealm* Land = IsIn(Map) ? Realm() : nullptr;
        const double Now = PIEWorld()->GetTimeSeconds();
        static double Began = 0.0;
        Began = Frame == 0 ? Now : Began;
        if (Land && Land->GetBombCount() > 0 && Now - Began < 15.0)
        {
            return false;
        }
        T->TestTrue(TEXT("the lava cools away"), Land && Land->GetBombCount() == 0);
        return true;
    });
    // Into the lava, and out again still burning.
    auto Health = []() { return Character() ? Character()->FindComponentByClass<UNexusHealthComponent>() : nullptr; };
    auto Bar = []() { return Character()->FindComponentByClass<UNexusHUDComponent>()->Health01; };
    TSharedRef<double> Since = MakeShared<double>(0.0);
    TSharedRef<float> Left = MakeShared<float>(0.f);
    Steps.Add([T, Realm, Health](int32) {
        if (!T->TestNotNull(TEXT("the player has health"), Health()) || !Realm())
        {
            return true;
        }
        T->TestTrue(TEXT("unhurt so far"), Health()->GetHealth() == Health()->MaxHealth && !Health()->IsBurning());
        const FNexusCinderLayout::FLake& Lake = Realm()->GetLayout().Lakes.Last();
        Character()->SetActorLocation(FVector(Lake.Centre, Lake.Level + 100.0), false, nullptr, ETeleportType::TeleportPhysics);
        return true;
    });
    Steps.Add([T, Health, Since, Left](int32 Frame) {
        const double Now = PIEWorld()->GetTimeSeconds();
        *Since = Frame == 0 ? Now : *Since;
        if (!Health() || Now - *Since < 1.5)
        {
            return !Health();
        }
        T->TestTrue(TEXT("lava sets the player alight"), Health()->IsBurning());
        T->TestTrue(FString::Printf(TEXT("and hurts (%.1f)"), Health()->GetHealth()), Health()->GetHealth() < Health()->MaxHealth - 2.f);
        *Left = Health()->GetHealth();
        const FVector2D Gate = FNexusCinderLayout::GatePad + FVector2D(0.0, 1500.0);
        Character()->SetActorLocation(FVector(Gate, 110.0), false, nullptr, ETeleportType::TeleportPhysics);
        *Since = Now;
        return true;
    });
    Steps.Add([T, Realm, Health, Bar, Since, Left](int32) {
        const double Burned = PIEWorld()->GetTimeSeconds() - *Since;
        if (!Health() || !Realm() || (Health()->IsBurning() && Burned < 20.0))
        {
            return !Health();
        }
        const float Lost = *Left - Health()->GetHealth(), Expected = Realm()->BurnSeconds * Realm()->BurnDamagePerSecond;
        T->TestTrue(FString::Printf(TEXT("goes on burning for a few seconds (%.1f s)"), Burned), FMath::Abs(Burned - Realm()->BurnSeconds) < 0.7);
        T->TestTrue(FString::Printf(TEXT("a few points a second (%.1f)"), Lost), FMath::Abs(Lost - Expected) < 1.5f);
        T->TestTrue(TEXT("the health bar shows it"), FMath::Abs(Bar() - Health()->GetHealth() / Health()->MaxHealth) < 0.02f);
        Character()->TakeDamage(1000.f, FDamageEvent(), nullptr, nullptr);
        T->TestTrue(TEXT("out of health: whole again"), Health()->GetHealth() == Health()->MaxHealth);
        T->TestTrue(TEXT("at the entrance"), FVector2D::Distance(FVector2D(Character()->GetActorLocation()), FNexusCinderLayout::GatePad + FVector2D(0.0, 1500.0)) > 500.0 &&
                                                 FVector2D::Distance(FVector2D(Character()->GetActorLocation()), FNexusCinderLayout::GatePad) < FNexusCinderLayout::GatePadRadius);
        return true;
    });
    // Out through the gate and back in.
    auto Through = [T](FName Destination) {
        return [T, Destination](int32) {
            ANexusZoneVolume* Gate = PortalTo(Destination);
            if (T->TestNotNull(*FString::Printf(TEXT("a gate to %s"), *Destination.ToString()), Gate) && Character())
            {
                WalkInto(Character(), Gate);
            }
            return true;
        };
    };
    Steps.Add(Through(TEXT("Concourse")));
    Steps.Add([T](int32 Frame) { return ArrivedIn(T, TEXT("L_Concourse"), Frame); });
    Steps.Add(Through(TEXT("Cinderreach")));
    Steps.Add([T](int32 Frame) { return ArrivedIn(T, Map, Frame); });
    Steps.Add([T, Realm, FirstSeed](int32) {
        if (ANexusCinderRealm* Land = IsIn(Map) ? Realm() : nullptr)
        {
            T->TestNotEqual(TEXT("another land on the next visit"), Land->GetBuiltSeed(), *FirstSeed);
        }
        return true;
    });

    ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(TEXT("/Game/Maps/L_Cinderreach")));
    ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
    ADD_LATENT_AUTOMATION_COMMAND(FWaitLatentCommand(1.0f));
    ADD_LATENT_AUTOMATION_COMMAND(FRunStepsCommand(this, MoveTemp(Steps)));
    ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
    return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
