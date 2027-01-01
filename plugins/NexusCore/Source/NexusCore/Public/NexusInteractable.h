#pragma once

#include "CoreMinimal.h"
#include "UObject/Interface.h"
#include "NexusInteractable.generated.h"

class APawn;

UINTERFACE(meta = (CannotImplementInterfaceInBlueprint))
class NEXUSCORE_API UNexusInteractable : public UInterface
{
    GENERATED_BODY()
};

/**
 * Something the player can use with the interact key (IA_Interact: E):
 * a world pickup, a storage container. The player character looks for one
 * under the crosshair (or close in front of it), shows GetInteractPrompt
 * on the HUD and calls Interact when the key is pressed.
 */
class NEXUSCORE_API INexusInteractable
{
    GENERATED_BODY()

public:
    /** The verb and target, e.g. "Pick up M1911 Pistol". Empty: nothing to do right now. */
    virtual FText GetInteractPrompt(const APawn* User) const = 0;

    virtual void Interact(APawn* User) = 0;
};
