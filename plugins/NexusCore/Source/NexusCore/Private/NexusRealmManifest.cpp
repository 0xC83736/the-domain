#include "NexusRealmManifest.h"

#include "Engine/AssetManager.h"

UNexusRealmManifest* UNexusRealmManifest::FindByRealmId(FName RealmId)
{
    if (RealmId.IsNone() || !UAssetManager::IsInitialized())
    {
        return nullptr;
    }
    // Manifests are scanned as primary assets (see DefaultGame.ini), which
    // also makes sure they are cooked into packaged builds.
    TArray<FAssetData> Assets;
    UAssetManager::Get().GetPrimaryAssetDataList(FPrimaryAssetType(StaticClass()->GetFName()), Assets);
    for (const FAssetData& Asset : Assets)
    {
        FName Value;
        if (Asset.GetTagValue(GET_MEMBER_NAME_CHECKED(UNexusRealmManifest, RealmId), Value) && Value == RealmId)
        {
            return Cast<UNexusRealmManifest>(Asset.GetAsset());
        }
    }
    return nullptr;
}
