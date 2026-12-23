// Digging in Regolith survives leaving and coming back, in PIE: travel from
// the Concourse to Regolith, dig a hole in the middle of the dig site, walk
// back to the Concourse (which saves the dig site's edits), return to
// Regolith and find the hole where it was.
//
// The test deletes the dig site's save file before and after it runs.
//
// Run headless:
//   UnrealEditor-Cmd.exe TheDomain.uproject -ExecCmds="Automation RunTests TheDomain.World.RegolithDigPersists; Quit"
//       -unattended -nullrhi -nosplash

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "EngineUtils.h"
#include "HAL/FileManager.h"
#include "NexusSandboxZone.h"
#include "ProceduralMeshComponent.h"
#include "RealmTravelTestHelpers.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"

namespace RegolithDigTest
{
    using namespace RealmTravelTest;

    ANexusSandboxZone* DigSite()
    {
        UWorld* World = PIEWorld();
        if (!World)
        {
            return nullptr;
        }
        for (TActorIterator<ANexusSandboxZone> It(World); It; ++It)
        {
            if (It->PersistenceId == TEXT("Regolith.DigSite"))
            {
                return *It;
            }
        }
        return nullptr;
    }

    FString SaveFile()
    {
        return FPaths::Combine(ANexusSandboxZone::GetSaveDirectory(), TEXT("Regolith.DigSite.nxze"));
    }

