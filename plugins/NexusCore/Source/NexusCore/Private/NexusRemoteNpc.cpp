#include "NexusRemoteNpc.h"

#include "Animation/AnimSequence.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
    /** Width of the health bar, cm. */
    constexpr double BarWidth = 90.0;
    /** How far above its head the bar floats, cm. */
    constexpr double BarLift = 30.0;
    /** Within this of the local player it turns to face them, cm. */
    constexpr double WatchRange = 2000.0;
    /** How long a dead NPC's body stays after its death animation, s. */
    constexpr float CorpseSeconds = 1.5f;

    UMaterialInstanceDynamic* Tinted(UStaticMeshComponent* Mesh, const FLinearColor& Color)
    {
        UMaterialInstanceDynamic* Mid = Mesh->CreateAndSetMaterialInstanceDynamic(0);
        if (Mid)
        {
            Mid->SetVectorParameterValue(TEXT("Color"), Color);
        }
        return Mid;
    }

    UStaticMeshComponent* Shape(AActor* Owner, const TCHAR* Name, UStaticMesh* Mesh, USceneComponent* Parent)
    {
        UStaticMeshComponent* C = Owner->CreateDefaultSubobject<UStaticMeshComponent>(Name);
        C->SetupAttachment(Parent);
        C->SetStaticMesh(Mesh);
        C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        C->SetCastShadow(false);
        C->SetCanEverAffectNavigation(false);
        return C;
    }
}

ANexusRemoteNpc::ANexusRemoteNpc()
{
    PrimaryActorTick.bCanEverTick = true;
    SpawnCollisionHandlingMethod = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

    static ConstructorHelpers::FObjectFinder<UStaticMesh> Cone(TEXT("/Engine/BasicShapes/Cone.Cone"));
    static ConstructorHelpers::FObjectFinder<UStaticMesh> Cube(TEXT("/Engine/BasicShapes/Cube.Cube"));

    RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));

    // Weapons find characters on the Pawn object type (UNexusWeaponComponent): the same for NPCs.
    Hitbox = CreateDefaultSubobject<UCapsuleComponent>(TEXT("Hitbox"));
    Hitbox->SetupAttachment(RootComponent);
    Hitbox->SetCollisionProfileName(TEXT("Pawn"));
    Hitbox->SetCanEverAffectNavigation(false);
    Hitbox->InitCapsuleSize(45.f, 60.f);
    Hitbox->SetRelativeLocation(FVector(0.0, 0.0, 60.0));

    // The actor stands where its feet are: meshes sit on the root.
    Body = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("Body"));
    Body->SetupAttachment(RootComponent);
    Body->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Body->SetAnimationMode(EAnimationMode::AnimationSingleNode);
    Body->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::OnlyTickPoseWhenRendered;
    Body->SetCanEverAffectNavigation(false);

    Placeholder = Shape(this, TEXT("Placeholder"), Cone.Object, RootComponent);
    Placeholder->SetRelativeLocation(FVector(0.0, 0.0, 50.0)); // the cone is 100 cm, centred
    Placeholder->SetCastShadow(true);

    Overhead = CreateDefaultSubobject<USceneComponent>(TEXT("Overhead"));
    Overhead->SetupAttachment(RootComponent);

    NameTag = CreateDefaultSubobject<UTextRenderComponent>(TEXT("NameTag"));
    NameTag->SetupAttachment(Overhead);
    NameTag->SetHorizontalAlignment(EHTA_Center);
    NameTag->SetVerticalAlignment(EVRTA_TextBottom);
    NameTag->SetWorldSize(18.f);
    NameTag->SetTextRenderColor(FColor(255, 190, 120));
    NameTag->SetRelativeLocation(FVector(0.0, 0.0, 10.0));
    NameTag->SetCollisionEnabled(ECollisionEnabled::NoCollision);

    // The cube is 100 cm a side: the bar is thin in X (towards the camera), wide in Y.
    HealthBack = Shape(this, TEXT("HealthBack"), Cube.Object, Overhead);
    HealthBack->SetRelativeScale3D(FVector(0.01, (BarWidth + 4.0) / 100.0, 0.09));
    HealthFill = Shape(this, TEXT("HealthFill"), Cube.Object, Overhead);
    // Unlit, so the bar reads the same whichever way the sun is (the lit shape material goes black against it).
    static ConstructorHelpers::FObjectFinder<UMaterialInterface> Glow(TEXT("/Game/Core/Materials/M_AvatarGlow.M_AvatarGlow"));
    if (Glow.Succeeded())
    {
        HealthBack->SetMaterial(0, Glow.Object);
        HealthFill->SetMaterial(0, Glow.Object);
    }

    // The skeletal mesh isn't known until the look arrives: nothing shows but the placeholder.
    Body->SetVisibility(false);
}

