#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "NexusInteractable.h"
#include "NexusItemStoreSubsystem.h"
#include "NexusStorageContainer.generated.h"

class UPointLightComponent;
class UStaticMeshComponent;

/**
 * ANexusStorageContainer
 *
 * A crate, locker or terminal that holds items. Interact opens the
 * inventory panel with the container's slots beside the bag, using the
 * same click-to-select / click-to-destination moves as the bank. Its slots
 * live in UNexusItemStoreSubsystem under StorageId, so two containers with
 * the same id share contents (a bank terminal in every realm), and the
 * contents survive leaving the level.
 */
UCLASS(ClassGroup = (Nexus))
class NEXUSCORE_API ANexusStorageContainer : public AActor, public INexusInteractable
{
    GENERATED_BODY()

public:
    ANexusStorageContainer();

    /** Containers sharing an id share contents. Empty: the actor's own name in its level. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Storage")
    FName StorageId;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Storage")
    FText DisplayName;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Storage", meta = (ClampMin = "1", ClampMax = "30"))
    int32 Capacity = 30;

    /** What it holds the first time anyone opens it this session. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Storage")
    TArray<FNexusItemStack> InitialContents;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Storage")
    TObjectPtr<UStaticMeshComponent> Mesh;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Storage")
    TObjectPtr<UPointLightComponent> Glow;

    /** The container's slots (created on first use). */
    TArray<FNexusInventorySlot>* GetSlots();

    FText GetTitle() const;

    virtual FText GetInteractPrompt(const APawn* User) const override;
    virtual void Interact(APawn* User) override;

private:
    FName ResolvedId() const;
};
