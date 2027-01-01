#include "DomainCharacter.h"

#include "Camera/CameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/SpringArmComponent.h"
#include "InputActionValue.h"
#include "NexusAvatarComponent.h"
#include "NexusConfirmDialogComponent.h"
#include "NexusHUDComponent.h"
#include "NexusHealthComponent.h"
#include "NexusInventoryComponent.h"
#include "NexusLevelXPComponent.h"
#include "NexusLoadoutComponent.h"
#include "NexusPartyPanelComponent.h"
#include "NexusPauseMenuComponent.h"
#include "NexusQuestLogComponent.h"
#include "NexusSkillTreeComponent.h"
#include "NexusTerrainToolComponent.h"
#include "NexusWeaponComponent.h"
#include "NexusWeaponHUDComponent.h"
#include "NexusZoneBannerComponent.h"
#include "NexusInputLabels.h"
#include "NexusInteractable.h"
#include "Engine/OverlapResult.h"

ADomainCharacter::ADomainCharacter()
{
    PrimaryActorTick.bCanEverTick = true;

    // Rotate the character toward movement direction; the camera boom owns
    // look rotation instead of the controller rotating the whole capsule.
    bUseControllerRotationPitch = false;
    bUseControllerRotationYaw = false;
    bUseControllerRotationRoll = false;

    GetCharacterMovement()->bOrientRotationToMovement = true;
    GetCharacterMovement()->RotationRate = FRotator(0.0f, 500.0f, 0.0f);
    GetCharacterMovement()->JumpZVelocity = 700.0f;
    GetCharacterMovement()->AirControl = 0.35f;

    CameraBoom = CreateDefaultSubobject<USpringArmComponent>(TEXT("CameraBoom"));
    CameraBoom->SetupAttachment(RootComponent);
    CameraBoom->TargetArmLength = 400.0f;
    CameraBoom->bUsePawnControlRotation = true;

    FollowCamera = CreateDefaultSubobject<UCameraComponent>(TEXT("FollowCamera"));
    FollowCamera->SetupAttachment(CameraBoom, USpringArmComponent::SocketName);
    FollowCamera->bUsePawnControlRotation = false;

    // Full-body mannequin, standard UE placement: feet at the capsule bottom
    // (capsule half-height 96), facing +X.
    GetMesh()->SetRelativeLocationAndRotation(FVector(0.0f, 0.0f, -96.0f), FRotator(0.0f, -90.0f, 0.0f));

    // UE 5.6+ first-person setup (mirrors Epic's First Person template): a
    // second copy of the body mesh, attached to the body and driven by a
    // copy-pose anim BP, rendered with FirstPersonPrimitiveType::FirstPerson
    // so it uses the camera's first-person FOV/scale and never clips into
    // walls. Only the owner sees it, and only while in first person.
    FirstPersonMesh = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("FirstPersonMesh"));
    FirstPersonMesh->SetupAttachment(GetMesh());
    FirstPersonMesh->SetOnlyOwnerSee(true);
    FirstPersonMesh->FirstPersonPrimitiveType = EFirstPersonPrimitiveType::FirstPerson;
    FirstPersonMesh->SetCollisionProfileName(FName("NoCollision"));
    FirstPersonMesh->SetCastShadow(false);
    FirstPersonMesh->SetVisibility(false);

    // On the capsule, not the head bone: riding the bone made the view bob and
    // sway with every running stride. Tick (UpdateFirstPersonCamera) eases it
    // towards the head's position instead, so it stays with the body without
    // the shake. FOV values match Epic's template.
    FirstPersonCamera = CreateDefaultSubobject<UCameraComponent>(TEXT("FirstPersonCamera"));
    FirstPersonCamera->SetupAttachment(RootComponent);
    FirstPersonCamera->SetRelativeLocation(FirstPersonEyeOffset);
    FirstPersonCamera->bUsePawnControlRotation = true;
    FirstPersonCamera->bEnableFirstPersonFieldOfView = true;
    FirstPersonCamera->bEnableFirstPersonScale = true;
    FirstPersonCamera->FirstPersonFieldOfView = 70.0f;
    FirstPersonCamera->FirstPersonScale = 0.6f;
    FirstPersonCamera->SetActive(false);

    TerrainTool = CreateDefaultSubobject<UNexusTerrainToolComponent>(TEXT("TerrainTool"));
    ZoneBanner = CreateDefaultSubobject<UNexusZoneBannerComponent>(TEXT("ZoneBanner"));
    Avatar = CreateDefaultSubobject<UNexusAvatarComponent>(TEXT("Avatar"));
    HUD = CreateDefaultSubobject<UNexusHUDComponent>(TEXT("HUD"));
    PauseMenu = CreateDefaultSubobject<UNexusPauseMenuComponent>(TEXT("PauseMenu"));
    LevelXP = CreateDefaultSubobject<UNexusLevelXPComponent>(TEXT("LevelXP"));
    PartyPanel = CreateDefaultSubobject<UNexusPartyPanelComponent>(TEXT("PartyPanel"));
    WeaponHUD = CreateDefaultSubobject<UNexusWeaponHUDComponent>(TEXT("WeaponHUD"));
    Weapon = CreateDefaultSubobject<UNexusWeaponComponent>(TEXT("Weapon"));
    Health = CreateDefaultSubobject<UNexusHealthComponent>(TEXT("Health"));
    Inventory = CreateDefaultSubobject<UNexusInventoryComponent>(TEXT("Inventory"));
    QuestLog = CreateDefaultSubobject<UNexusQuestLogComponent>(TEXT("QuestLog"));
    SkillTree = CreateDefaultSubobject<UNexusSkillTreeComponent>(TEXT("SkillTree"));
    Loadout = CreateDefaultSubobject<UNexusLoadoutComponent>(TEXT("Loadout"));
    ConfirmDialog = CreateDefaultSubobject<UNexusConfirmDialogComponent>(TEXT("ConfirmDialog"));
}

