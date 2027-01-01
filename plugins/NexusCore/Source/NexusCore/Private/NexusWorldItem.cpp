#include "NexusWorldItem.h"

#include "Components/BoxComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "NexusInventoryComponent.h"
#include "NexusItemDefinition.h"
#include "NexusItemStoreSubsystem.h"

#define LOCTEXT_NAMESPACE "NexusItem"

ANexusWorldItem::ANexusWorldItem()
{
    PrimaryActorTick.bCanEverTick = false;

    Body = CreateDefaultSubobject<UBoxComponent>(TEXT("Body"));
    Body->SetBoxExtent(FVector(10.f));
    Body->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
    Body->SetCollisionObjectType(ECC_PhysicsBody);
    Body->SetCollisionResponseToAllChannels(ECR_Block);
    // Players walk through pickups instead of kicking them about or tripping on them,
    // and the third-person camera doesn't snap in when one is between it and the player.
    Body->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);
    Body->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
    Body->BodyInstance.LinearDamping = 0.6f;
    Body->BodyInstance.AngularDamping = 1.5f;
    Body->SetCanEverAffectNavigation(false);
    RootComponent = Body;

    Mesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Mesh"));
    Mesh->SetupAttachment(Body);
    Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Mesh->SetCanEverAffectNavigation(false);

    Glow = CreateDefaultSubobject<UPointLightComponent>(TEXT("Glow"));
    Glow->SetupAttachment(Body);
    Glow->SetRelativeLocation(FVector(0.f, 0.f, 25.f));
    Glow->SetIntensityUnits(ELightUnits::Candelas);
    Glow->SetIntensity(1.2f);
    Glow->SetAttenuationRadius(80.f);
    Glow->SetCastShadows(false);
    Glow->SetUsingAbsoluteRotation(true); // stays above the item however it lands
}

ANexusWorldItem* ANexusWorldItem::SpawnDropped(UWorld* World, UNexusItemDefinition* InItem, int32 InCount,
                                               const FTransform& Transform, const FVector& Velocity, int32 InLoadedRounds)
{
    if (!World || !InItem || InCount <= 0)
    {
        return nullptr;
    }
    ANexusWorldItem* Dropped = World->SpawnActorDeferred<ANexusWorldItem>(
        StaticClass(), Transform, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
    if (!Dropped)
    {
        return nullptr;
    }
    Dropped->Item = InItem;
    Dropped->Count = InCount;
    Dropped->LoadedRounds = InLoadedRounds;
    Dropped->bSimulatePhysics = true;
    Dropped->bDroppedByPlayer = true;
    Dropped->FinishSpawning(Transform);
    Dropped->Body->SetPhysicsLinearVelocity(Velocity);
    return Dropped;
}

void ANexusWorldItem::OnConstruction(const FTransform& Transform)
{
    Super::OnConstruction(Transform);
    ApplyItem(); // so placed items show their mesh in the editor too
}

void ANexusWorldItem::ApplyItem()
{
    UStaticMesh* StaticMesh = Item ? Item->WorldMesh.LoadSynchronous() : nullptr;
    Mesh->SetStaticMesh(StaticMesh);
    const float Scale = Item ? Item->WorldScale : 1.f;
    Mesh->SetRelativeScale3D(FVector(Scale));

    FVector Extent(10.f);
    FVector Centre = FVector::ZeroVector;
    if (StaticMesh)
    {
        const FBox Bounds = StaticMesh->GetBoundingBox();
        Centre = Bounds.GetCenter() * Scale;
        Extent = (Bounds.GetExtent() * Scale).ComponentMax(FVector(3.f));
    }
    Body->SetBoxExtent(Extent, false);
    // The mesh's pivot need not be its centre: centre it in the box.
    Mesh->SetRelativeLocation(-Centre);

    const FLinearColor Colour =
        UNexusInventoryComponent::RarityColorOf(Item ? Item->Rarity : ENexusItemRarity::Common);
    Glow->SetLightColor(Colour);
    Glow->SetRelativeLocation(FVector(0.f, 0.f, Extent.Z + 20.f));
}

void ANexusWorldItem::BeginPlay()
{
    Super::BeginPlay();
    if (!bDroppedByPlayer)
    {
        if (const UNexusItemStoreSubsystem* Store = UNexusItemStoreSubsystem::Get(this);
            Store && Store->IsPlacedItemTaken(this))
        {
            bTaken = true;
            Destroy();
            return;
        }
    }
    ApplyItem();
    // Not in the constructor: setting a mass reads the physical material, which the CDO can't yet.
    Body->SetMassOverrideInKg(NAME_None, 2.f, true);
    Body->SetSimulatePhysics(bSimulatePhysics && Item != nullptr);
}

void ANexusWorldItem::EndPlay(const EEndPlayReason::Type Reason)
{
    if (bDroppedByPlayer && !bTaken && Reason == EEndPlayReason::LevelTransition)
    {
        if (UNexusItemStoreSubsystem* Store = UNexusItemStoreSubsystem::Get(this))
        {
            FNexusDroppedItem Dropped;
            Dropped.Item = Item;
            Dropped.Count = Count;
            Dropped.LoadedRounds = LoadedRounds;
            Dropped.Transform = GetActorTransform();
            Store->RememberDroppedItem(GetWorld(), Dropped);
        }
    }
    Super::EndPlay(Reason);
}

FText ANexusWorldItem::GetInteractPrompt(const APawn* User) const
{
    if (!Item || bTaken)
    {
        return FText::GetEmpty();
    }
    if (Count > 1)
    {
        return FText::Format(LOCTEXT("PickUpStack", "Pick up {0} x{1}"), Item->DisplayName, Count);
    }
    return FText::Format(LOCTEXT("PickUp", "Pick up {0}"), Item->DisplayName);
}

void ANexusWorldItem::Interact(APawn* User)
{
    UNexusInventoryComponent* Inventory = User ? User->FindComponentByClass<UNexusInventoryComponent>() : nullptr;
    if (!Item || bTaken || !Inventory)
    {
        return;
    }
    const int32 Left = Inventory->AddItem(Item, Count, LoadedRounds);
    if (Left > 0)
    {
        Count = Left; // the rest stays on the floor
        return;
    }
    bTaken = true;
    if (!bDroppedByPlayer)
    {
        if (UNexusItemStoreSubsystem* Store = UNexusItemStoreSubsystem::Get(this))
        {
            Store->MarkPlacedItemTaken(this);
        }
    }
    Destroy();
}

#undef LOCTEXT_NAMESPACE
