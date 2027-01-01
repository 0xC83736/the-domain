#include "NexusItemStoreSubsystem.h"

#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "NexusItemDefinition.h"
#include "NexusWorldItem.h"

UNexusItemStoreSubsystem* UNexusItemStoreSubsystem::Get(const UObject* WorldContext)
{
    const UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
    const UGameInstance* GI = World ? World->GetGameInstance() : nullptr;
    return GI ? GI->GetSubsystem<UNexusItemStoreSubsystem>() : nullptr;
}

TArray<FNexusInventorySlot>& UNexusItemStoreSubsystem::GetStorage(FName StorageId, int32 Capacity,
                                                                   const TArray<FNexusItemStack>& Initial)
{
    if (FNexusStorageContents* Found = Storage.Find(StorageId))
    {
        return Found->Slots;
    }
    FNexusStorageContents& Contents = Storage.Add(StorageId);
    Contents.Slots.SetNum(FMath::Max(1, Capacity));
    for (const FNexusItemStack& Stack : Initial)
    {
        AddToSlots(Contents.Slots, Stack.Item, Stack.Count);
    }
    return Contents.Slots;
}

int32 UNexusItemStoreSubsystem::AddToSlots(TArray<FNexusInventorySlot>& Slots, UNexusItemDefinition* Item, int32 Count,
                                             int32 LoadedRounds)
{
    if (!Item || Count <= 0)
    {
        return 0;
    }
    const int32 Limit = Item->StackLimit();
    int32 Left = Count;
    if (Limit > 1)
    {
        for (FNexusInventorySlot& Slot : Slots)
        {
            if (Left > 0 && Slot.bOccupied && Slot.Item == Item && Slot.StackCount < Limit)
            {
                const int32 Add = FMath::Min(Left, Limit - Slot.StackCount);
                Slot.StackCount += Add;
                Left -= Add;
            }
        }
    }
    for (FNexusInventorySlot& Slot : Slots)
    {
        if (Left > 0 && !Slot.bOccupied)
        {
            const int32 Add = FMath::Min(Left, Limit);
            Slot.bOccupied = true;
            Slot.Item = Item;
            Slot.ItemName = Item->DisplayName;
            Slot.Rarity = Item->Rarity;
            Slot.StackCount = Add;
            Slot.LoadedRounds = Limit > 1 ? 0 : LoadedRounds;
            Left -= Add;
        }
    }
    return Left;
}

FString UNexusItemStoreSubsystem::MapKey(const UWorld* World)
{
    return World ? UWorld::RemovePIEPrefix(World->GetOutermost()->GetName()) : FString();
}

FString UNexusItemStoreSubsystem::ActorKey(const AActor* Actor)
{
    return Actor ? MapKey(Actor->GetWorld()) + TEXT(":") + Actor->GetFName().ToString() : FString();
}

void UNexusItemStoreSubsystem::MarkPlacedItemTaken(const AActor* Item)
{
    TakenPlacedItems.Add(ActorKey(Item));
}

bool UNexusItemStoreSubsystem::IsPlacedItemTaken(const AActor* Item) const
{
    return TakenPlacedItems.Contains(ActorKey(Item));
}

void UNexusItemStoreSubsystem::RememberDroppedItem(const UWorld* World, const FNexusDroppedItem& Dropped)
{
    if (Dropped.Item)
    {
        DroppedByMap.FindOrAdd(MapKey(World)).Add(Dropped);
        DroppedItemRefs.AddUnique(Dropped.Item);
    }
}

void UNexusItemStoreSubsystem::RestoreDroppedItems(UWorld* World)
{
    if (!World || RestoredWorld.Get() == World)
    {
        return;
    }
    RestoredWorld = World;
    TArray<FNexusDroppedItem> Items;
    if (!DroppedByMap.RemoveAndCopyValue(MapKey(World), Items))
    {
        return;
    }
    for (const FNexusDroppedItem& Dropped : Items)
    {
        // Spawned live (not deferred) and lifted a little, so physics settles them back onto the floor.
        FTransform T = Dropped.Transform;
        T.AddToTranslation(FVector(0.f, 0.f, 10.f));
        ANexusWorldItem::SpawnDropped(World, Dropped.Item, Dropped.Count, T, FVector::ZeroVector, Dropped.LoadedRounds);
    }
}