void ADomainCharacter::BeginPlay()
{
    Super::BeginPlay();

    // The HUD and menu read key names from the player's own bindings.
    HUD->Controls = DefaultMappingContext;
    HUD->DigAction = DigAction;
    HUD->BuildAction = BuildAction;
    HUD->EquipAction = EquipAction;
    HUD->WeaponAction = WeaponAction;
    HUD->Hints = {
        {LoadoutAction, NSLOCTEXT("DomainCharacter", "HintLoadout", "Loadout")},
        {InventoryAction, NSLOCTEXT("DomainCharacter", "HintBag", "Bag")},
        {QuestLogAction, NSLOCTEXT("DomainCharacter", "HintQuests", "Quests")},
        {SkillTreeAction, NSLOCTEXT("DomainCharacter", "HintSkills", "Skills")},
        {AvatarAction, NSLOCTEXT("DomainCharacter", "HintAvatar", "Avatar")},
        {ToggleCameraAction, NSLOCTEXT("DomainCharacter", "HintCamera", "Camera")},
        {PauseAction, NSLOCTEXT("DomainCharacter", "HintMenu", "Menu")},
    };
    PauseMenu->Controls = DefaultMappingContext;

    // However the avatar editor is opened (P or the pause menu), show the
    // avatar from the front: leave first person first, and go back to it once
    // the editor closes (Tick).
    Avatar->OnEditorOpening.AddWeakLambda(this, [this]() {
        if (bIsFirstPerson)
        {
            ToggleCameraView();
            bReturnToFirstPersonAfterEditor = true;
        }
    });

    // Blueprints saved before the camera moved off the head bone may still
    // carry that attachment: put it on the capsule regardless.
    FirstPersonCamera->AttachToComponent(GetCapsuleComponent(), FAttachmentTransformRules::KeepRelativeTransform);
    FirstPersonCamera->SetRelativeLocationAndRotation(FirstPersonEyeOffset, FRotator::ZeroRotator);
}

void ADomainCharacter::NotifyControllerChanged()
{
    Super::NotifyControllerChanged();

    // Done here rather than in BeginPlay: a pawn spawned mid-game (respawn,
    // late-joining client) begins play before it is possessed, so Controller
    // would still be null in BeginPlay and the player would have no input.
    if (APlayerController* PlayerController = Cast<APlayerController>(Controller))
    {
        if (UEnhancedInputLocalPlayerSubsystem* Subsystem =
                ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(PlayerController->GetLocalPlayer()))
        {
            if (DefaultMappingContext && !Subsystem->HasMappingContext(DefaultMappingContext))
            {
                Subsystem->AddMappingContext(DefaultMappingContext, 0);
            }
        }
    }
}