void ANexusRemoteNpc::ApplyLook(const FNexusNpcLook* Look)
{
    const FLinearColor Color = Look ? Look->PlaceholderColor : FLinearColor(0.9f, 0.25f, 0.05f);
    Height = Look ? Look->Height : 120.f;
    NameTag->SetText(Look && !Look->DisplayName.IsEmpty() ? Look->DisplayName
                                                          : FText::FromString(FString::Printf(TEXT("Enemy %d"), EnemyId)));
    Overhead->SetRelativeLocation(FVector(0.0, 0.0, Height + BarLift));
    const float Radius = Look ? Look->HitRadius : 45.f;
    const float HalfHeight = FMath::Max(Height * 0.5f, Radius);
    Hitbox->SetCapsuleSize(Radius, HalfHeight);
    Hitbox->SetRelativeLocation(FVector(0.0, 0.0, HalfHeight));

    USkeletalMesh* Mesh = Look ? Look->Mesh.LoadSynchronous() : nullptr;
    Idle = Look ? Look->IdleAnim.LoadSynchronous() : nullptr;
    Hit = Look ? Look->HitAnim.LoadSynchronous() : nullptr;
    Death = Look ? Look->DeathAnim.LoadSynchronous() : nullptr;
    UE_CLOG(Look && !Look->Mesh.IsNull() && !Mesh, LogTemp, Warning, TEXT("enemy %d: can't load its mesh %s"), EnemyId,
            *Look->Mesh.ToString());

    Body->SetSkeletalMeshAsset(Mesh);
    Body->SetRelativeRotation(FRotator(0.0, Look ? Look->MeshYaw : 0.f, 0.0));
    Body->SetRelativeScale3D(FVector(Look ? Look->MeshScale : 1.f));
    Body->SetVisibility(Mesh != nullptr);
    Placeholder->SetVisibility(Mesh == nullptr);
    if (Mesh == nullptr)
    {
        Tinted(Placeholder, Color);
        Placeholder->SetRelativeScale3D(FVector(0.6, 0.6, Height / 100.0));
        Placeholder->SetRelativeLocation(FVector(0.0, 0.0, Height * 0.5));
    }

    Tinted(HealthBack, FLinearColor(0.005f, 0.005f, 0.005f));
    FillMaterial = Tinted(HealthFill, FLinearColor(0.08f, 0.35f, 0.03f));
    PlayIdle();
    UpdateHealthBar();
}

float ANexusRemoteNpc::GetHitRadius() const
{
    return Hitbox ? Hitbox->GetUnscaledCapsuleRadius() : 0.f;
}

bool ANexusRemoteNpc::HasMesh() const
{
    return Body && Body->GetSkeletalMeshAsset() != nullptr;
}

void ANexusRemoteNpc::PlayIdle()
{
    if (Idle && HasMesh())
    {
        Body->PlayAnimation(Idle, /*bLooping=*/true);
    }
}

FVector ANexusRemoteNpc::GroundBelow(const FVector& Location) const
{
    const UWorld* World = GetWorld();
    if (!World)
    {
        return Location;
    }
    // The server doesn't know the client's ground (Cinderreach's land is
    // generated here, not there): stand on the highest ground below.
    FCollisionQueryParams Params(SCENE_QUERY_STAT(NexusNpcGround), /*bTraceComplex=*/true, this);
    FCollisionObjectQueryParams Objects;
    Objects.AddObjectTypesToQuery(ECC_WorldStatic);
    FHitResult HitResult;
    const FVector From = Location + FVector(0.0, 0.0, 50000.0);
    const FVector To = Location - FVector(0.0, 0.0, 50000.0);
    return World->LineTraceSingleByObjectType(HitResult, From, To, Objects, Params) ? HitResult.ImpactPoint : Location;
}

