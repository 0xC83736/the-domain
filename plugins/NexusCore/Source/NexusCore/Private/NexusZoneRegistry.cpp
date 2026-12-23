#include "NexusZoneRegistry.h"

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/WorldSettings.h"
#include "Kismet/GameplayStatics.h"
#include "NexusRealmInfo.h"
#include "NexusRealmManifest.h"
#include "PhysicsEngine/PhysicsSettings.h"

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

void UNexusZoneRegistry::OnWorldBeginPlay(UWorld& InWorld)
{
    Super::OnWorldBeginPlay(InWorld);

    ANexusRealmInfo* Info = nullptr;
    for (TActorIterator<ANexusRealmInfo> It(&InWorld); It; ++It)
    {
        if (Info)
        {
            UE_LOG(LogNexusZone, Warning, TEXT("%s has more than one Nexus Realm Info; using %s"),
                   *InWorld.GetMapName(), *Info->GetName());
            break;
        }
        Info = *It;
    }
    if (Info && Info->Manifest)
    {
        ApplyRealm(InWorld, Info->Manifest);
    }
}

void UNexusZoneRegistry::Deinitialize()
{
    if (UWorld* World = GetWorld(); World && ActorSpawnedHandle.IsValid())
    {
        World->RemoveOnActorSpawnedHandler(ActorSpawnedHandle);
    }
    ActorSpawnedHandle.Reset();
    Super::Deinitialize();
}

void UNexusZoneRegistry::ApplyRealm(UWorld& InWorld, UNexusRealmManifest* Manifest)
{
    Realm = Manifest;

    // World gravity: GetGravityZ caches GlobalGravityZ into WorldGravityZ
    // when bWorldGravitySet is clear, and character movement and the physics
    // scene both read it from there.
    if (AWorldSettings* Settings = InWorld.GetWorldSettings())
    {
        Settings->bGlobalGravitySet = true;
        Settings->GlobalGravityZ = UPhysicsSettings::Get()->DefaultGravityZ * Manifest->GravityScale;
        Settings->bWorldGravitySet = false;
        Settings->GetGravityZ();
    }

    if (Manifest->LightingPreset)
    {
        Manifest->LightingPreset->ApplyToWorld(&InWorld);
    }

    // Characters already spawned (players can be spawned before begin play),
    // then every one spawned from now on.
    for (TActorIterator<ACharacter> It(&InWorld); It; ++It)
    {
        ApplyRealmToCharacter(*It);
    }
    ActorSpawnedHandle = InWorld.AddOnActorSpawnedHandler(
        FOnActorSpawned::FDelegate::CreateUObject(this, &UNexusZoneRegistry::HandleActorSpawned));

    UE_LOG(LogNexusZone, Log, TEXT("%s: realm %s, gravity %.0f cm/s^2"), *InWorld.GetMapName(),
           *Manifest->RealmId.ToString(), InWorld.GetGravityZ());
}

void UNexusZoneRegistry::ApplyRealmToCharacter(ACharacter* Character) const
{
    UCharacterMovementComponent* Move = Character && Realm ? Character->GetCharacterMovement() : nullptr;
    if (!Move)
    {
        return;
    }
    Move->JumpZVelocity *= Realm->JumpVelocityScale;
    if (Realm->AirControl >= 0.f)
    {
        Move->AirControl = Realm->AirControl;
    }
}

void UNexusZoneRegistry::HandleActorSpawned(AActor* Actor)
{
    ApplyRealmToCharacter(Cast<ACharacter>(Actor));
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
    if (Zones.IsEmpty() && !Realm)
    {
        return true;
    }
    const ANexusZoneVolume* Zone = FindZoneAt(WorldLocation);
    return Zone && Zone->Kind == ENexusZoneKind::Sandbox && Zone->Rules.bAllowBuilding;
}

bool UNexusZoneRegistry::IsCombatAllowedAt(const FVector& WorldLocation) const
{
    if (Zones.IsEmpty() && !Realm)
    {
        return true;
    }
    if (const ANexusZoneVolume* Zone = FindZoneAt(WorldLocation))
    {
        return Zone->Rules.bAllowCombat;
    }
    return !Realm || Realm->DefaultRules.bAllowCombat;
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

    if (bTravelPending || !Pawn->IsLocallyControlled() || !Pawn->IsPlayerControlled())
    {
        return;
    }

    // An explicit map on the portal wins; otherwise the destination realm's
    // manifest says where it lives.
    FString MapName;
    if (Portal->DestinationMap.IsValid())
    {
        MapName = Portal->DestinationMap.GetLongPackageName();
    }
    else if (const UNexusRealmManifest* Destination = UNexusRealmManifest::FindByRealmId(Portal->DestinationRealm))
    {
        if (!Destination->Map.IsNull())
        {
            MapName = Destination->Map.GetLongPackageName();
        }
    }

    if (MapName.IsEmpty())
    {
        if (GEngine)
        {
            GEngine->AddOnScreenDebugMessage(
                static_cast<uint64>(Portal->GetUniqueID()), 4.f, FColor::Cyan,
                FString::Printf(TEXT("Gate to %s: this realm is not open yet"),
                                *Portal->DestinationRealm.ToString()));
        }
        return;
    }

    // The URL's portal (after '#') names the realm being left. The game mode
    // spawns the player at the destination's PlayerStart tagged with it,
    // which stands in front of the gate leading back here.
    FString URL = MapName;
    if (Realm && !Realm->RealmId.IsNone())
    {
        URL += TEXT("#") + Realm->RealmId.ToString();
    }
    UE_LOG(LogNexusZone, Log, TEXT("Travelling to %s"), *URL);
    bTravelPending = true;
    UGameplayStatics::OpenLevel(this, FName(*URL));
}
