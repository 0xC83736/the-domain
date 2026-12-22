#include "NexusZoneRegistry.h"

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"

DEFINE_LOG_CATEGORY_STATIC(LogNexusZone, Log, All);

UNexusZoneRegistry* UNexusZoneRegistry::Get(const UObject* WorldContext)
{
    const UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
    return World ? World->GetSubsystem<UNexusZoneRegistry>() : nullptr;
}

bool UNexusZoneRegistry::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
    return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UNexusZoneRegistry::RegisterZone(ANexusZoneVolume* Zone)
{
    if (Zone && !Zones.Contains(Zone))
    {
        Zones.Add(Zone);
        UE_LOG(LogNexusZone, Verbose, TEXT("Registered zone %s (%s)"), *Zone->ZoneId.ToString(),
               *UEnum::GetValueAsString(Zone->Kind));
    }
}

void UNexusZoneRegistry::UnregisterZone(ANexusZoneVolume* Zone)
{
    Zones.Remove(Zone);
}

ANexusZoneVolume* UNexusZoneRegistry::FindZoneAt(const FVector& WorldLocation) const
{
    ANexusZoneVolume* Best = nullptr;
    double BestVolume = TNumericLimits<double>::Max();
    for (ANexusZoneVolume* Zone : Zones)
    {
        if (Zone && Zone->ContainsPoint(WorldLocation))
        {
            const double Volume = Zone->GetVolume();
            if (Volume < BestVolume)
            {
                Best = Zone;
                BestVolume = Volume;
            }
        }
    }
    return Best;
}

TArray<ANexusZoneVolume*> UNexusZoneRegistry::GetZonesOfKind(ENexusZoneKind Kind) const
{
    TArray<ANexusZoneVolume*> Result;
    for (ANexusZoneVolume* Zone : Zones)
    {
        if (Zone && Zone->Kind == Kind)
        {
            Result.Add(Zone);
        }
    }
    return Result;
}

bool UNexusZoneRegistry::IsBuildingAllowedAt(const FVector& WorldLocation) const
{
    if (Zones.IsEmpty())
    {
        return true;
    }
    const ANexusZoneVolume* Zone = FindZoneAt(WorldLocation);
    return Zone && Zone->Kind == ENexusZoneKind::Sandbox && Zone->Rules.bAllowBuilding;
}

bool UNexusZoneRegistry::IsCombatAllowedAt(const FVector& WorldLocation) const
{
    if (Zones.IsEmpty())
    {
        return true;
    }
    const ANexusZoneVolume* Zone = FindZoneAt(WorldLocation);
    return !Zone || Zone->Rules.bAllowCombat;
}

void UNexusZoneRegistry::NotifyPortalEntered(APawn* Pawn, ANexusZoneVolume* Portal)
{
    if (!Pawn || !Portal)
    {
        return;
    }
    UE_LOG(LogNexusZone, Log, TEXT("%s entered portal %s -> %s"), *Pawn->GetName(), *Portal->ZoneId.ToString(),
           *Portal->DestinationRealm.ToString());
    OnPortalEntered.Broadcast(Pawn, Portal);
    OnPortalEnteredNative.Broadcast(Pawn, Portal);

    if (!Pawn->IsLocallyControlled() || !Pawn->IsPlayerControlled())
    {
        return;
    }
    if (Portal->DestinationMap.IsValid())
    {
        UGameplayStatics::OpenLevel(this, FName(*Portal->DestinationMap.GetLongPackageName()));
    }
    else if (GEngine)
    {
        GEngine->AddOnScreenDebugMessage(
            static_cast<uint64>(Portal->GetUniqueID()), 4.f, FColor::Cyan,
            FString::Printf(TEXT("Gate to %s: this realm is not open yet"), *Portal->DestinationRealm.ToString()));
    }
}
