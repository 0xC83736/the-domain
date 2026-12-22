#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "NexusZoneVolume.h"
#include "NexusZoneRegistry.generated.h"

class APawn;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FNexusPortalEnteredSignature, APawn*, Pawn, ANexusZoneVolume*, Portal);
DECLARE_MULTICAST_DELEGATE_TwoParams(FNexusPortalEnteredNative, APawn* /*Pawn*/, ANexusZoneVolume* /*Portal*/);

/**
 * UNexusZoneRegistry
 *
 * The WorldZoneRegistry from ADR-003: one per world, it knows every
 * ANexusZoneVolume in the level and enforces the boundary between authored
 * and sandbox space (IsBuildingAllowedAt), the zone rules (IsCombatAllowedAt)
 * and portal hand-off (OnPortalEntered).
 *
 * Levels with no zone volumes at all are unrestricted, so test maps such as
 * L_Sandbox keep working without any setup.
 */
UCLASS()
class NEXUSCORE_API UNexusZoneRegistry : public UWorldSubsystem
{
    GENERATED_BODY()

public:
    static UNexusZoneRegistry* Get(const UObject* WorldContext);

    void RegisterZone(ANexusZoneVolume* Zone);
    void UnregisterZone(ANexusZoneVolume* Zone);

    /** The smallest zone containing WorldLocation, or null if it is in none. */
    UFUNCTION(BlueprintPure, Category = "Nexus|Zone")
    ANexusZoneVolume* FindZoneAt(const FVector& WorldLocation) const;

    /** Every registered zone of the given kind. */
    UFUNCTION(BlueprintPure, Category = "Nexus|Zone")
    TArray<ANexusZoneVolume*> GetZonesOfKind(ENexusZoneKind Kind) const;

    UFUNCTION(BlueprintPure, Category = "Nexus|Zone")
    int32 GetZoneCount() const { return Zones.Num(); }

    /**
     * Voxel edits are allowed only inside a Sandbox zone whose rules allow
     * building. Always true in a level that has no zone volumes.
     */
    UFUNCTION(BlueprintPure, Category = "Nexus|Zone")
    bool IsBuildingAllowedAt(const FVector& WorldLocation) const;

    /** False inside safe zones. Always true in a level that has no zone volumes. */
    UFUNCTION(BlueprintPure, Category = "Nexus|Zone")
    bool IsCombatAllowedAt(const FVector& WorldLocation) const;

    /** Raised when a pawn walks into a portal volume. */
    UPROPERTY(BlueprintAssignable, Category = "Nexus|Zone")
    FNexusPortalEnteredSignature OnPortalEntered;

    /** C++ twin of OnPortalEntered, for listeners that are not UObjects. */
    FNexusPortalEnteredNative OnPortalEnteredNative;

    /** Called by portal volumes; broadcasts OnPortalEntered and travels if the portal has a map. */
    void NotifyPortalEntered(APawn* Pawn, ANexusZoneVolume* Portal);

protected:
    virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
    UPROPERTY()
    TArray<TObjectPtr<ANexusZoneVolume>> Zones;
};
