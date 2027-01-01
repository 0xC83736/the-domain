#include "NexusLightingPreset.h"

#include "Components/DirectionalLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/SkyLightComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/ExponentialHeightFog.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/SkyLight.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Components/SkyAtmosphereComponent.h"

DEFINE_LOG_CATEGORY_STATIC(LogNexusLighting, Log, All);

namespace
{
template <typename T>
T* FindFirst(UWorld* World)
{
    for (TActorIterator<T> It(World); It; ++It)
    {
        if (IsValid(*It))
        {
            return *It;
        }
    }
    return nullptr;
}

template <typename T>
T* FindOrSpawn(UWorld* World, const TCHAR* Label, const FVector& Location = FVector::ZeroVector,
               const FRotator& Rotation = FRotator::ZeroRotator)
{
    if (T* Found = FindFirst<T>(World))
    {
        return Found;
    }
    FActorSpawnParameters Params;
    Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
    T* Spawned = World->SpawnActor<T>(Location, Rotation, Params);
#if WITH_EDITOR
    if (Spawned && !World->IsGameWorld())
    {
        Spawned->SetActorLabel(Label);
        Spawned->SetFolderPath(TEXT("Lighting"));
        Spawned->SetIsSpatiallyLoaded(false);
    }
#endif
    return Spawned;
}

template <typename T>
void DestroyAll(UWorld* World)
{
    TArray<T*> Doomed;
    for (TActorIterator<T> It(World); It; ++It)
    {
        Doomed.Add(*It);
    }
    for (T* Actor : Doomed)
    {
#if WITH_EDITOR
        if (!World->IsGameWorld())
        {
            World->EditorDestroyActor(Actor, true);
            continue;
        }
#endif
        Actor->Destroy();
    }
}

/** In the editor, records the change so the actor's (external) package is saved. */
void Touch(AActor* Actor)
{
#if WITH_EDITOR
    if (Actor && !Actor->GetWorld()->IsGameWorld())
    {
        Actor->Modify();
        for (UActorComponent* Comp : Actor->GetComponents())
        {
            Comp->Modify();
        }
    }
#endif
}

APostProcessVolume* FindOrSpawnUnboundVolume(UWorld* World)
{
    for (TActorIterator<APostProcessVolume> It(World); It; ++It)
    {
        if (It->bUnbound)
        {
            return *It;
        }
    }
    FActorSpawnParameters Params;
    Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
    APostProcessVolume* Volume = World->SpawnActor<APostProcessVolume>(FVector::ZeroVector, FRotator::ZeroRotator, Params);
    if (Volume)
    {
#if WITH_EDITOR
        if (!World->IsGameWorld())
        {
            Volume->SetActorLabel(TEXT("PostProcess"));
            Volume->SetFolderPath(TEXT("Lighting"));
            // Must happen before bUnbound is set: APostProcessVolume refuses
            // to change this flag on an unbound volume (asserts in
            // AActor::SetIsSpatiallyLoaded).
            Volume->SetIsSpatiallyLoaded(false);
        }
#endif
        Volume->bUnbound = true;
    }
    return Volume;
}
} // namespace

void UNexusLightingPreset::ApplyToWorld(const UObject* WorldContext) const
{
    UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
    if (!World)
    {
        return;
    }
    const FVector Above(0.0, 0.0, 3000.0);

    // Sun. Movable so the preset can turn it when play starts; the realms are
    // lit dynamically (Lumen), so nothing is baked.
    if (ADirectionalLight* Sun = FindOrSpawn<ADirectionalLight>(World, TEXT("Sun"), Above))
    {
        Touch(Sun);
        UDirectionalLightComponent* Light = CastChecked<UDirectionalLightComponent>(Sun->GetLightComponent());
        Light->SetMobility(EComponentMobility::Movable);
        Sun->SetActorRotation(FRotator(-SunPitch, SunYaw, 0.f));
        Light->SetIntensity(SunIlluminance);
        Light->SetLightColor(SunColor);
        Light->SetAtmosphereSunLight(bSkyAtmosphere);
    }

    if (bSkyAtmosphere)
    {
        FindOrSpawn<ASkyAtmosphere>(World, TEXT("SkyAtmosphere"));
    }
    else
    {
        DestroyAll<ASkyAtmosphere>(World);
    }

    if (ASkyLight* Sky = FindOrSpawn<ASkyLight>(World, TEXT("SkyLight"), Above))
    {
        Touch(Sky);
        USkyLightComponent* Light = Sky->GetLightComponent();
        Light->SetMobility(EComponentMobility::Movable);
        // Real-time capture needs an atmosphere to capture; without one the
        // light captures the (black) scene once and the lower hemisphere
        // colour stands in for bounce light.
        Light->bRealTimeCapture = bSkyAtmosphere;
        Light->bLowerHemisphereIsBlack = bSolidLowerHemisphere;
        Light->SetLowerHemisphereColor(LowerHemisphereColor);
        Light->SetIntensity(SkyLightIntensity);
        Light->MarkRenderStateDirty();
    }

    if (bHeightFog)
    {
        if (AExponentialHeightFog* Fog = FindOrSpawn<AExponentialHeightFog>(World, TEXT("HeightFog")))
        {
            Touch(Fog);
            UExponentialHeightFogComponent* Comp = Fog->GetComponent();
            Comp->SetFogDensity(FogDensity);
            Comp->SetFogInscatteringColor(FogColor);
            Comp->SetVolumetricFog(bVolumetricFog);
        }
    }
    else
    {
        DestroyAll<AExponentialHeightFog>(World);
    }

    if (APostProcessVolume* Volume = FindOrSpawnUnboundVolume(World))
    {
        Touch(Volume);
        FPostProcessSettings& S = Volume->Settings;
        S.bOverride_AutoExposureMinBrightness = true;
        S.AutoExposureMinBrightness = ExposureEV100;
        S.bOverride_AutoExposureMaxBrightness = true;
        S.AutoExposureMaxBrightness = ExposureEV100;
        S.bOverride_BloomIntensity = true;
        S.BloomIntensity = BloomIntensity;
    }

    UE_LOG(LogNexusLighting, Log, TEXT("%s: applied lighting preset %s"), *World->GetMapName(), *GetName());
}
