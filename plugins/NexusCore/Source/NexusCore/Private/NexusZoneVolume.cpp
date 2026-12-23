#include "NexusZoneVolume.h"

#include "Components/BoxComponent.h"
#include "GameFramework/Pawn.h"
#include "NexusRealmManifest.h"
#include "NexusZoneRegistry.h"

ANexusZoneVolume::ANexusZoneVolume()
{
    PrimaryActorTick.bCanEverTick = false;

    Bounds = CreateDefaultSubobject<UBoxComponent>(TEXT("Bounds"));
    Bounds->SetBoxExtent(FVector(500.0));
    Bounds->SetCollisionProfileName(UCollisionProfile::CustomCollisionProfileName);
    Bounds->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
    Bounds->SetCollisionResponseToAllChannels(ECR_Ignore);
    Bounds->SetCollisionResponseToChannel(ECC_Pawn, ECR_Overlap);
    Bounds->SetGenerateOverlapEvents(true);
    Bounds->SetCanEverAffectNavigation(false);
    Bounds->ShapeColor = FColor(80, 220, 255);
    Bounds->SetLineThickness(4.f);
    Bounds->SetHiddenInGame(true);
    RootComponent = Bounds;

#if WITH_EDITORONLY_DATA
    // Zones are gameplay rules, not scenery: keep them loaded wherever the
    // player is, or World Partition streaming would make rules flicker.
    bIsSpatiallyLoaded = false;
#endif
}

namespace
{
FText RealmName(FName RealmId)
{
    if (const UNexusRealmManifest* Manifest = UNexusRealmManifest::FindByRealmId(RealmId))
    {
        if (!Manifest->DisplayName.IsEmpty())
        {
            return Manifest->DisplayName;
        }
    }
    return FText::FromName(RealmId);
}
} // namespace

FText ANexusZoneVolume::GetDisplayName() const
{
    if (!DisplayName.IsEmpty())
    {
        return DisplayName;
    }
    if (Kind == ENexusZoneKind::Portal && !DestinationRealm.IsNone())
    {
        return FText::Format(NSLOCTEXT("Nexus", "GateTo", "Gate to {0}"), RealmName(DestinationRealm));
    }
    if (const UNexusZoneRegistry* Registry = UNexusZoneRegistry::Get(this))
    {
        if (const UNexusRealmManifest* Realm = Registry->GetRealm(); Realm && Realm->RealmId == ZoneId)
        {
            return Realm->DisplayName.IsEmpty() ? FText::FromName(ZoneId) : Realm->DisplayName;
        }
    }
    // "Regolith.DigSite" -> "Dig Site".
    FString Id = ZoneId.ToString();
    int32 Dot;
    if (Id.FindLastChar(TEXT('.'), Dot))
    {
        Id.RightChopInline(Dot + 1);
    }
    return FText::FromString(FName::NameToDisplayString(Id, false));
}

bool ANexusZoneVolume::ContainsPoint(const FVector& WorldLocation) const
{
    if (!Bounds)
    {
        return false;
    }
    // The box extent is in component space, so test the point there; this
    // handles rotation and non-uniform scale.
    const FVector Local = Bounds->GetComponentTransform().InverseTransformPosition(WorldLocation);
    const FVector Extent = Bounds->GetUnscaledBoxExtent();
    return FMath::Abs(Local.X) <= Extent.X && FMath::Abs(Local.Y) <= Extent.Y && FMath::Abs(Local.Z) <= Extent.Z;
}

double ANexusZoneVolume::GetVolume() const
{
    if (!Bounds)
    {
        return 0.0;
    }
    const FVector Size = Bounds->GetScaledBoxExtent() * 2.0;
    return Size.X * Size.Y * Size.Z;
}

void ANexusZoneVolume::BeginPlay()
{
    Super::BeginPlay();
    if (UNexusZoneRegistry* Registry = UNexusZoneRegistry::Get(this))
    {
        Registry->RegisterZone(this);
    }
    if (Kind == ENexusZoneKind::Portal)
    {
        Bounds->OnComponentBeginOverlap.AddDynamic(this, &ANexusZoneVolume::HandleBeginOverlap);
    }
}

void ANexusZoneVolume::EndPlay(const EEndPlayReason::Type Reason)
{
    if (UNexusZoneRegistry* Registry = UNexusZoneRegistry::Get(this))
    {
        Registry->UnregisterZone(this);
    }
    Super::EndPlay(Reason);
}

void ANexusZoneVolume::HandleBeginOverlap(UPrimitiveComponent* /*OverlappedComp*/, AActor* Other,
                                          UPrimitiveComponent* /*OtherComp*/, int32 /*OtherBodyIndex*/,
                                          bool /*bFromSweep*/, const FHitResult& /*Sweep*/)
{
    APawn* Pawn = Cast<APawn>(Other);
    if (!Pawn)
    {
        return;
    }
    if (UNexusZoneRegistry* Registry = UNexusZoneRegistry::Get(this))
    {
        Registry->NotifyPortalEntered(Pawn, this);
    }
}
