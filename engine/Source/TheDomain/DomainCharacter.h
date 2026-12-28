#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Character.h"
#include "DomainCharacter.generated.h"

class USpringArmComponent;
class UCameraComponent;
class USkeletalMeshComponent;
class UInputMappingContext;
class UInputAction;
class UNexusTerrainToolComponent;
class UNexusZoneBannerComponent;
class UNexusAvatarComponent;
class UNexusHUDComponent;
class UNexusPauseMenuComponent;
class UNexusLevelXPComponent;
class UNexusPartyPanelComponent;
class UNexusWeaponHUDComponent;
class UNexusInventoryComponent;
class UNexusQuestLogComponent;
class UNexusSkillTreeComponent;
struct FInputActionValue;

/**
 * ADomainCharacter
 *
 * Default third-person controllable player character: spring-arm camera,
 * standard movement, and Enhanced Input bindings for move/look/jump.
 *
 * Input setup required in the editor (Enhanced Input assets are binary
 * .uasset files and can't be authored from source):
 *   1. Content Browser -> right-click -> Input -> Input Action. Create
 *      IA_Move, IA_Look, IA_Jump, IA_ToggleCamera (IA_Jump and
 *      IA_ToggleCamera as Digital/bool, the other two as Axis2D).
 *   2. Content Browser -> right-click -> Input -> Input Mapping Context.
 *      Create IMC_Default, map WASD/left-stick to IA_Move, mouse/right-
 *      stick delta to IA_Look, Space/gamepad-face-button to IA_Jump, and
 *      any free key (e.g. C) to IA_ToggleCamera.
 *   3. Make a Blueprint child of this class (or edit Class Defaults
 *      directly) and assign DefaultMappingContext/MoveAction/LookAction/
 *      JumpAction/ToggleCameraAction to the assets created above.
 *
 * Body/first-person meshes are assigned on the /Game/player Blueprint,
 * using Epic's mannequin (copied from the engine's template packs):
 *   - Mesh (body): /Game/Characters/Mannequins/Meshes/SKM_Manny_Simple
 *     with ABP_Unarmed (locomotion + jump).
 *   - FirstPersonMesh: the same SKM_Manny_Simple with
 *     /Game/FirstPerson/Anims/ABP_FP_Copy, which copies the body's pose
 *     and warps it for the first-person view. FirstPersonCamera sits on
 *     its "head" socket, so any replacement mesh needs that socket.
 *
 * The Avatar component (UNexusAvatarComponent, ADR-007) then dresses both
 * meshes from the player's saved look: Manny or Quinn, paint, height,
 * headgear and backpack. IA_Avatar (P) opens its editor.
 *
 * HUD (UNexusHUDComponent) draws the crosshair, compass, location, brush
 * readout and key hints; PauseMenu (UNexusPauseMenuComponent, IA_Pause:
 * Escape, gamepad Start) pauses the game. Both read key names from
 * DefaultMappingContext. tools/setup/setup_menu_hud.py creates IA_Pause.
 *
 * The terrain tool is an item: IA_Equip (1, gamepad Y) takes it out and
 * puts it away, and dig, build and brush size do nothing while it is
 * holstered. tools/setup/setup_equip.py creates IA_Equip.
 *
 * LevelXP, PartyPanel and WeaponHUD are passive readouts: something else
 * (the net layer, once it's client-wired) calls GrantXP/SetMembers/etc. on
 * them; they take no input of their own and need no new Input Action.
 *
 * Inventory, QuestLog and SkillTree are full-screen panels, each opened by
 * its own new Input Action (not yet created as assets): IA_Inventory (B,
 * gamepad X), IA_QuestLog (J, gamepad D-pad up), IA_SkillTree (K, gamepad
 * D-pad down). Create them the same way as IA_Avatar (step 1 above), map
 * them in IMC_Default (step 2), and assign them on the player Blueprint
 * (step 3).
 */
UCLASS(Blueprintable)
class THEDOMAIN_API ADomainCharacter : public ACharacter
{
    GENERATED_BODY()

public:
    ADomainCharacter();

protected:
    virtual void BeginPlay() override;
    virtual void NotifyControllerChanged() override;
    virtual void SetupPlayerInputComponent(UInputComponent* PlayerInputComponent) override;

    void Move(const FInputActionValue& Value);
    void Look(const FInputActionValue& Value);

    /** Swaps the active camera between FollowCamera (third person) and FirstPersonCamera. */
    UFUNCTION(BlueprintCallable, Category = "Camera")
    void ToggleCameraView();

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Camera")
    TObjectPtr<USpringArmComponent> CameraBoom;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Camera")
    TObjectPtr<UCameraComponent> FollowCamera;

