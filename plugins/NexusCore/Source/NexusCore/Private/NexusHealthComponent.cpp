#include "NexusHealthComponent.h"

#include "Camera/PlayerCameraManager.h"
#include "Components/PointLightComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInterface.h"
#include "Engine/GameInstance.h"
#include "NexusHUDComponent.h"
#include "NexusNetSubsystem.h"
#include "NexusZoneBannerComponent.h"
#include "UObject/ConstructorHelpers.h"

#define LOCTEXT_NAMESPACE "NexusHealth"

namespace
{
/** Where flames stand on the mannequin, and how big. */
struct FFlameSpot
{
    const TCHAR* Bone;
    float Size;
};
const FFlameSpot FlameSpots[] = {
    {TEXT("pelvis"), 1.f},      {TEXT("spine_03"), 1.15f}, {TEXT("clavicle_l"), 0.7f}, {TEXT("clavicle_r"), 0.7f}, {TEXT("lowerarm_l"), 0.55f},
    {TEXT("lowerarm_r"), 0.55f}, {TEXT("thigh_l"), 0.8f},   {TEXT("thigh_r"), 0.8f},    {TEXT("calf_l"), 0.75f},    {TEXT("calf_r"), 0.75f},
};
constexpr float GlowCandelas = 45.f;
} // namespace

UNexusHealthComponent::UNexusHealthComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    static ConstructorHelpers::FObjectFinder<UStaticMesh> Sphere(TEXT("/Engine/BasicShapes/Sphere.Sphere"));
    FlameMesh = Sphere.Object;
}

void UNexusHealthComponent::BeginPlay()
{
    Super::BeginPlay();
    Health = MaxHealth;
    SinceHarm = RecoverAfter;
    Entrance = GetOwner()->GetActorTransform();
    GetOwner()->OnTakeAnyDamage.AddDynamic(this, &UNexusHealthComponent::HandleDamage);
}

void UNexusHealthComponent::HandleDamage(AActor*, float Damage, const UDamageType*, AController*, AActor*)
{
    Harm(Damage);
}

void UNexusHealthComponent::Harm(float Amount)
{
    if (Amount <= 0.f)
    {
        return;
    }
    if (bServerHealth)
    {
        // The server counts it; its answer comes back as ApplyServerHealth.
        const UGameInstance* Game = GetWorld() ? GetWorld()->GetGameInstance() : nullptr;
        if (UNexusNetSubsystem* Net = Game ? Game->GetSubsystem<UNexusNetSubsystem>() : nullptr)
        {
            Net->ReportSelfHarm(Amount);
        }
        return;
    }
    SinceHarm = 0.f;
    Health = FMath::Max(0.f, Health - Amount);
    if (Health <= 0.f)
    {
        Fall();
    }
}

void UNexusHealthComponent::Ignite(float Seconds, float DamagePerSecond, UMaterialInterface* FlameMaterial)
{
    if (Seconds <= 0.f)
    {
        return;
    }
    // The fiercer of two fires, for the longer of the two times.
    BurnPerSecond = IsBurning() ? FMath::Max(BurnPerSecond, DamagePerSecond) : DamagePerSecond;
    BurnLeft = FMath::Max(BurnLeft, Seconds);
    if (FlameMaterial && Flames.IsEmpty())
    {
        MakeFlames(FlameMaterial);
    }
}

void UNexusHealthComponent::Extinguish()
{
    BurnLeft = 0.f;
}

void UNexusHealthComponent::ApplyServerHealth(float InHealth, float InMaxHealth)
{
    bServerHealth = true;
    MaxHealth = FMath::Max(InMaxHealth, 1.f);
    if (InHealth < Health)
    {
        SinceHarm = 0.f;
    }
    Health = FMath::Clamp(InHealth, 0.f, MaxHealth);
}

void UNexusHealthComponent::ServerFell()
{
    Fall();
}

void UNexusHealthComponent::EndServerHealth()
{
    bServerHealth = false;
    SinceHarm = 0.f;
}

void UNexusHealthComponent::Fall()
{
    OnFell.Broadcast();
    Extinguish();
    Blaze = 0.f;
    Health = MaxHealth;
    SinceHarm = RecoverAfter;

    AActor* Owner = GetOwner();
    Owner->SetActorLocationAndRotation(Entrance.GetLocation(), FRotator(0.0, Entrance.Rotator().Yaw, 0.0), false, nullptr,
                                       ETeleportType::TeleportPhysics);
    if (const ACharacter* Character = Cast<ACharacter>(Owner))
    {
        Character->GetCharacterMovement()->StopMovementImmediately();
    }
    const APawn* Pawn = Cast<APawn>(Owner);
    if (APlayerController* PC = Pawn ? Cast<APlayerController>(Pawn->GetController()) : nullptr)
    {
        PC->SetControlRotation(FRotator(0.0, Entrance.Rotator().Yaw, 0.0));
        if (PC->PlayerCameraManager)
        {
            PC->PlayerCameraManager->StartCameraFade(1.f, 0.f, 1.6f, FLinearColor(0.02f, 0.f, 0.f), false, false);
        }
    }
    if (UNexusZoneBannerComponent* Banner = Owner->FindComponentByClass<UNexusZoneBannerComponent>())
    {
        Banner->ShowNotice(LOCTEXT("Fell", "You fell, and woke back at the gate"));
    }
}

