#include "DomainGameMode.h"

#include "DomainCharacter.h"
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