void ADomainCharacter::SetupPlayerInputComponent(UInputComponent* PlayerInputComponent)
{
    Super::SetupPlayerInputComponent(PlayerInputComponent);

    if (UEnhancedInputComponent* EnhancedInputComponent = Cast<UEnhancedInputComponent>(PlayerInputComponent))
    {
        if (MoveAction)
        {
            EnhancedInputComponent->BindAction(MoveAction, ETriggerEvent::Triggered, this, &ADomainCharacter::Move);
        }
        if (LookAction)
        {
            EnhancedInputComponent->BindAction(LookAction, ETriggerEvent::Triggered, this, &ADomainCharacter::Look);
        }
        if (JumpAction)
        {
            EnhancedInputComponent->BindAction(JumpAction, ETriggerEvent::Started, this, &ACharacter::Jump);
            EnhancedInputComponent->BindAction(JumpAction, ETriggerEvent::Completed, this, &ACharacter::StopJumping);
        }
        if (ToggleCameraAction)
        {
            EnhancedInputComponent->BindAction(ToggleCameraAction, ETriggerEvent::Started, this,
                                                &ADomainCharacter::ToggleCameraView);
        }
        if (EquipAction)
        {
            EnhancedInputComponent->BindAction(EquipAction, ETriggerEvent::Started, this,
                                               &ADomainCharacter::ToggleTerrainTool);
        }
        if (DigAction)
        {
            EnhancedInputComponent->BindAction(DigAction, ETriggerEvent::Started, this, &ADomainCharacter::Dig);
        }
        if (BuildAction)
        {
            EnhancedInputComponent->BindAction(BuildAction, ETriggerEvent::Started, this, &ADomainCharacter::Build);
        }
        if (PauseAction)
        {
            EnhancedInputComponent->BindAction(PauseAction, ETriggerEvent::Started, this,
                                               &ADomainCharacter::TogglePauseMenu);
        }
        if (AvatarAction)
        {
            EnhancedInputComponent->BindAction(AvatarAction, ETriggerEvent::Started, this,
                                               &ADomainCharacter::ToggleAvatarEditor);
        }
        if (BrushSizeAction)
        {
            EnhancedInputComponent->BindAction(BrushSizeAction, ETriggerEvent::Started, this,
                                               &ADomainCharacter::AdjustBrush);
        }
        if (InventoryAction)
        {
            EnhancedInputComponent->BindAction(InventoryAction, ETriggerEvent::Started, this,
                                               &ADomainCharacter::ToggleInventory);
        }
        if (QuestLogAction)
        {
            EnhancedInputComponent->BindAction(QuestLogAction, ETriggerEvent::Started, this,
                                               &ADomainCharacter::ToggleQuestLog);
        }
        if (SkillTreeAction)
        {
            EnhancedInputComponent->BindAction(SkillTreeAction, ETriggerEvent::Started, this,
                                               &ADomainCharacter::ToggleSkillTree);
        }
        if (InteractAction)
        {
            EnhancedInputComponent->BindAction(InteractAction, ETriggerEvent::Started, this, &ADomainCharacter::Interact);
        }
        if (WeaponAction)
        {
            EnhancedInputComponent->BindAction(WeaponAction, ETriggerEvent::Started, this, &ADomainCharacter::ToggleWeapon);
        }
        if (ReloadAction)
        {
            EnhancedInputComponent->BindAction(ReloadAction, ETriggerEvent::Started, this, &ADomainCharacter::ReloadWeapon);
        }
        if (DropWeaponAction)
        {
            EnhancedInputComponent->BindAction(DropWeaponAction, ETriggerEvent::Started, this, &ADomainCharacter::DropWeapon);
        }
        if (LoadoutAction)        {
            EnhancedInputComponent->BindAction(LoadoutAction, ETriggerEvent::Started, this,
                                               &ADomainCharacter::ToggleLoadout);
        }
    }
}

void ADomainCharacter::ToggleAvatarEditor()
{
    Avatar->ToggleEditor();
}

void ADomainCharacter::TogglePauseMenu()
{
    // Esc backs out one layer at a time: a pending confirmation, then an open panel, then the pause menu.
    if (ConfirmDialog->IsOpen())
    {
        ConfirmDialog->Cancel();
        return;
    }
    if (IsAnyPanelOpen())
    {
        CloseAllPanels();
        return;
    }
    PauseMenu->Toggle();
}

bool ADomainCharacter::IsAnyPanelOpen() const
{
    return Inventory->IsOpen() || QuestLog->IsOpen() || SkillTree->IsOpen() || Loadout->IsOpen();
}

void ADomainCharacter::CloseAllPanels()
{
    ConfirmDialog->Cancel();
    Inventory->CloseInventory();
    QuestLog->CloseJournal();
    SkillTree->ClosePanel();
    Loadout->ClosePanel();
    RefreshPanelInput();
}