    /** On FirstPersonMesh's "head" socket; uses first-person FOV/scale so the view model doesn't clip walls. */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Camera")
    TObjectPtr<UCameraComponent> FirstPersonCamera;

    /**
     * Owner-only first-person copy of the body (FirstPersonPrimitiveType::
     * FirstPerson), attached to the body mesh and shown only in first
     * person. Other players see the regular body instead. See class comment.
     */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Camera")
    TObjectPtr<USkeletalMeshComponent> FirstPersonMesh;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Camera")
    bool bIsFirstPerson = false;

    /** Assign the Input Mapping Context asset created in the editor (see class comment). */
    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Input")
    TObjectPtr<UInputMappingContext> DefaultMappingContext;

    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Input")
    TObjectPtr<UInputAction> MoveAction;

    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Input")
    TObjectPtr<UInputAction> LookAction;

    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Input")
    TObjectPtr<UInputAction> JumpAction;

    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Input")
    TObjectPtr<UInputAction> ToggleCameraAction;

    /** Digs where the terrain tool points (IA_Dig: left mouse, right trigger). */
    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Input")
    TObjectPtr<UInputAction> DigAction;

    /** Builds where the terrain tool points (IA_Build: right mouse, left trigger). */
    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Input")
    TObjectPtr<UInputAction> BuildAction;

    /** Grows or shrinks the brush (IA_BrushSize, Axis1D: mouse wheel, d-pad up and down). */
    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Input")
    TObjectPtr<UInputAction> BrushSizeAction;

    /** Equips or holsters the terrain tool (IA_Equip: 1, gamepad Y). */
    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Input")
    TObjectPtr<UInputAction> EquipAction;

    /** Dig and build tool for sandbox zones, with its brush preview. Starts holstered. */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Terrain")
    TObjectPtr<UNexusTerrainToolComponent> TerrainTool;

    /** Shows the zone's name and rules on entering it, and the terrain tool's refusals. */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "UI")
    TObjectPtr<UNexusZoneBannerComponent> ZoneBanner;

    /** Opens and closes the avatar editor (IA_Avatar: P, gamepad View button). */
    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Input")
    TObjectPtr<UInputAction> AvatarAction;

    /** The player's look: body, colours, height, headgear and backpack, saved between sessions. */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Avatar")
    TObjectPtr<UNexusAvatarComponent> Avatar;

    /** Opens the avatar editor in third person (switching from first person if needed), or closes it. */
    UFUNCTION(BlueprintCallable, Category = "Avatar")
    void ToggleAvatarEditor();

    /** Opens and closes the pause menu (IA_Pause: Escape, gamepad Start). */
    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Input")
    TObjectPtr<UInputAction> PauseAction;

    /** Crosshair, compass, location, brush readout and key hints. */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "UI")
    TObjectPtr<UNexusHUDComponent> HUD;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "UI")
    TObjectPtr<UNexusPauseMenuComponent> PauseMenu;

    UFUNCTION(BlueprintCallable, Category = "UI")
    void TogglePauseMenu();

    /** Level/XP toasts and level-up/milestone banners; fed by GrantXP/GrantMilestoneBonusPoint elsewhere. */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "UI")
    TObjectPtr<UNexusLevelXPComponent> LevelXP;

    /** Party member HP/leader/loot-rule readout; fed by SetMembers elsewhere. */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "UI")
    TObjectPtr<UNexusPartyPanelComponent> PartyPanel;

    /** Ammo/heat/focus readout for whatever's equipped; fed by its properties elsewhere. */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "UI")
    TObjectPtr<UNexusWeaponHUDComponent> WeaponHUD;

    /** Bag + bank window (IA_Inventory: B, gamepad X). */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "UI")
    TObjectPtr<UNexusInventoryComponent> Inventory;

    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Input")
    TObjectPtr<UInputAction> InventoryAction;

    UFUNCTION(BlueprintCallable, Category = "UI")
    void ToggleInventory();

    /** Quest journal (IA_QuestLog: J, gamepad D-pad up). */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "UI")
    TObjectPtr<UNexusQuestLogComponent> QuestLog;

    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Input")
    TObjectPtr<UInputAction> QuestLogAction;

    UFUNCTION(BlueprintCallable, Category = "UI")
    void ToggleQuestLog();

    /** Skill tree panel (IA_SkillTree: K, gamepad D-pad down). */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "UI")
    TObjectPtr<UNexusSkillTreeComponent> SkillTree;

    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Input")
    TObjectPtr<UInputAction> SkillTreeAction;

    UFUNCTION(BlueprintCallable, Category = "UI")
    void ToggleSkillTree();

    UFUNCTION(BlueprintCallable, Category = "Terrain")
    void ToggleTerrainTool();

    void Dig();
    void Build();
    void AdjustBrush(const FInputActionValue& Value);
};
