#include "NexusStorageContainer.h"

#include "Components/PointLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "NexusInventoryComponent.h"

#define LOCTEXT_NAMESPACE "NexusItem"

ANexusStorageContainer::ANexusStorageContainer()
{
    PrimaryActorTick.bCanEverTick = false;

    Mesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Mesh"));
    Mesh->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
    RootComponent = Mesh;

    Glow = CreateDefaultSubobject<UPointLightComponent>(TEXT("Glow"));
    Glow->SetupAttachment(Mesh);
    Glow->SetRelativeLocation(FVector(0.f, 0.f, 150.f));
    Glow->SetIntensityUnits(ELightUnits::Candelas);
    Glow->SetIntensity(15.f);
    Glow->SetAttenuationRadius(300.f);
    Glow->SetLightColor(FLinearColor(0.3f, 0.85f, 1.f));
    Glow->SetCastShadows(false);
}

FName ANexusStorageContainer::ResolvedId() const
{
    return StorageId.IsNone() ? GetFName() : StorageId;
}

TArray<FNexusInventorySlot>* ANexusStorageContainer::GetSlots()
{
    UNexusItemStoreSubsystem* Store = UNexusItemStoreSubsystem::Get(this);
    return Store ? &Store->GetStorage(ResolvedId(), Capacity, InitialContents) : nullptr;
}

FText ANexusStorageContainer::GetTitle() const
{
    return DisplayName.IsEmpty() ? LOCTEXT("Storage", "Storage") : DisplayName;
}

FText ANexusStorageContainer::GetInteractPrompt(const APawn* User) const
{
    return FText::Format(LOCTEXT("OpenStorage", "Open {0}"), GetTitle());
}

void ANexusStorageContainer::Interact(APawn* User)
{
    if (UNexusInventoryComponent* Inventory = User ? User->FindComponentByClass<UNexusInventoryComponent>() : nullptr)
    {
        Inventory->OpenStorage(this);
    }
}

#undef LOCTEXT_NAMESPACE
