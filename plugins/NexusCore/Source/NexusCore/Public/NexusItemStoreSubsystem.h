#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "NexusInventoryComponent.h"
#include "NexusItemStoreSubsystem.generated.h"

class UNexusItemDefinition;

/** An item and how many: a container's starting contents, a world pickup's payload. */
USTRUCT(BlueprintType)
struct NEXUSCORE_API FNexusItemStack
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inventory")
    TObjectPtr<UNexusItemDefinition> Item;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inventory", meta = (ClampMin = "1"))
    int32 Count = 1;
};

/** One storage container's slots. */
USTRUCT()
struct FNexusStorageContents
{
    GENERATED_BODY()

    UPROPERTY()
    TArray<FNexusInventorySlot> Slots;
};

/** An item a player dropped, remembered so it is still there when they come back to the level. */
USTRUCT()
struct FNexusDroppedItem
{
    GENERATED_BODY()

    UPROPERTY()
    TObjectPtr<UNexusItemDefinition> Item;

    UPROPERTY()
    int32 Count = 1;

    UPROPERTY()
    int32 LoadedRounds = 0;

    UPROPERTY()
    FTransform Transform;
};

/**
 * UNexusItemStoreSubsystem
 *
 * Keeps item state for the length of a play session, across realm travel:
 * the player's bag and bank, every storage container's contents (by
 * StorageId), which placed pickups have been taken, and what the player
 * dropped in each level. Opening a level rebuilds the player, its
 * inventory component and every pickup, so without this a portal would
 * empty the bag and respawn every test item.
 *
 * Session-only: quitting the game resets it. Real persistence belongs to
 * nexus_inventory on the server (ADR-023), which the client will mirror
 * once the inventory snapshot is pushed over the network.
 */
UCLASS()
class NEXUSCORE_API UNexusItemStoreSubsystem : public UGameInstanceSubsystem
{
    GENERATED_BODY()

public:
    static UNexusItemStoreSubsystem* Get(const UObject* WorldContext);

    /** Set once a player inventory has been stored; until then the component keeps its own defaults. */
    bool bHasPlayerInventory = false;

    UPROPERTY()
    TArray<FNexusInventorySlot> Bag;

    UPROPERTY()
    TArray<FNexusBankPage> Bank;

    /** The equipped weapon (UNexusWeaponComponent), which is not in the bag, and whether it was drawn. */
    UPROPERTY()
    FNexusInventorySlot EquippedWeapon;

    bool bWeaponDrawn = false;

    /**
     * The container's slots, created on first use with Capacity slots filled
     * from Initial in order. Later calls return the stored slots whatever
     * Capacity and Initial say, so a container keeps what players left in it.
     */
    TArray<FNexusInventorySlot>& GetStorage(FName StorageId, int32 Capacity, const TArray<FNexusItemStack>& Initial);

    /** A pickup placed in a level was taken: it stays gone for the rest of the session. */
    void MarkPlacedItemTaken(const AActor* Item);
    bool IsPlacedItemTaken(const AActor* Item) const;

    /** Called for each player-dropped pickup still lying in a level when the level closes. */
    void RememberDroppedItem(const UWorld* World, const FNexusDroppedItem& Dropped);

    /** Spawns the items remembered for this level, once per level load. */
    void RestoreDroppedItems(UWorld* World);

    /** Folds 1..N filled slots into Slots: onto matching partial stacks, then empty slots. Returns what did not fit. */
    static int32 AddToSlots(TArray<FNexusInventorySlot>& Slots, UNexusItemDefinition* Item, int32 Count, int32 LoadedRounds = 0);

private:
    static FString MapKey(const UWorld* World);
    static FString ActorKey(const AActor* Actor);

    UPROPERTY()
    TMap<FName, FNexusStorageContents> Storage;

    TSet<FString> TakenPlacedItems;

    TMap<FString, TArray<FNexusDroppedItem>> DroppedByMap;

    /** Item definitions referenced only from DroppedByMap, held so they aren't garbage collected between levels. */
    UPROPERTY()
    TArray<TObjectPtr<UNexusItemDefinition>> DroppedItemRefs;

    TWeakObjectPtr<UWorld> RestoredWorld;
};
