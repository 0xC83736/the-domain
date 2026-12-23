#include "NexusRealmInfo.h"

ANexusRealmInfo::ANexusRealmInfo()
{
#if WITH_EDITORONLY_DATA
    // Realm-wide settings must be present wherever the player is.
    bIsSpatiallyLoaded = false;
#endif
}