void ANexusRemoteNpc::ApplyState(const FVector& ServerLocation, float HealthFraction)
{
    if (bDying)
    {
        return;
    }
    if (!LastServerLocation.IsSet() || !LastServerLocation->Equals(ServerLocation, 1.0))
    {
        LastServerLocation = ServerLocation;
        SetActorLocation(GroundBelow(ServerLocation), false, nullptr, ETeleportType::TeleportPhysics);
    }
    const float NewHealth = FMath::Clamp(HealthFraction, 0.f, 1.f);
    if (NewHealth < Health - KINDA_SMALL_NUMBER && Hit && HasMesh())
    {
        Body->PlayAnimation(Hit, /*bLooping=*/false);
        HitLeft = Hit->GetPlayLength();
    }
    if (!FMath::IsNearlyEqual(NewHealth, Health))
    {
        Health = NewHealth;
        UpdateHealthBar();
    }
}

void ANexusRemoteNpc::PlayDeath()
{
    if (bDying)
    {
        return;
    }
    bDying = true;
    Health = 0.f;
    Hitbox->SetCollisionEnabled(ECollisionEnabled::NoCollision); // shots pass over the body
    Overhead->SetVisibility(false, /*bPropagateToChildren=*/true);
    if (Death && HasMesh())
    {
        Body->PlayAnimation(Death, /*bLooping=*/false);
        SetLifeSpan(Death->GetPlayLength() + CorpseSeconds);
    }
    else
    {
        Placeholder->SetRelativeRotation(FRotator(90.0, 0.0, 0.0)); // topples
        SetLifeSpan(CorpseSeconds);
    }
}

void ANexusRemoteNpc::UpdateHealthBar()
{
    const double Fraction = FMath::Clamp(static_cast<double>(Health), 0.0, 1.0);
    const double Width = FMath::Max(BarWidth * Fraction, 0.5);
    HealthFill->SetRelativeScale3D(FVector(0.015, Width / 100.0, 0.06));
    // Overhead's +X faces the camera, so the viewer's left is +Y: the fill stays anchored there.
    HealthFill->SetRelativeLocation(FVector(0.0, 0.5 * (BarWidth - Width), 0.0));
    HealthFill->SetVisibility(Overhead->IsVisible() && Fraction > 0.0);
    if (FillMaterial)
    {
        FillMaterial->SetVectorParameterValue(
            TEXT("Color"), FMath::Lerp(FLinearColor(0.5f, 0.03f, 0.01f), FLinearColor(0.08f, 0.35f, 0.03f), Fraction));
    }
}

void ANexusRemoteNpc::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);
    if (HitLeft > 0.f)
    {
        HitLeft -= DeltaSeconds;
        if (HitLeft <= 0.f && !bDying)
        {
            PlayIdle();
        }
    }
    const APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
    if (!PC)
    {
        return;
    }
    // The name and bar turn to the camera.
    if (PC->PlayerCameraManager && Overhead->IsVisible())
    {
        const FVector ToCamera = PC->PlayerCameraManager->GetCameraLocation() - Overhead->GetComponentLocation();
        Overhead->SetWorldRotation(FRotator(0.0, ToCamera.Rotation().Yaw, 0.0));
    }
    // It watches a player who comes near (the server has no NPC movement yet).
    const APawn* Pawn = PC->GetPawn();
    if (Pawn && !bDying)
    {
        const FVector To = Pawn->GetActorLocation() - GetActorLocation();
        if (To.Size2D() < WatchRange && To.Size2D() > 1.0)
        {
            const FRotator Want(0.0, To.Rotation().Yaw, 0.0);
            SetActorRotation(FMath::RInterpTo(GetActorRotation(), Want, DeltaSeconds, 4.f));
        }
    }
}