    /** Ground height (world Z) at the middle of the dig site, from its collision. */
    TOptional<double> SurfaceAtCentre(const ANexusSandboxZone* Site)
    {
        const FVector Extent = Site->GetZoneExtent();
        const FVector Base = Site->GetActorLocation();
        const FVector Top(Base.X + Extent.X / 2, Base.Y + Extent.Y / 2, Base.Z + Extent.Z + 500.0);
        const FVector Bottom(Top.X, Top.Y, Base.Z - 100.0);
        FHitResult Hit;
        FCollisionQueryParams Params(SCENE_QUERY_STAT(RegolithDigTest), /*bTraceComplex=*/true);
        if (Site->Mesh->LineTraceComponent(Hit, Top, Bottom, Params))
        {
            return Hit.ImpactPoint.Z;
        }
        return {};
    }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRegolithDigPersistsTest, "TheDomain.World.RegolithDigPersists",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FRegolithDigPersistsTest::RunTest(const FString& Parameters)
{
    using namespace RegolithDigTest;

    struct FState
    {
        double Untouched = 0.0;
        double Dug = 0.0;
    };
    TSharedRef<FState> S = MakeShared<FState>();
    FAutomationTestBase* T = this;
    TArray<FStep> Steps;

    // Start from untouched terrain.
    IFileManager::Get().Delete(*SaveFile(), false, true, true);

    auto WalkThrough = [T](const TCHAR* From, FName ToRealm)
    {
        return [T, From, ToRealm](int32 Frame)
        {
            if (!ArrivedIn(T, From, Frame) || Frame < 10)
            {
                return false;
            }
            const ANexusZoneVolume* Gate = PortalTo(ToRealm);
            if (T->TestNotNull(*FString::Printf(TEXT("gate to %s"), *ToRealm.ToString()), Gate) && Character())
            {
                WalkInto(Character(), Gate);
            }
            return true;
        };
    };

    // 1. Concourse -> Regolith.
    Steps.Add(WalkThrough(TEXT("L_Concourse"), TEXT("Regolith")));

    // 2. Measure the untouched ground, then dig a 3 m sphere into it.
    Steps.Add([T, S](int32 Frame)
    {
        if (!ArrivedIn(T, TEXT("L_Regolith"), Frame) || Frame < 30)
        {
            return false;
        }
        ANexusSandboxZone* Site = DigSite();
        if (!T->TestNotNull(TEXT("dig site"), Site))
        {
            return true;
        }
        const TOptional<double> Ground = SurfaceAtCentre(Site);
        if (!Ground && Frame < 600)
        {
            return false; // collision still cooking
        }
        if (!T->TestTrue(TEXT("dig site has ground at its centre"), Ground.IsSet()))
        {
            return true;
        }
        T->TestEqual(TEXT("fresh dig site has no edits"), Site->GetEditCount(), 0);
        S->Untouched = *Ground;
        const FVector Centre = Site->GetActorLocation() + Site->GetZoneExtent() * FVector(0.5, 0.5, 0.0);
        Site->ApplySphereEdit(FVector(Centre.X, Centre.Y, S->Untouched), 300.f, /*bAdd=*/false);
        T->TestEqual(TEXT("the dig is recorded"), Site->GetEditCount(), 1);
        T->TestTrue(TEXT("the dig is waiting to be saved"), Site->HasUnsavedEdits());
        return true;
    });

    // 3. The hole shows up in the collision.
    Steps.Add([T, S](int32 Frame)
    {
        ANexusSandboxZone* Site = DigSite();
        const TOptional<double> Ground = Site ? SurfaceAtCentre(Site) : TOptional<double>();
        if ((!Ground || *Ground > S->Untouched - 150.0) && Frame < 600)
        {
            return false;
        }
        if (T->TestTrue(TEXT("ground after digging"), Ground.IsSet()))
        {
            S->Dug = *Ground;
            T->AddInfo(FString::Printf(TEXT("Dug the centre of the dig site down from %.0f to %.0f cm"),
                                       S->Untouched, S->Dug));
            T->TestTrue(TEXT("the dig lowered the ground by more than 1.5 m"), S->Dug < S->Untouched - 150.0);
        }
        return true;
    });

    // 4. Regolith -> Concourse: leaving the level saves the dig site.
    Steps.Add(WalkThrough(TEXT("L_Regolith"), TEXT("Concourse")));
    Steps.Add([T](int32 Frame)
    {
        if (!ArrivedIn(T, TEXT("L_Concourse"), Frame))
        {
            return false;
        }
        T->TestEqual(TEXT("dig site save size (header + one edit)"), IFileManager::Get().FileSize(*SaveFile()),
                     static_cast<int64>(36 + 17));
        return true;
    });

    // 5. Back to Regolith: the hole is still there.
    Steps.Add(WalkThrough(TEXT("L_Concourse"), TEXT("Regolith")));
    Steps.Add([T, S](int32 Frame)
    {
        if (!ArrivedIn(T, TEXT("L_Regolith"), Frame) || Frame < 30)
        {
            return false;
        }
        ANexusSandboxZone* Site = DigSite();
        if (!T->TestNotNull(TEXT("dig site after returning"), Site))
        {
            return true;
        }
        // The zone is meshed twice on load (terrain, then the replayed
        // edits), so wait for the collision of the second mesh.
        const TOptional<double> Ground = SurfaceAtCentre(Site);
        const bool bMatches = Ground && FMath::IsNearlyEqual(*Ground, S->Dug, 1.0);
        if (!bMatches && Frame < 600)
        {
            return false;
        }
        T->TestEqual(TEXT("the saved dig was loaded"), Site->GetEditCount(), 1);
        T->TestFalse(TEXT("nothing new to save after loading"), Site->HasUnsavedEdits());
        T->TestTrue(FString::Printf(TEXT("the hole is still there (ground at %.0f cm, dug to %.0f cm)"),
                                    Ground ? *Ground : 0.0, S->Dug),
                    bMatches);

        // Leave the dig site untouched for the next run.
        Site->ClearSavedEdits();
        T->TestFalse(TEXT("clearing deletes the save"), IFileManager::Get().FileExists(*SaveFile()));
        T->TestEqual(TEXT("clearing drops the edits"), Site->GetEditCount(), 0);
        return true;
    });

    ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(ConcourseMap));
    ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
    ADD_LATENT_AUTOMATION_COMMAND(FWaitLatentCommand(1.0f));
    ADD_LATENT_AUTOMATION_COMMAND(FRunStepsCommand(this, MoveTemp(Steps)));
    ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
    return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
