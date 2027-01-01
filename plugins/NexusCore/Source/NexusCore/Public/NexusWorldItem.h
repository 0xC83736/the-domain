#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "NexusInteractable.h"
#include "NexusWorldItem.generated.h"

class UBoxComponent;
class UNexusItemDefinition;
class UPointLightComponent;
class UStaticMeshComponent;

/**
 * ANexusWorldItem
 *
 * An item lying in the world: the definition's WorldMesh, resting on a
 * physics box sized to it (Fab meshes often ship without collision), with
 * a small light in its rarity colour. Interact puts it in the user's bag;
 * whatever doesn't fit stays on the floor.
 *
 * Placed in a level, it is taken for the rest of the session once picked
 * up. Dropped by a player (SpawnDropped), it is remembered if the level
 * closes with it still on the floor, and comes back with the level
 * (UNexusItemStoreSubsystem). Mirrors nexus_inventory's WorldLoot
 * container (ADR-023): spawn_world_item / request_pickup_item /
 * request_drop_item, local until those calls go over the network.
 */
UCLASS(ClassGroup = (Nexus))
class NEXUSCORE_API ANexusWorldItem : public AActor, public INexusInteractable
{
    GENERATED_BODY()

public:
    ANexusWorldItem();

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Item")
    TObjectPtr<UNexusItemDefinition> Item;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Item", meta = (ClampMin = "1"))
    int32 Count = 1;

    /** Rounds in the magazine, when Item is a firearm. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Item", meta = (ClampMin = "0"))
    int32 LoadedRounds = 0;

    /** Placed items fall onto whatever is below them when play starts; off keeps them where they were placed. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Item")
    bool bSimulatePhysics = true;

    /** Spawns a dropped pickup, thrown with Velocity (cm/s). */
    static ANexusWorldItem* SpawnDropped(UWorld* World, UNexusItemDefinition* Item, int32 Count,
                                         const FTransform& Transform, const FVector& Velocity, int32 LoadedRounds = 0);

    virtual FText GetInteractPrompt(const APawn* User) const override;
    virtual void Interact(APawn* User) override;

    virtual void OnConstruction(const FTransform& Transform) override;

protected:
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
    /** Sets the mesh, its scale and the box around it from Item. */
    void ApplyItem();

    UPROPERTY(VisibleAnywhere, Category = "Item")
    TObjectPtr<UBoxComponent> Body;

    UPROPERTY(VisibleAnywhere, Category = "Item")
    TObjectPtr<UStaticMeshComponent> Mesh;

    UPROPERTY(VisibleAnywhere, Category = "Item")
    TObjectPtr<UPointLightComponent> Glow;

    bool bDroppedByPlayer = false;
    bool bTaken = false;
};