void ADomainCharacter::UpdateFirstPersonCamera(float DeltaSeconds)
{
    // Follow the head bone loosely: across the body quickly (so leaning and
    // crouching still line up with the arms below), up and down slowly (so
    // a running stride's bounce never reaches the view). Clamped near the
    // resting eye point so no animation can pull the camera into the body.
    FVector Target = FirstPersonEyeOffset;
    if (FirstPersonMesh->DoesSocketExist(FName("head")))
    {
        const FVector Head = GetCapsuleComponent()->GetComponentTransform().InverseTransformPosition(
            // Placed as if the arms were on the body: a held weapon shifts them (UNexusWeaponComponent).
            GetMesh()->GetComponentTransform().TransformPosition(
                FirstPersonMesh->GetSocketTransform(FName("head"), RTS_Component).GetLocation()));
        Target.X = FMath::Clamp(Head.X + FirstPersonHeadForward, FirstPersonEyeOffset.X - 10.0f, FirstPersonEyeOffset.X + 25.0f);
        Target.Y = FMath::Clamp(Head.Y, -15.0f, 15.0f);
        if (Weapon->IsDrawn())
        {
            // The arms follow the camera then: a reload or a shot mustn't pull the view about.
            Target.X = FirstPersonEyeOffset.X;
            Target.Y = 0.0f;
        }
        Target.Z = FMath::Clamp(Head.Z, FirstPersonEyeOffset.Z - 60.0f, FirstPersonEyeOffset.Z + 10.0f);
    }

    const FVector Current = FirstPersonCamera->GetRelativeLocation();
    const FVector2D Across = FMath::Vector2DInterpTo(FVector2D(Current), FVector2D(Target), DeltaSeconds, 8.0f);
    const float Height = FMath::FInterpTo(Current.Z, Target.Z, DeltaSeconds, 2.5f);
    FirstPersonCamera->SetRelativeLocation(FVector(Across.X, Across.Y, Height));
}

void ADomainCharacter::CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult)
{
    Super::CalcCamera(DeltaTime, OutResult);
    if (bIsFirstPerson)
    {
        // The arms are drawn at FirstPersonScale, so the usual 10 cm would cut off all of them within 17 cm.
        OutResult.PerspectiveNearClipPlane = 2.0f;
    }
}

void ADomainCharacter::SwitchPanel(UActorComponent* Which)
{
    if (PauseMenu->IsOpen() || Avatar->IsEditorOpen())
    {
        return;
    }
    const bool bWasOpen = (Which == Inventory && Inventory->IsOpen()) || (Which == QuestLog && QuestLog->IsOpen()) ||
                          (Which == SkillTree && SkillTree->IsOpen()) || (Which == Loadout && Loadout->IsOpen());
    CloseAllPanels();
    if (!bWasOpen)
    {
        if (Which == Inventory)
        {
            Inventory->OpenInventory();
        }
        else if (Which == QuestLog)
        {
            QuestLog->OpenJournal();
        }
        else if (Which == SkillTree)
        {
            SkillTree->OpenPanel();
        }
        else if (Which == Loadout)
        {
            Loadout->OpenPanel();
        }
    }
    RefreshPanelInput();
}

void ADomainCharacter::RefreshPanelInput()
{
    APlayerController* PC = Cast<APlayerController>(Controller);
    if (!PC || !IsLocallyControlled())
    {
        return;
    }
    // The pause menu and avatar editor own the input mode while they are up.
    if (PauseMenu->IsOpen() || Avatar->IsEditorOpen())
    {
        return;
    }
    const bool bWant = IsAnyPanelOpen() || ConfirmDialog->IsOpen();
    if (bWant == bPanelInputActive)
    {
        return;
    }
    bPanelInputActive = bWant;
    if (bWant)
    {
        // Game and UI, so the panel's own key (B, J, K, I) and Esc still reach Enhanced Input to close it.
        FInputModeGameAndUI Mode;
        Mode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
        Mode.SetHideCursorDuringCapture(false);
        PC->SetInputMode(Mode);
        PC->SetShowMouseCursor(true);
        PC->SetIgnoreLookInput(true);
    }
    else
    {
        PC->SetInputMode(FInputModeGameOnly());
        PC->SetShowMouseCursor(false);
        PC->ResetIgnoreLookInput();
    }
}

