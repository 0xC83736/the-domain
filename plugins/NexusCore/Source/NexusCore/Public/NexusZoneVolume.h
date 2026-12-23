#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "NexusZoneVolume.generated.h"

class UBoxComponent;

/**
 * What kind of space a zone volume marks out (ADR-003 hybrid world model).
 *
 *  - Authored: hand-built Nanite geometry. Players cannot reshape it.
 *  - Sandbox:  player-editable SVO voxel terrain (ANexusSandboxZone).
 *  - Portal:   a gate to another realm. Entering it raises OnPortalEntered.
 */
UENUM(BlueprintType)
enum class ENexusZoneKind : uint8
{
    Authored,
    Sandbox,
    Portal,
};

/** Gameplay rules a zone applies to whoever is standing in it. */
USTRUCT(BlueprintType)
struct NEXUSCORE_API FNexusZoneRules
{
    GENERATED_BODY()

    /** Players may damage each other (false = safe zone). */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Nexus|Zone")
    bool bAllowCombat = false;

    /** Players may edit voxel terrain. Only meaningful in Sandbox zones. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Nexus|Zone")
    bool bAllowBuilding = false;
};

/**
 * ANexusZoneVolume
 *
 * An oriented box that tags part of a level as an authored, sandbox or portal
 * zone. Volumes register themselves with UNexusZoneRegistry, which answers
 * "which zone is this point in?" for the rest of the game.
 *
 * Volumes may nest: the registry picks the smallest volume that contains a
 * point, so a portal inside the Concourse's authored volume wins over it.
 */
UCLASS(Blueprintable, ClassGroup = (Nexus), meta = (DisplayName = "Nexus Zone Volume"))
class NEXUSCORE_API ANexusZoneVolume : public AActor
{
    GENERATED_BODY()

public:
    ANexusZoneVolume();

    /** The zone's extent. Scale and rotate the actor or edit the box extent. */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Nexus|Zone")
    TObjectPtr<UBoxComponent> Bounds;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Nexus|Zone")
    ENexusZoneKind Kind = ENexusZoneKind::Authored;

    /** Short identifier shown to players and in logs, e.g. "Concourse.Plaza". */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Nexus|Zone")
    FName ZoneId;

    /**
     * Name shown to players when they enter the zone, e.g. "Arrival Plaza".
     * Empty derives one (see GetDisplayName).
     */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Nexus|Zone")
    FText DisplayName;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Nexus|Zone")
    FNexusZoneRules Rules;

    /** Portal only: the realm this gate leads to, e.g. "Regolith". */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Nexus|Zone|Portal",
              meta = (EditCondition = "Kind == ENexusZoneKind::Portal"))
    FName DestinationRealm;

    /**
     * Portal only: the map to travel to. Usually left empty: the registry then
     * opens the Map of DestinationRealm's manifest (UNexusRealmManifest). With
     * neither, the realm is not built yet and the portal only reports that it
     * was entered.
     */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Nexus|Zone|Portal",
              meta = (EditCondition = "Kind == ENexusZoneKind::Portal", AllowedClasses = "/Script/Engine.World"))
    FSoftObjectPath DestinationMap;

    /** True if WorldLocation lies inside this volume's (oriented) box. */
    UFUNCTION(BlueprintPure, Category = "Nexus|Zone")
    bool ContainsPoint(const FVector& WorldLocation) const;

    /**
     * DisplayName if set. Otherwise: a portal reads "Gate to <realm>"; a zone
     * whose id is the realm's own id reads as the realm's name; any other
     * zone reads as the last part of its id with spaces, so
     * "Regolith.DigSite" becomes "Dig Site".
     */
    UFUNCTION(BlueprintPure, Category = "Nexus|Zone")
    FText GetDisplayName() const;

    /** Volume in cm^3, used to rank nested zones (smallest wins). */
    double GetVolume() const;

protected:
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
    UFUNCTION()
    void HandleBeginOverlap(UPrimitiveComponent* OverlappedComp, AActor* Other, UPrimitiveComponent* OtherComp,
                            int32 OtherBodyIndex, bool bFromSweep, const FHitResult& Sweep);
};
