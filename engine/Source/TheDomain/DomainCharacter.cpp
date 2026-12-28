#include "DomainCharacter.h"

#include "Camera/CameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/SpringArmComponent.h"
#include "InputActionValue.h"
#include "NexusAvatarComponent.h"
#include "NexusHUDComponent.h"
#include "NexusInventoryComponent.h"
#include "NexusLevelXPComponent.h"
#include "NexusPartyPanelComponent.h"
#include "NexusPauseMenuComponent.h"
#include "NexusQuestLogComponent.h"
#include "NexusSkillTreeComponent.h"
#include "NexusTerrainToolComponent.h"
#include "NexusWeaponHUDComponent.h"
#include "NexusZoneBannerComponent.h"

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

    // Rides the first-person mesh's head bone so the view follows the body's
    // animation; transform and FOV values match Epic's template.
    FirstPersonCamera = CreateDefaultSubobject<UCameraComponent>(TEXT("FirstPersonCamera"));
    FirstPersonCamera->SetupAttachment(FirstPersonMesh, FName("head"));
    FirstPersonCamera->SetRelativeLocationAndRotation(FVector(-2.8f, 5.89f, 0.0f), FRotator(0.0f, 90.0f, -90.0f));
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
    Inventory = CreateDefaultSubobject<UNexusInventoryComponent>(TEXT("Inventory"));
    QuestLog = CreateDefaultSubobject<UNexusQuestLogComponent>(TEXT("QuestLog"));
    SkillTree = CreateDefaultSubobject<UNexusSkillTreeComponent>(TEXT("SkillTree"));
}

void ADomainCharacter::BeginPlay()
{
    Super::BeginPlay();

    // The HUD and menu read key names from the player's own bindings.
    HUD->Controls = DefaultMappingContext;
    HUD->DigAction = DigAction;
    HUD->BuildAction = BuildAction;
    HUD->EquipAction = EquipAction;
    HUD->Hints = {
        {AvatarAction, NSLOCTEXT("DomainCharacter", "HintAvatar", "Avatar")},
        {ToggleCameraAction, NSLOCTEXT("DomainCharacter", "HintCamera", "Camera")},
        {PauseAction, NSLOCTEXT("DomainCharacter", "HintMenu", "Menu")},
    };
    PauseMenu->Controls = DefaultMappingContext;

    // However the avatar editor is opened (P or the pause menu), show the
    // avatar from the front: leave first person first.
    Avatar->OnEditorOpening.AddWeakLambda(this, [this]() {
        if (bIsFirstPerson)
        {
            ToggleCameraView();
        }
    });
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
    }
}

void ADomainCharacter::ToggleAvatarEditor()
{
    Avatar->ToggleEditor();
}

void ADomainCharacter::TogglePauseMenu()
{
    PauseMenu->Toggle();
}

void ADomainCharacter::ToggleInventory()
{
    Inventory->ToggleInventory();
}

void ADomainCharacter::ToggleQuestLog()
{
    QuestLog->ToggleJournal();
}

void ADomainCharacter::ToggleSkillTree()
{
    SkillTree->TogglePanel();
}

void ADomainCharacter::ToggleTerrainTool()
{
    TerrainTool->ToggleEquipped();
}

void ADomainCharacter::Dig()
{
    TerrainTool->Dig();
}

void ADomainCharacter::Build()
{
    TerrainTool->Build();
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
    Avatar->RefreshVisibility(); // headgear and backpack follow the body

    // Third person: body turns to face its movement direction. First person:
    // body follows the view yaw, so strafing/backpedalling doesn't spin the
    // capsule (and the body other players see) around under the camera.
    bUseControllerRotationYaw = bIsFirstPerson;
    GetCharacterMovement()->bOrientRotationToMovement = !bIsFirstPerson;
}