void ADomainCharacter::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);
    // Panels can also close themselves (their own Close button), so keep the input mode in step every frame.
    RefreshPanelInput();

    if (bReturnToFirstPersonAfterEditor && !Avatar->IsEditorOpen())
    {
        bReturnToFirstPersonAfterEditor = false;
        if (!bIsFirstPerson)
        {
            ToggleCameraView();
        }
    }

    if (bIsFirstPerson)
    {
        UpdateFirstPersonCamera(DeltaSeconds);
    }
    UpdateFacing();

    if (IsLocallyControlled())
    {
        UpdateInteractFocus();
    }
}

AActor* ADomainCharacter::FindInteractable() const
{
    const APlayerController* PC = Cast<APlayerController>(Controller);
    UWorld* World = GetWorld();
    if (!PC || !World)
    {
        return nullptr;
    }
    constexpr float Reach = 300.f; // from the player, not the camera
    FCollisionQueryParams Params(SCENE_QUERY_STAT(NexusInteract), false, this);

    // 1. Whatever the crosshair is on, if it is within reach of the player.
    FVector ViewLoc;
    FRotator ViewRot;
    PC->GetPlayerViewPoint(ViewLoc, ViewRot);
    const float CameraToPawn = FVector::Dist(ViewLoc, GetActorLocation());
    FHitResult Hit;
    if (World->SweepSingleByChannel(Hit, ViewLoc, ViewLoc + ViewRot.Vector() * (CameraToPawn + Reach), FQuat::Identity,
                                    ECC_Visibility, FCollisionShape::MakeSphere(12.f), Params) &&
        Hit.GetActor() && Hit.GetActor()->Implements<UNexusInteractable>() &&
        FVector::Dist(Hit.ImpactPoint, GetActorLocation()) <= Reach)
    {
        return Hit.GetActor();
    }

    // 2. Otherwise the nearest one close in front of the player (things on the
    // floor sit below a third-person crosshair).
    TArray<FOverlapResult> Overlaps;
    World->OverlapMultiByChannel(Overlaps, GetActorLocation(), FQuat::Identity, ECC_Visibility,
                                 FCollisionShape::MakeSphere(170.f), Params);
    const FVector Forward = FRotator(0.f, ViewRot.Yaw, 0.f).Vector();
    AActor* Best = nullptr;
    float BestDist = TNumericLimits<float>::Max();
    for (const FOverlapResult& Overlap : Overlaps)
    {
        AActor* Actor = Overlap.GetActor();
        if (!Actor || !Actor->Implements<UNexusInteractable>())
        {
            continue;
        }
        const FVector To = Actor->GetActorLocation() - GetActorLocation();
        const float Dist = To.Size2D();
        if (Dist < BestDist && (Dist < 60.f || FVector::DotProduct(To.GetSafeNormal2D(), Forward) > 0.25f))
        {
            Best = Actor;
            BestDist = Dist;
        }
    }
    return Best;
}

void ADomainCharacter::UpdateInteractFocus()
{
    const bool bBusy = bPanelInputActive || (PauseMenu && PauseMenu->IsOpen()) || (Avatar && Avatar->IsEditorOpen());
    AActor* Focus = bBusy ? nullptr : FindInteractable();
    FocusedInteractable = Focus;

    FText Prompt;
    if (const INexusInteractable* Target = Cast<INexusInteractable>(Focus))
    {
        const FText Action = Target->GetInteractPrompt(this);
        if (!Action.IsEmpty())
        {
            const FText Key = FNexusInputLabels::KeyFor(DefaultMappingContext, InteractAction);
            Prompt = Key.IsEmpty() ? Action
                                   : FText::Format(NSLOCTEXT("DomainCharacter", "InteractPrompt", "{0}  {1}"), Key, Action);
        }
    }
    HUD->InteractPromptText = Prompt;
}

void ADomainCharacter::Interact()
{
    AActor* Target = FocusedInteractable.Get();
    if (bPanelInputActive || !Target)
    {
        return;
    }
    if (INexusInteractable* Interactable = Cast<INexusInteractable>(Target))
    {
        Interactable->Interact(this);
        RefreshPanelInput(); // a storage container opens the inventory panel
    }
}

void ADomainCharacter::ToggleInventory()
{
    SwitchPanel(Inventory);
}

void ADomainCharacter::ToggleQuestLog()
{
    SwitchPanel(QuestLog);
}

void ADomainCharacter::ToggleSkillTree()
{
    SwitchPanel(SkillTree);
}

void ADomainCharacter::ToggleLoadout()
{
    SwitchPanel(Loadout);
}

