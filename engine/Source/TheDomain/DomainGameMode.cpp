#include "DomainGameMode.h"

#include "DomainCharacter.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/OverlapResult.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerStart.h"
#include "Engine/PlayerStartPIE.h"

ADomainGameMode::ADomainGameMode()
{
    DefaultPawnClass = ADomainCharacter::StaticClass();
}

AActor* ADomainGameMode::ChoosePlayerStart_Implementation(AController* Player)
{
    APlayerStart* Fallback = nullptr;
    for (TActorIterator<APlayerStart> It(GetWorld()); It; ++It)
    {
        APlayerStart* Start = *It;
        if (Start->IsA<APlayerStartPIE>())
        {
            return Start; // "Play from Here" always wins.
        }
        if (Start->PlayerStartTag.IsNone() && !Fallback)
        {
            Fallback = Start;
        }
    }
    return Fallback ? Fallback : Super::ChoosePlayerStart_Implementation(Player);
}

namespace
{
/** Log what the pawn's colliding components would hit if moved by Delta (back onto the blocked start). */
void LogSpawnBlockers(UWorld* World, APawn* Pawn, const FVector& Delta, const FVector& StartLocation)
{
    TSet<const AActor*> Reported;
    TInlineComponentArray<UPrimitiveComponent*> Prims(Pawn);
    for (UPrimitiveComponent* Prim : Prims)
    {
        if (!Prim->IsQueryCollisionEnabled())
        {
            continue;
        }
        TArray<FOverlapResult> Hits;
        World->ComponentOverlapMulti(Hits, Prim, Prim->GetComponentLocation() + Delta, Prim->GetComponentQuat(),
                                     FComponentQueryParams(SCENE_QUERY_STAT(DomainSpawnBlockers), Pawn));
        for (const FOverlapResult& Hit : Hits)
        {
            const AActor* Blocker = Hit.GetActor();
            if (!Hit.bBlockingHit || !Blocker || Reported.Contains(Blocker))
            {
                continue;
            }
            Reported.Add(Blocker);
            const UStaticMeshComponent* MeshComp = Cast<UStaticMeshComponent>(Hit.GetComponent());
            UE_LOG(LogGameMode, Warning, TEXT("PlayerStart at %s is blocked by %s (mesh %s) at %s; move one of them."),
                   *StartLocation.ToString(), *Blocker->GetActorNameOrLabel(),
                   MeshComp ? *GetPathNameSafe(MeshComp->GetStaticMesh()) : *GetNameSafe(Hit.GetComponent()),
                   *Blocker->GetActorLocation().ToString());
        }
    }
}
} // namespace

APawn* ADomainGameMode::SpawnDefaultPawnAtTransform_Implementation(AController* NewPlayer,
                                                                   const FTransform& SpawnTransform)
{
    UWorld* World = GetWorld();
    UClass* PawnClass = GetDefaultPawnClassForController(NewPlayer);
    if (!World || !PawnClass)
    {
        return nullptr;
    }

    FActorSpawnParameters SpawnInfo;
    SpawnInfo.Instigator = GetInstigator();
    SpawnInfo.ObjectFlags |= RF_Transient;
    SpawnInfo.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButDontSpawnIfColliding;

    if (APawn* Pawn = World->SpawnActor<APawn>(PawnClass, SpawnTransform, SpawnInfo))
    {
        return Pawn;
    }

    // The start is buried in level geometry. Rather than leave the player
    // with no pawn (and no input), step upward until the pawn fits.
    for (int32 Step = 1; Step <= 20; ++Step)
    {
        FTransform Lifted = SpawnTransform;
        Lifted.AddToTranslation(FVector(0.f, 0.f, 100.f * Step));
        if (APawn* Pawn = World->SpawnActor<APawn>(PawnClass, Lifted, SpawnInfo))
        {
            LogSpawnBlockers(World, Pawn, SpawnTransform.GetLocation() - Lifted.GetLocation(),
                             SpawnTransform.GetLocation());
            UE_LOG(LogGameMode, Warning, TEXT("Spawned %s %d cm above its blocked PlayerStart."), *Pawn->GetName(),
                   100 * Step);
            return Pawn;
        }
    }

    UE_LOG(LogGameMode, Error, TEXT("No free space above PlayerStart at %s; spawning the player there anyway."),
           *SpawnTransform.GetLocation().ToString());
    SpawnInfo.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
    return World->SpawnActor<APawn>(PawnClass, SpawnTransform, SpawnInfo);
}
