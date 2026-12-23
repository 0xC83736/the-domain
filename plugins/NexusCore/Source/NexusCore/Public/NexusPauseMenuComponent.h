#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "NexusInputLabels.h"
#include "NexusPauseMenuComponent.generated.h"

class SWidget;
class UInputMappingContext;
class ULocalPlayer;

/**
 * UNexusPauseMenuComponent
 *
 * The pause menu, for the local player's pawn. Opening it pauses the game
 * when playing alone; connected to a realm server (UNexusNetSubsystem) the
 * world keeps running, and only the player's movement and look input stop.
 * It shows:
 *  - Resume;
 *  - Avatar, which opens the avatar editor (UNexusAvatarComponent);
 *  - Account, to sign in to the gateway (UNexusGatewaySubsystem): make an
 *    account or sign in, see who you are and which realm server you're
 *    on, sign out;
 *  - Controls, every action in Controls and its keys;
 *  - Return to <home realm>, hidden when already there;
 *  - Quit Game.
 * Escape, the gamepad's Start or B button, or Resume close it. Mouse,
 * keyboard and gamepad all work (Slate navigation).
 */
UCLASS(ClassGroup = (Nexus), meta = (BlueprintSpawnableComponent))
class NEXUSCORE_API UNexusPauseMenuComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    /** The mapping context the controls page lists. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Pause Menu")
    TObjectPtr<UInputMappingContext> Controls;

    /** Realm "Return to ..." travels to. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Pause Menu")
    FName HomeRealm = TEXT("Concourse");

    UFUNCTION(BlueprintCallable, Category = "Pause Menu")
    void Open();

    /** Closes the menu and resumes the game. */
    UFUNCTION(BlueprintCallable, Category = "Pause Menu")
    void Close();

    UFUNCTION(BlueprintCallable, Category = "Pause Menu")
    void Toggle();

    UFUNCTION(BlueprintPure, Category = "Pause Menu")
    bool IsOpen() const { return MenuWidget.IsValid(); }

    /** Switches between the main page and the controls page. */
    UFUNCTION(BlueprintCallable, Category = "Pause Menu")
    void ShowControls(bool bShow);

    UFUNCTION(BlueprintPure, Category = "Pause Menu")
    bool IsShowingControls() const { return bShowingControls; }

    /** Switches between the main page and the account page. */
    UFUNCTION(BlueprintCallable, Category = "Pause Menu")
    void ShowAccount(bool bShow);

    UFUNCTION(BlueprintPure, Category = "Pause Menu")
    bool IsShowingAccount() const { return bShowingAccount; }

    /** Back to the main page from the controls or account page; false if already there. */
    bool ShowMainPage();

    /** Closes the menu and opens the avatar editor. */
    UFUNCTION(BlueprintCallable, Category = "Pause Menu")
    void OpenAvatar();

    /** True when HomeRealm has a map and the player is somewhere else. */
    UFUNCTION(BlueprintPure, Category = "Pause Menu")
    bool CanReturnHome() const;

    /** Whether opening the menu now would pause the world: only when not connected to a realm server. */
    UFUNCTION(BlueprintPure, Category = "Pause Menu")
    bool WouldPauseWorld() const;

    /** Closes the menu and travels to HomeRealm's arrival point. */
    UFUNCTION(BlueprintCallable, Category = "Pause Menu")
    void ReturnHome();

    UFUNCTION(BlueprintCallable, Category = "Pause Menu")
    void QuitGame();

    /** HomeRealm's display name. */
    FText GetHomeName() const;

    /** The controls page's rows. */
    TArray<FNexusControlRow> GetControlRows() const { return FNexusInputLabels::Rows(Controls); }

protected:
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
    bool IsLocalPlayerPawn() const;
    APlayerController* GetPC() const;
    void RebuildPage();
    TSharedRef<SWidget> MakeAccountPage(TSharedPtr<SWidget>& OutFocus);

    TSharedPtr<SWidget> MenuWidget;
    TWeakObjectPtr<ULocalPlayer> WidgetPlayer;
    bool bShowingControls = false;
    bool bShowingAccount = false;
    /** Whether opening paused the world (offline) or only stopped input (online). */
    bool bPausedWorld = false;
};