void ADomainCharacter::ToggleTerrainTool()
{
    TerrainTool->ToggleEquipped();
}

void ADomainCharacter::Dig()
{
    // A click on the dimmed screen around a panel reaches the game too: don't dig through the UI.
    if (!AreHandsFree())
    {
        return;
    }
    if (Weapon->IsDrawn())
    {
        Weapon->Attack();
    }
    else
    {
        TerrainTool->Dig();
    }
}

bool ADomainCharacter::AreHandsFree() const
{
    return !bPanelInputActive && !PauseMenu->IsOpen() && !Avatar->IsEditorOpen();
}

void ADomainCharacter::ToggleWeapon()
{
    if (AreHandsFree())
    {
        Weapon->ToggleDrawn();
    }
}

void ADomainCharacter::ReloadWeapon()
{
    if (AreHandsFree())
    {
        Weapon->Reload();
    }
}

void ADomainCharacter::DropWeapon()
{
    if (AreHandsFree())
    {
        Weapon->DropEquipped();
    }
}

void ADomainCharacter::UpdateFacing()
{
    // Not in the avatar editor, whose camera goes round to the front.
    const bool bFaceView = bIsFirstPerson || (Weapon->IsFirearmDrawn() && !Avatar->IsEditorOpen());
    bUseControllerRotationYaw = bFaceView;
    GetCharacterMovement()->bOrientRotationToMovement = !bFaceView;
}

void ADomainCharacter::Build()
{
    if (!bPanelInputActive)
    {
        TerrainTool->Build();
    }
}

void ADomainCharacter::AdjustBrush(const FInputActionValue& Value)
{
    // One step per wheel notch or d-pad press, whatever the axis magnitude.
    TerrainTool->AdjustBrush(FMath::Sign(Value.Get<float>()));
}

void ADomainCharacter::Move(const FInputActionValue& Value)
{
    const FVector2D MovementVector = Value.Get<FVector2D>();

    if (Controller)
    {
        const FRotator YawRotation(0.0f, Controller->GetControlRotation().Yaw, 0.0f);

        const FVector ForwardDirection = FRotationMatrix(YawRotation).GetUnitAxis(EAxis::X);
        const FVector RightDirection = FRotationMatrix(YawRotation).GetUnitAxis(EAxis::Y);

        AddMovementInput(ForwardDirection, MovementVector.Y);
        AddMovementInput(RightDirection, MovementVector.X);
    }
}

void ADomainCharacter::Look(const FInputActionValue& Value)
{
    const FVector2D LookAxisVector = Value.Get<FVector2D>();

    if (Controller)
    {
        AddControllerYawInput(LookAxisVector.X);
        AddControllerPitchInput(LookAxisVector.Y);
    }
}

void ADomainCharacter::ToggleCameraView()
{
    bIsFirstPerson = !bIsFirstPerson;

    FollowCamera->SetActive(!bIsFirstPerson);
    FirstPersonCamera->SetActive(bIsFirstPerson);
    FirstPersonMesh->SetVisibility(bIsFirstPerson, true);

    // First person: the body becomes the world-space representation — hidden
    // from its owner's view but still seen by other players and still casting
    // the owner's shadow. Third person: a normal mesh the owner sees.
    GetMesh()->SetFirstPersonPrimitiveType(bIsFirstPerson ? EFirstPersonPrimitiveType::WorldSpaceRepresentation
                                                          : EFirstPersonPrimitiveType::None);
    GetMesh()->SetOwnerNoSee(bIsFirstPerson);
    // The first-person mesh copies the body's bones, which by default stop
    // updating while the body isn't drawn: the arms would freeze mid-reload.
    GetMesh()->VisibilityBasedAnimTickOption = bIsFirstPerson ? EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones
                                                              : EVisibilityBasedAnimTickOption::AlwaysTickPose;
    Avatar->RefreshVisibility(); // headgear and backpack follow the body

    // Third person: body turns to face its movement direction. First person:
    // body follows the view yaw, so strafing/backpedalling doesn't spin the
    // capsule (and the body other players see) around under the camera.
    UpdateFacing();

    if (bIsFirstPerson)
    {
        // Start at the resting eye point rather than easing in from wherever it was left.
        FirstPersonCamera->SetRelativeLocation(FirstPersonEyeOffset);
    }
    else
    {
        // Switching by hand (C) while the avatar editor is open means "stay in third person".
        bReturnToFirstPersonAfterEditor = false;
    }
}
