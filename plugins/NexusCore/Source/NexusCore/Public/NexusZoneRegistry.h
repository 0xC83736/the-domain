#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "NexusZoneVolume.h"
#include "NexusZoneRegistry.generated.h"

class ACharacter;
class APawn;
class UNexusRealmManifest;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FNexusPortalEnteredSignature, APawn*, Pawn, ANexusZoneVolume*, Portal);
DECLARE_MULTICAST_DELEGATE_TwoParams(FNexusPortalEnteredNative, APawn* /*Pawn*/, ANexusZoneVolume* /*Portal*/);

/**
 * UNexusZoneRegistry
 *
 * The WorldZoneRegistry from ADR-003/ADR-004: one per world, it knows every
 * ANexusZoneVolume in the level and the realm the level belongs to. It
 * enforces the boundary between authored and sandbox space
 * (IsBuildingAllowedAt), the zone rules (IsCombatAllowedAt) and portal
 * travel between realms (OnPortalEntered).
 *
 * When play starts it applies the level's realm manifest (see
 * ANexusRealmInfo): world gravity, character jump and air control, the
 * lighting preset, and the realm's default rules.
 *
 * Levels with no zone volumes and no realm are unrestricted, so test maps
 * such as L_Sandbox keep working without any setup.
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

    /** The realm this level belongs to, or null if it has no ANexusRealmInfo. */
    UFUNCTION(BlueprintPure, Category = "Nexus|Realm")
    UNexusRealmManifest* GetRealm() const { return Realm; }

    /**
     * Voxel edits are allowed only inside a Sandbox zone whose rules allow
     * building. Always true in a level with no zone volumes and no realm.
     */
    UFUNCTION(BlueprintPure, Category = "Nexus|Zone")
    bool IsBuildingAllowedAt(const FVector& WorldLocation) const;

    /**
     * The rules of the zone at WorldLocation, else the realm's default rules.
     * Always true in a level with no zone volumes and no realm.
     */
    UFUNCTION(BlueprintPure, Category = "Nexus|Zone")
    bool IsCombatAllowedAt(const FVector& WorldLocation) const;

    /** Raised when a pawn walks into a portal volume. */
    UPROPERTY(BlueprintAssignable, Category = "Nexus|Zone")
    FNexusPortalEnteredSignature OnPortalEntered;

    /** C++ twin of OnPortalEntered, for listeners that are not UObjects. */
    FNexusPortalEnteredNative OnPortalEnteredNative;

    /**
     * Called by portal volumes. Broadcasts OnPortalEntered, then, for the
     * local player, travels to the portal's map or its destination realm's
     * map. The player arrives at the PlayerStart tagged with this realm's id.
     */
    void NotifyPortalEntered(APawn* Pawn, ANexusZoneVolume* Portal);

    /** True once a portal has started travel out of this world. */
    bool IsTravelPending() const { return bTravelPending; }

protected:
    virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
    virtual void OnWorldBeginPlay(UWorld& InWorld) override;
    virtual void Deinitialize() override;

private:
    void ApplyRealm(UWorld& InWorld, UNexusRealmManifest* Manifest);
    void ApplyRealmToCharacter(ACharacter* Character) const;
    void HandleActorSpawned(AActor* Actor);

    UPROPERTY()
    TArray<TObjectPtr<ANexusZoneVolume>> Zones;

    UPROPERTY()
    TObjectPtr<UNexusRealmManifest> Realm;

    FDelegateHandle ActorSpawnedHandle;
    bool bTravelPending = false;
};
