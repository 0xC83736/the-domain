#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "NexusZoneVolume.h"
#include "NexusLightingPreset.h"
#include "NexusRealmManifest.generated.h"

/** How a realm's ground is made (ADR-003 hybrid world model). */
UENUM(BlueprintType)
enum class ENexusWorldMode : uint8
{
    /** Hand-built Nanite geometry only. */
    Authored,
    /** Mostly player-editable SVO voxel terrain. */
    Sandbox,
    /** Authored geometry with sandbox zones inside it. */
    Mixed,
};

/**
 * UNexusRealmManifest
 *
 * The small data file that makes a realm different without forking the
 * engine: its physics, look, world mode, density caps and default rules.
 * One per realm, saved under /Game/Realms. A level names its realm through
 * an ANexusRealmInfo actor, and UNexusZoneRegistry applies the manifest when
 * play starts. Portals find their destination realm's map through it.
 */
UCLASS(BlueprintType)
class NEXUSCORE_API UNexusRealmManifest : public UPrimaryDataAsset
{
    GENERATED_BODY()

public:
    /** Stable id that portals and travel use, e.g. "Regolith". */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, AssetRegistrySearchable, Category = "Realm")
    FName RealmId;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Realm")
    FText DisplayName;

    /** The realm's level. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Realm")
    TSoftObjectPtr<UWorld> Map;

    /** Multiplies the project's default gravity (1 = Earth, 0.17 = the Moon). */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Realm|Physics", meta = (ClampMin = "0.01", UIMax = "3.0"))
    float GravityScale = 1.f;

    /** Multiplies every character's jump launch speed. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Realm|Physics", meta = (ClampMin = "0.0", UIMax = "3.0"))
    float JumpVelocityScale = 1.f;

    /** Steering while airborne, 0..1. Negative keeps each character's own value. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Realm|Physics", meta = (ClampMin = "-1.0", ClampMax = "1.0"))
    float AirControl = -1.f;

    /**
     * The realm's lighting look (dusk, hard sun, ...). Applied to the level
     * when play starts, so the level's sun, sky, fog and exposure always
     * follow it. Empty leaves the level's own lights alone.
     */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Realm|Lighting")
    TObjectPtr<UNexusLightingPreset> LightingPreset;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Realm|World")
    ENexusWorldMode WorldMode = ENexusWorldMode::Authored;

    /** Most players one zone holds. Enforced by the server once nexus_net lands. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Realm|Density", meta = (ClampMin = "1"))
    int32 MaxPlayersPerZone = 100;

    /** Most NPCs one zone holds. Enforced by the server once nexus_net lands. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Realm|Density", meta = (ClampMin = "0"))
    int32 MaxNpcsPerZone = 200;

    /**
     * Rules for anywhere in the realm that no zone volume covers. Building
     * still needs a Sandbox zone (ADR-003); only bAllowCombat applies here.
     */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Realm|Rules")
    FNexusZoneRules DefaultRules;

    /** The manifest whose RealmId matches, or null. Loads it if needed. */
    static UNexusRealmManifest* FindByRealmId(FName RealmId);
};
