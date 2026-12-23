#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "DomainGameMode.generated.h"

/**
 * Default game mode: possesses players with ADomainCharacter on spawn.
 *
 * Realm levels hold one untagged PlayerStart for players who join there, and
 * one per neighbouring realm, tagged with that realm's id, in front of the
 * gate leading back to it. Portal travel names the realm being left in the
 * URL ("L_Regolith#Concourse"), and the engine matches that tag. Without a
 * match the engine would pick any free start at random, so this game mode
 * picks an untagged one instead.
 */
UCLASS(Blueprintable)
class THEDOMAIN_API ADomainGameMode : public AGameModeBase
{
    GENERATED_BODY()

public:
    ADomainGameMode();

protected:
    virtual AActor* ChoosePlayerStart_Implementation(AController* Player) override;
};
