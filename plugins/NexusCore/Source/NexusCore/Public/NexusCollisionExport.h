#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "NexusCollisionExport.generated.h"

/**
 * UNexusCollisionExport
 *
 * Writes a level's static collision for the headless realm server, which
 * can't load Unreal levels (ADR-012). Every static mesh that blocks pawns
 * contributes its simple collision, in world space: boxes, spheres and
 * capsules where the transform keeps them so, convex hulls otherwise.
 * Pawns and sandbox zones are left out: the server has the voxels.
 *
 * The output is deterministic JSON (sorted by actor, rounded to 0.01 cm),
 * written to core/nexus_server/realms/<Realm>.collision.json by
 * tools/setup/export_collision.py. The UE test TheDomain.Net.CollisionFiles
 * fails when a level and its file drift apart.
 */
UCLASS()
class NEXUSCORE_API UNexusCollisionExport : public UBlueprintFunctionLibrary
{
    GENERATED_BODY()

public:
    /** The collision file's text for World's level. Skipped lists components whose collision can't be exported. */
    static FString ExportWorld(UWorld* World, const FString& Realm, TArray<FString>* Skipped = nullptr);

    /** Writes ExportWorld's text to Path. False if it can't be written. */
    UFUNCTION(BlueprintCallable, Category = "Nexus|Net")
    static bool WriteWorldCollision(UObject* WorldContext, const FString& Realm, const FString& Path);

    /** The full path of a realm's collision file in the repository. */
    UFUNCTION(BlueprintPure, Category = "Nexus|Net")
    static FString CollisionFilePath(const FString& Realm);
};
