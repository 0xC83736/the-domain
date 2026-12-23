#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "NexusLightingPreset.generated.h"

/**
 * UNexusLightingPreset
 *
 * A realm's lighting look, kept in one data asset so realms can share it
 * instead of each level script repeating its own lights (ADR-005). Holds the
 * sun, sky light, atmosphere, height fog and pinned exposure.
 *
 * ApplyToWorld makes a level match the preset: it finds the level's
 * directional light, sky light, sky atmosphere, height fog and unbound
 * post-process volume, spawns any that are missing, and sets them from the
 * preset. The level scripts call it when they build a level, and
 * UNexusZoneRegistry calls it again when play starts, so a level always
 * shows its realm manifest's current preset.
 */
UCLASS(BlueprintType)
class NEXUSCORE_API UNexusLightingPreset : public UPrimaryDataAsset
{
    GENERATED_BODY()

public:
    /** Degrees above the horizon. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Sun", meta = (ClampMin = "-90", ClampMax = "90"))
    float SunPitch = 45.f;

    /** Compass direction the sunlight travels towards, in degrees. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Sun")
    float SunYaw = 0.f;

    /** Sun brightness in lux. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Sun", meta = (ClampMin = "0"))
    float SunIlluminance = 10.f;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Sun")
    FLinearColor SunColor = FLinearColor::White;

    /** Add a sky atmosphere lit by the sun. Without one the sky renders black. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Sky")
    bool bSkyAtmosphere = true;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Sky", meta = (ClampMin = "0"))
    float SkyLightIntensity = 1.f;

    /**
     * Light the sky light's lower half with LowerHemisphereColor, standing in
     * for light bounced off the ground when there is no atmosphere.
     */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Sky")
    bool bSolidLowerHemisphere = false;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Sky", meta = (EditCondition = "bSolidLowerHemisphere"))
    FLinearColor LowerHemisphereColor = FLinearColor::Black;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Fog")
    bool bHeightFog = false;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Fog", meta = (EditCondition = "bHeightFog", ClampMin = "0"))
    float FogDensity = 0.02f;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Fog", meta = (EditCondition = "bHeightFog"))
    FLinearColor FogColor = FLinearColor(0.1f, 0.12f, 0.25f);

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Fog", meta = (EditCondition = "bHeightFog"))
    bool bVolumetricFog = false;

    /** Exposure is pinned to this EV100 so the engine never re-brightens the look; lower is brighter. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Exposure")
    float ExposureEV100 = 3.f;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Exposure", meta = (ClampMin = "0"))
    float BloomIntensity = 0.8f;

    /**
     * Makes WorldContext's level match this preset, spawning the lights,
     * atmosphere, fog and post-process volume it lacks and removing an
     * atmosphere or fog the preset turns off. Works in the editor and in play.
     */
    UFUNCTION(BlueprintCallable, Category = "Nexus|Lighting", meta = (WorldContext = "WorldContext"))
    void ApplyToWorld(const UObject* WorldContext) const;
};
