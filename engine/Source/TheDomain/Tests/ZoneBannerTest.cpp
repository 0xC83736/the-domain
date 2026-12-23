// The zone banner and the realm lighting preset, in PIE on
// /Game/Maps/L_Regolith: the banner names the realm on arrival, changes to
// "Dig Site" with its rules on stepping into the dig site and back on
// leaving, and shows the terrain tool's refusals as a notice. The level's
// sun, sky and exposure follow the manifest's HardSun preset.
//
// Run headless:
//   UnrealEditor-Cmd.exe TheDomain.uproject -ExecCmds="Automation RunTests TheDomain.World.ZoneBanner; Quit"
//       -unattended -nullrhi -nosplash

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Components/DirectionalLightComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/PostProcessVolume.h"
#include "EngineUtils.h"
#include "NexusLightingPreset.h"
#include "NexusTerrainToolComponent.h"
#include "NexusZoneBannerComponent.h"
#include "RealmTravelTestHelpers.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"

namespace ZoneBannerTest
{
    using namespace RealmTravelTest;

    UNexusZoneBannerComponent* Banner()
    {
        ACharacter* Char = Character();
        return Char ? Char->FindComponentByClass<UNexusZoneBannerComponent>() : nullptr;
    }

    FString ZoneIdHere()
    {
        const UNexusZoneBannerComponent* B = Banner();
        return B && B->GetCurrentZone() ? B->GetCurrentZone()->ZoneId.ToString() : FString(TEXT("(none)"));
    }

    void StandAt(double XMetres, double YMetres)
    {
        Character()->SetActorLocation(FVector(XMetres * 100.0, YMetres * 100.0, 400.0), false, nullptr,
                                      ETeleportType::TeleportPhysics);
        PC()->SetControlRotation(FRotator(-35.0, 0.0, 0.0));
    }

    /** Teleports to (X, Y), waits for the banner to report ZoneId, then checks its text. */
    void AddEnterZone(TArray<FStep>& Steps, FAutomationTestBase* T, double X, double Y, FString ZoneId,
                      FString Title, FString SubtitlePart)
    {
        Steps.Add([X, Y](int32)
        {
            StandAt(X, Y);
            return true;
        });
        Steps.Add([T, ZoneId, Title, SubtitlePart](int32 Frame)
        {
            if (ZoneIdHere() != ZoneId && Frame < 60)
            {
                return false;
            }
            if (Frame < 10)
            {
                return false; // let the banner fade in
            }
            const UNexusZoneBannerComponent* B = Banner();
            T->TestEqual(TEXT("zone the banner reports"), ZoneIdHere(), ZoneId);
            T->TestEqual(TEXT("banner title in ") + ZoneId, B->GetBannerTitle().ToString(), Title);
            T->TestTrue(FString::Printf(TEXT("banner subtitle in %s says '%s' (it says '%s')"), *ZoneId,
                                        *SubtitlePart, *B->GetBannerSubtitle().ToString()),
                        B->GetBannerSubtitle().ToString().Contains(SubtitlePart));
            T->TestTrue(TEXT("banner is showing in ") + ZoneId, B->GetBannerOpacity() > 0.f);
            return true;
        });
    }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FZoneBannerTest, "TheDomain.World.ZoneBanner",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FZoneBannerTest::RunTest(const FString& Parameters)
{
    using namespace ZoneBannerTest;

    FAutomationTestBase* T = this;
    TArray<FStep> Steps;

    // 1. Arrival: the banner names the realm; the lighting follows the preset.
    Steps.Add([T](int32 Frame)
    {
        if (!ArrivedIn(T, TEXT("L_Regolith"), Frame) || Frame < 10)
        {
            return false;
        }
        const UNexusZoneBannerComponent* B = Banner();
        if (!T->TestNotNull(TEXT("zone banner on the player"), B))
        {
            return true;
        }
        T->TestEqual(TEXT("arrival banner"), B->GetBannerTitle().ToString(), FString(TEXT("Regolith")));
        T->TestTrue(TEXT("arrival rules: ") + B->GetBannerSubtitle().ToString(),
                    B->GetBannerSubtitle().ToString().Contains(TEXT("No building")));

        const UNexusRealmManifest* Realm = Registry()->GetRealm();
        const UNexusLightingPreset* Preset = Realm ? Realm->LightingPreset.Get() : nullptr;
        if (!T->TestNotNull(TEXT("Regolith has a lighting preset"), Preset))
        {
            return true;
        }
        UWorld* World = PIEWorld();
        int32 Suns = 0;
        for (TActorIterator<ADirectionalLight> It(World); It; ++It)
        {
            ++Suns;
            T->TestNearlyEqual(TEXT("sun brightness from the preset"), It->GetLightComponent()->Intensity,
                               Preset->SunIlluminance, 0.01f);
            T->TestNearlyEqual(TEXT("sun height from the preset"), It->GetActorRotation().Pitch,
                               static_cast<double>(-Preset->SunPitch), 0.1);
        }
        T->TestEqual(TEXT("one sun"), Suns, 1);
        T->TestFalse(TEXT("HardSun has no atmosphere"), static_cast<bool>(TActorIterator<ASkyAtmosphere>(World)));
        bool bFoundExposure = false;
        for (TActorIterator<APostProcessVolume> It(World); It; ++It)
        {
            if (It->bUnbound)
            {
                bFoundExposure = true;
                T->TestNearlyEqual(TEXT("exposure pinned by the preset"), It->Settings.AutoExposureMinBrightness,
                                   Preset->ExposureEV100, 0.01f);
            }
        }
        T->TestTrue(TEXT("an unbound post-process volume pins exposure"), bFoundExposure);

        const ANexusZoneVolume* Gate = PortalTo(TEXT("Concourse"));
        if (T->TestNotNull(TEXT("gate to the Concourse"), Gate))
        {
            T->TestEqual(TEXT("gate name"), Gate->GetDisplayName().ToString(), FString(TEXT("Gate to The Concourse")));
        }
        return true;
    });

    // 2. Into the dig site and back out.
    AddEnterZone(Steps, T, -20.0, 0.0, TEXT("Regolith.DigSite"), TEXT("Dig Site"), TEXT("Building allowed"));
    AddEnterZone(Steps, T, -60.0, 0.0, TEXT("Regolith"), TEXT("Regolith"), TEXT("No building"));

    // 3. A refused edit shows as a notice under the banner.
    Steps.Add([T](int32 Frame)
    {
        UNexusTerrainToolComponent* Tool = Character()->FindComponentByClass<UNexusTerrainToolComponent>();
        Tool->Equip();
        if (Tool->GetTarget() != ENexusTerrainTarget::NotSandbox && Frame < 120)
        {
            return false;
        }
        T->TestEqual(TEXT("digging authored ground is refused"), Tool->Dig(), ENexusTerrainEditResult::NotAllowed);
        T->TestEqual(TEXT("refusal notice"), Banner()->GetNotice().ToString(),
                     UNexusTerrainToolComponent::RefusalReason(ENexusTerrainTarget::NotSandbox).ToString());
        return true;
    });
    Steps.Add([T](int32 Frame)
    {
        if (Frame < 5)
        {
            return false;
        }
        T->TestTrue(TEXT("refusal notice is showing"), Banner()->GetNoticeOpacity() > 0.f);
        return true;
    });

    ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(TEXT("/Game/Maps/L_Regolith")));
    ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
    ADD_LATENT_AUTOMATION_COMMAND(FWaitLatentCommand(1.0f));
    ADD_LATENT_AUTOMATION_COMMAND(FRunStepsCommand(this, MoveTemp(Steps)));
    ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
    return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