void UNexusHealthComponent::MakeFlames(UMaterialInterface* Material)
{
    USceneComponent* Root = GetOwner()->GetRootComponent();
    for (int32 I = 0; I < UE_ARRAY_COUNT(FlameSpots); ++I)
    {
        UStaticMeshComponent* Flame = NewObject<UStaticMeshComponent>(GetOwner(), NAME_None, RF_Transient);
        Flame->SetStaticMesh(FlameMesh);
        Flame->SetMaterial(0, Material);
        Flame->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Flame->SetCastShadow(false);
        Flame->SetCanEverAffectNavigation(false);
        Flame->SetupAttachment(Root);
        Flame->SetUsingAbsoluteLocation(true);
        Flame->SetUsingAbsoluteRotation(true);
        Flame->SetUsingAbsoluteScale(true);
        Flame->SetVisibility(false);
        Flame->RegisterComponent();
        Flames.Add(Flame);
    }
    Glow = NewObject<UPointLightComponent>(GetOwner(), NAME_None, RF_Transient);
    Glow->SetupAttachment(Root);
    Glow->SetIntensityUnits(ELightUnits::Candelas);
    Glow->SetIntensity(0.f);
    Glow->SetAttenuationRadius(700.f);
    Glow->SetLightColor(FLinearColor(1.f, 0.4f, 0.1f));
    Glow->SetCastShadows(false);
    Glow->RegisterComponent();
}

void UNexusHealthComponent::UpdateFlames(float DeltaTime)
{
    Blaze = FMath::FInterpConstantTo(Blaze, IsBurning() ? 1.f : 0.f, DeltaTime, IsBurning() ? 5.f : 2.f);
    if (Flames.IsEmpty())
    {
        return;
    }
    const ACharacter* Character = Cast<ACharacter>(GetOwner());
    const USkeletalMeshComponent* Body = Character ? Character->GetMesh() : nullptr;
    const float Now = GetWorld()->GetTimeSeconds();
    // They trail behind a running player.
    const FVector Up = (FVector::UpVector * 500.0 - GetOwner()->GetVelocity()).GetSafeNormal();
    for (int32 I = 0; I < Flames.Num(); ++I)
    {
        UStaticMeshComponent* Flame = Flames[I];
        Flame->SetVisibility(Blaze > 0.f);
        if (Blaze <= 0.f)
        {
            continue;
        }
        // Like the body, not drawn in its own first-person view: it would fill it.
        Flame->SetOwnerNoSee(Body && Body->bOwnerNoSee);
        const FFlameSpot& Spot = FlameSpots[I];
        const float Flicker = 1.f + 0.35f * FMath::PerlinNoise1D(Now * 5.f + I * 13.7f);
        const FVector Size = FVector(0.3, 0.3, 0.62 * Flicker) * Spot.Size * Blaze;
        const FVector At = Body && Body->DoesSocketExist(Spot.Bone) ? Body->GetSocketLocation(Spot.Bone) : GetOwner()->GetActorLocation();
        Flame->SetWorldLocationAndRotation(At + Up * Size.Z * 28.0, FRotationMatrix::MakeFromZ(Up).ToQuat());
        Flame->SetWorldScale3D(Size);
    }
    Glow->SetIntensity(GlowCandelas * Blaze * (1.f + 0.4f * FMath::PerlinNoise1D(Now * 6.f)));
}

void UNexusHealthComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
    Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
    if (IsBurning())
    {
        const float Burned = FMath::Min(DeltaTime, BurnLeft);
        BurnLeft -= Burned;
        Harm(BurnPerSecond * Burned);
    }
    else if (!bServerHealth) // online, healing is the server's too
    {
        SinceHarm += DeltaTime;
        if (SinceHarm > RecoverAfter)
        {
            Health = FMath::Min(MaxHealth, Health + RecoverPerSecond * DeltaTime);
        }
    }
    UpdateFlames(DeltaTime);
    if (UNexusHUDComponent* HUD = GetOwner()->FindComponentByClass<UNexusHUDComponent>())
    {
        HUD->Health01 = Health / FMath::Max(MaxHealth, 1.f);
        HUD->Burning01 = Blaze;
    }
}

#undef LOCTEXT_NAMESPACE
