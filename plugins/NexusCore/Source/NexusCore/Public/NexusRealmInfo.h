#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Info.h"
#include "NexusRealmInfo.generated.h"

class UNexusRealmManifest;

/**
 * ANexusRealmInfo
 *
 * Place one in a realm's level to say which realm it is. UNexusZoneRegistry
 * reads it when play starts and applies the manifest: gravity, character
 * physics and the realm's default rules.
 */
UCLASS(ClassGroup = (Nexus), meta = (DisplayName = "Nexus Realm Info"))
class NEXUSCORE_API ANexusRealmInfo : public AInfo
{
    GENERATED_BODY()

public:
    ANexusRealmInfo();

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Nexus|Realm")
    TObjectPtr<UNexusRealmManifest> Manifest;
};
