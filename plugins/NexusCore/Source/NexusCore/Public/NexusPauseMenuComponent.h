#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "InputCoreTypes.h"
#include "NexusInputLabels.h"
#include "NexusPauseMenuComponent.generated.h"

class SWidget;
class UInputAction;
class UInputMappingContext;
class ULocalPlayer;
class USoundClass;
class USoundMix;

/** A player-chosen key for one action, stored so it survives a RebuildPage. See UNexusPauseMenuComponent's class comment for what this does and doesn't do yet. */
USTRUCT(BlueprintType)
struct NEXUSCORE_API FNexusKeyOverride
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Settings")
    TObjectPtr<UInputAction> Action;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Settings")
    FKey Key;
};

/**
 * UNexusPauseMenuComponent
 *
 * The pause menu, for the local player's pawn. Opening it pauses the game
 * when playing alone; connected to a realm server (UNexusNetSubsystem) the
 * world keeps running, and only the player's movement and look input stop.
 * Laid out like the Pause Menu board, a rail of entries beside their page:
 *  - Resume, with where you are, your level, Shards, Skill Points and
 *    playtime beside it;
 *  - Avatar, which opens the avatar editor (UNexusAvatarComponent);
 *  - Account, to sign in to the gateway (UNexusGatewaySubsystem): make an
 *    account or sign in, see who you are and which realm server you're
 *    on, sign out;
 *  - Controls, every action in Controls and its keys, each with a
 *    Rebind button (KeyOverrides);
 *  - Audio, Master/Music/SFX/Voice volume sliders;
 *  - Display, HUD scale, a colorblind-safe palette toggle and Reduce
 *    Motion;
 *  - Return to <home realm>, hidden when already there;
 *  - Quit Game.
 * Escape, the gamepad's Start or B button, or Resume close it. Mouse,
 * keyboard and gamepad all work (Slate navigation).
 *
 * Rebinding note: a chosen key is added as an *additional* trigger for
 * the action (via a small runtime-only override UInputMappingContext
 * this component owns and layers at high priority) rather than
 * replacing Controls' own default key, because actually replacing a
 * binding safely needs either mutating the shared Controls asset
 * in place (which every other player/session using that same asset
 * instance would also see) or UE5's official Player-Mappable-Key-
 * Settings system, which needs each UInputAction asset configured
 * for it first — a content change outside this pass. So the default
 * key keeps working alongside whatever the player rebinds to; that's
 * the one honest limitation of this first pass, not an oversight.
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

    /** Switches between the main page and the audio page. */
    UFUNCTION(BlueprintCallable, Category = "Pause Menu")
    void ShowAudio(bool bShow);

    UFUNCTION(BlueprintPure, Category = "Pause Menu")
    bool IsShowingAudio() const { return bShowingAudio; }

    /** Switches between the main page and the display (UI) page. */
    UFUNCTION(BlueprintCallable, Category = "Pause Menu")
    void ShowDisplaySettings(bool bShow);

    UFUNCTION(BlueprintPure, Category = "Pause Menu")
    bool IsShowingDisplaySettings() const { return bShowingDisplay; }

    /** Back to the main page from any sub-page; false if already there. */
    bool ShowMainPage();

    // --- Keybinds (see the class comment's "Rebinding note") ---

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Settings|Keybinds")
    TArray<FNexusKeyOverride> KeyOverrides;

    /** Adds/replaces NewKey as Action's override and applies it live (see the class comment). */
    UFUNCTION(BlueprintCallable, Category = "Settings|Keybinds")
    void SetKeyOverride(UInputAction* Action, FKey NewKey);

    UFUNCTION(BlueprintCallable, Category = "Settings|Keybinds")
    void ResetKeyOverride(UInputAction* Action);

    /** The override's key name if one exists for Action, else empty — the Controls page shows both this and the default key. */
    UFUNCTION(BlueprintPure, Category = "Settings|Keybinds")
    FText GetOverrideKeyLabel(const UInputAction* Action) const;

    // --- Audio ---

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Settings|Audio")
    TObjectPtr<USoundMix> AudioMix;

    /** Left null, a volume is only stored, not applied — assign these in the pawn/menu's Blueprint once the project has its sound classes. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Settings|Audio")
    TObjectPtr<USoundClass> MasterSoundClass;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Settings|Audio")
    TObjectPtr<USoundClass> MusicSoundClass;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Settings|Audio")
    TObjectPtr<USoundClass> SfxSoundClass;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Settings|Audio")
    TObjectPtr<USoundClass> VoiceSoundClass;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Settings|Audio", meta = (ClampMin = "0", ClampMax = "1"))
    float MasterVolume = 1.f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Settings|Audio", meta = (ClampMin = "0", ClampMax = "1"))
    float MusicVolume = 1.f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Settings|Audio", meta = (ClampMin = "0", ClampMax = "1"))
    float SfxVolume = 1.f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Settings|Audio", meta = (ClampMin = "0", ClampMax = "1"))
    float VoiceVolume = 1.f;

    UFUNCTION(BlueprintCallable, Category = "Settings|Audio")
    void SetMasterVolume(float Volume);

    UFUNCTION(BlueprintCallable, Category = "Settings|Audio")
    void SetMusicVolume(float Volume);

    UFUNCTION(BlueprintCallable, Category = "Settings|Audio")
    void SetSfxVolume(float Volume);

    UFUNCTION(BlueprintCallable, Category = "Settings|Audio")
    void SetVoiceVolume(float Volume);

    // --- Display / UI ---

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Settings|Display", meta = (ClampMin = "0.75", ClampMax = "1.5"))
    float HudScale = 1.f;

    /** Remaps the FPS HUD's editable/forbidden crosshair tint to a colorblind-safe pair (blue/orange) when on. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Settings|Display")
    bool bColorblindPalette = false;

    /** Skips the Level & XP HUD's big level-up/milestone celebration banners; toasts still show. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Settings|Display")
    bool bReduceMotion = false;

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
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
    bool IsLocalPlayerPawn() const;
    APlayerController* GetPC() const;
    void RebuildPage();
    TSharedRef<SWidget> MakeMainPage(TSharedPtr<SWidget>& OutFocus);
    TSharedRef<SWidget> MakeAccountPage(TSharedPtr<SWidget>& OutFocus);
    TSharedRef<SWidget> MakeControlsPage(TSharedPtr<SWidget>& OutFocus);
    TSharedRef<SWidget> MakeAudioPage(TSharedPtr<SWidget>& OutFocus);
    TSharedRef<SWidget> MakeDisplayPage(TSharedPtr<SWidget>& OutFocus);
    void EnsureOverrideContext();
    void ApplyAudioVolumes();

    TSharedPtr<SWidget> MenuWidget;
    TWeakObjectPtr<ULocalPlayer> WidgetPlayer;
    bool bShowingControls = false;
    bool bShowingAccount = false;
    bool bShowingAudio = false;
    bool bShowingDisplay = false;
    /** Whether opening paused the world (offline) or only stopped input (online). */
    bool bPausedWorld = false;

    /** The runtime-only context KeyOverrides are applied through (see the class comment's "Rebinding note"); created lazily. */
    UPROPERTY()
    TObjectPtr<UInputMappingContext> OverrideContext;
};
