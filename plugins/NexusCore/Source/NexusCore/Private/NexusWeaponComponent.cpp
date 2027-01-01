#include "NexusWeaponComponent.h"

#include "Animation/AnimInstance.h"
#include "Animation/AnimSequenceBase.h"
#include "Components/CapsuleComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/PoseableMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/DamageEvents.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/DamageType.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "NexusAvatarComponent.h"
#include "NexusItemStoreSubsystem.h"
#include "NexusNetSubsystem.h"
#include "NexusRemoteNpc.h"
#include "NexusTerrainToolComponent.h"
#include "NexusUIStyle.h"
#include "NexusWeaponHUDComponent.h"
#include "NexusZoneRegistry.h"
#include "Sound/SoundBase.h"

#define LOCTEXT_NAMESPACE "NexusWeapon"

namespace NexusWeaponDetail
{
const FName HandSocket(TEXT("HandGrip_R"));
const FName OffHandSocket(TEXT("HandGrip_L"));
const FName HeadBone(TEXT("head"));
const FName HeadCutout(TEXT("Head Cutout"));
const FName AnimSlot(TEXT("DefaultSlot"));

/** MM_Pistol_Equip opens with the hand going down to the hip; start where it comes back up. */
constexpr float DrawAnimStart = 0.55f;
constexpr float DrawTime = 0.55f;

constexpr float SlideCycleTime = 0.09f;
constexpr float FlashTime = 0.05f;

/**
 * Where things happen in MM_Pistol_Reload, as fractions of its length:
 * the left hand leaves the grip, fetches a magazine from the hip, seats
 * it, then racks the slide.
 */
constexpr float MagOut = 0.14f;
constexpr float MagGone = 0.25f;
constexpr float MagFetched = 0.31f;
constexpr float MagAtWell = 0.46f;
constexpr float MagSeated = 0.55f;
constexpr float SlidePulled = 0.66f;
constexpr float SlideBack = 0.71f;
constexpr float SlideReleased = 0.76f;

/** How far a first-person gun has kicked, 0..1, this long after a shot. */
float Recoil(float SinceShot)
{
    constexpr float Rise = 0.035f, Settle = 0.24f;
    return SinceShot < 0.f      ? 0.f
           : SinceShot < Rise ? SinceShot / Rise
                              : FMath::Square(1.f - FMath::Min((SinceShot - Rise) / Settle, 1.f));
}

/**
 * A first-person slash, in camera space: drawn back to the right, across
 * the view as the swing lands, then back to rest. The body's own swing
 * passes mostly outside a first-person view.
 */
FTransform Slash(float Time, float HitDelay)
{
    struct FKey
    {
        float At; // in HitDelays
        FRotator Turn;
        FVector Move;
    };
    static const FKey Keys[] = {
        {0.f, FRotator::ZeroRotator, FVector::ZeroVector},
        {0.55f, FRotator(8.f, 14.f, 0.f), FVector(-4.f, 6.f, 4.f)},
        {1.f, FRotator(-4.f, -16.f, 0.f), FVector(12.f, -8.f, 2.f)},
        {1.2f, FRotator(-14.f, -38.f, 0.f), FVector(6.f, -14.f, -4.f)},
        {1.9f, FRotator::ZeroRotator, FVector::ZeroVector},
    };
    const float At = HitDelay > 0.f ? Time / HitDelay : -1.f;
    for (int32 Next = 1; Next < UE_ARRAY_COUNT(Keys); ++Next)
    {
        const FKey& From = Keys[Next - 1];
        const FKey& To = Keys[Next];
        if (At >= From.At && At < To.At)
        {
            const float Alpha = FMath::SmoothStep(From.At, To.At, At);
            return FTransform(FMath::Lerp(From.Turn, To.Turn, Alpha), FMath::Lerp(From.Move, To.Move, Alpha));
        }
    }
    return FTransform::Identity;
}
} // namespace NexusWeaponDetail

UNexusWeaponComponent::UNexusWeaponComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.TickGroup = TG_PostUpdateWork; // after the body's pose, which the magazine follows
}

const FNexusWeaponStats* UNexusWeaponComponent::Stats() const
{
    const UNexusItemDefinition* Item = GetEquippedItem();
    return Item ? &Item->Weapon : nullptr;
}

UNexusInventoryComponent* UNexusWeaponComponent::Bag() const
{
    return GetOwner() ? GetOwner()->FindComponentByClass<UNexusInventoryComponent>() : nullptr;
}

USkeletalMeshComponent* UNexusWeaponComponent::BodyMesh() const
{
    const ACharacter* Character = Cast<ACharacter>(GetOwner());
    return Character ? Character->GetMesh() : nullptr;
}

bool UNexusWeaponComponent::IsLocalPlayerPawn() const
{
    const APawn* Pawn = Cast<APawn>(GetOwner());
    return Pawn && Pawn->IsLocallyControlled() && Pawn->IsPlayerControlled();
}

void UNexusWeaponComponent::Notify(const FText& Text, bool bProblem) const
{
    if (UNexusInventoryComponent* Inventory = Bag())
    {
        Inventory->PushNotice(Text, bProblem ? NexusUI::Red() : NexusUI::Muted());
    }
}

bool UNexusWeaponComponent::IsFirearmDrawn() const
{
    const FNexusWeaponStats* Weapon = Stats();
    return bDrawn && Weapon && Weapon->Style == ENexusWeaponStyle::Firearm;
}

int32 UNexusWeaponComponent::GetReserveRounds() const
{
    const FNexusWeaponStats* Weapon = Stats();
    const UNexusInventoryComponent* Inventory = Bag();
    return Weapon && Weapon->AmmoItem && Inventory ? Inventory->CountInBag(Weapon->AmmoItem) : 0;
}

// --- Equipping ---

bool UNexusWeaponComponent::EquipFromBag(int32 BagSlotIndex)
{
    UNexusInventoryComponent* Inventory = Bag();
    if (!Inventory || !Inventory->BagSlots.IsValidIndex(BagSlotIndex))
    {
        return false;
    }
    FNexusInventorySlot& Slot = Inventory->BagSlots[BagSlotIndex];
    if (!Slot.bOccupied || !Slot.Item || !Slot.Item->IsEquippable())
    {
        return false;
    }
    SetDrawn(false, false);
    Swap(Slot, Equipped); // whatever was equipped goes where the new weapon was
    NextAttackAnim = 0;
    SetDrawn(true, true);
    return true;
}

bool UNexusWeaponComponent::Unequip()
{
    UNexusInventoryComponent* Inventory = Bag();
    if (!GetEquippedItem() || !Inventory)
    {
        return false;
    }
    FNexusInventorySlot Slot = Equipped;
    if (!Inventory->StoreInBag(Slot))
    {
        Notify(LOCTEXT("NoRoom", "Bag full"), true);
        return false;
    }
    SetDrawn(false, false);
    Equipped = FNexusInventorySlot();
    return true;
}

bool UNexusWeaponComponent::DropEquipped()
{
    UNexusInventoryComponent* Inventory = Bag();
    if (!GetEquippedItem() || !Inventory || !Inventory->DropInFront(Equipped.Item, 1, Equipped.LoadedRounds))
    {
        return false;
    }
    SetDrawn(false, false);
    Equipped = FNexusInventorySlot();
    return true;
}

void UNexusWeaponComponent::ToggleDrawn()
{
    if (GetEquippedItem())
    {
        bDrawn ? Holster() : Draw();
        return;
    }
    const UNexusInventoryComponent* Inventory = Bag();
    const int32 First = Inventory ? Inventory->BagSlots.IndexOfByPredicate([](const FNexusInventorySlot& Slot) {
        return Slot.bOccupied && Slot.Item && Slot.Item->IsEquippable();
    })
                                  : INDEX_NONE;
    if (First == INDEX_NONE || !EquipFromBag(First))
    {
        Notify(LOCTEXT("NoWeapon", "No weapon in your bag"), true);
    }
}

void UNexusWeaponComponent::Draw()
{
    SetDrawn(true, true);
}

void UNexusWeaponComponent::Holster()
{
    SetDrawn(false, true);
}

void UNexusWeaponComponent::SetDrawn(bool bNew, bool bAnimate)
{
    const FNexusWeaponStats* Weapon = Stats();
    if (bDrawn == bNew || (bNew && !Weapon))
    {
        return;
    }
    CancelReload();
    bSwinging = false;
    bDrawn = bNew;

    USkeletalMeshComponent* Body = BodyMesh();
    if (bDrawn)
    {
        // One thing in hand at a time.
        if (UNexusTerrainToolComponent* Tool = GetOwner()->FindComponentByClass<UNexusTerrainToolComponent>())
        {
            Tool->Holster();
        }
        BuildHeldModels();
        UClass* AnimClass = Weapon->AnimClass.LoadSynchronous();
        if (Body && AnimClass)
        {
            UsualAnimClass = Body->GetAnimClass();
            Body->SetAnimInstanceClass(AnimClass);
            bAnimClassChanged = true;
        }
        PoseFirstPersonArms(true);
        if (bAnimate)
        {
            PlayAnim(Weapon->DrawAnim, 0.1f, 0.2f, NexusWeaponDetail::DrawAnimStart);
            ReadyAt = GetWorld()->GetTimeSeconds() + NexusWeaponDetail::DrawTime;
        }
    }
    else
    {
        if (Body && Body->GetAnimInstance())
        {
            Body->GetAnimInstance()->Montage_Stop(0.1f);
        }
        if (Body && bAnimClassChanged)
        {
            Body->SetAnimInstanceClass(UsualAnimClass);
        }
        bAnimClassChanged = false;
        PoseFirstPersonArms(false);
        DestroyHeldModels();
    }
    UpdateHUD();
}

void UNexusWeaponComponent::HandleTerrainTool(bool bToolEquipped)
{
    if (bToolEquipped)
    {
        Holster();
    }
}

// --- Attacking ---

ENexusAttackResult UNexusWeaponComponent::Attack()
{
    const FNexusWeaponStats* Weapon = Stats();
    UWorld* World = GetWorld();
    if (!bDrawn || !Weapon || !World)
    {
        return ENexusAttackResult::NotDrawn;
    }
    const double Now = World->GetTimeSeconds();
    if (Now < ReadyAt || IsReloading())
    {
        return ENexusAttackResult::Busy;
    }
    ReadyAt = Now + Weapon->Interval;

    if (Weapon->Style == ENexusWeaponStyle::Melee)
    {
        // Swing where the view points, whichever way the body was facing.
        if (const APawn* Pawn = Cast<APawn>(GetOwner()))
        {
            GetOwner()->SetActorRotation(FRotator(0.f, Pawn->GetControlRotation().Yaw, 0.f));
        }
        if (!Weapon->AttackAnims.IsEmpty())
        {
            PlayAnim(Weapon->AttackAnims[NextAttackAnim++ % Weapon->AttackAnims.Num()], 0.08f, 0.2f);
        }
        bSwinging = true;
        SwungAt = Now;
        SwingLandsAt = Now + Weapon->HitDelay;
        return ENexusAttackResult::Swung;
    }

    if (Equipped.LoadedRounds <= 0)
    {
        PlayAnim(Weapon->DryFireAnim, 0.05f, 0.1f, 0.f, false);
        Notify(GetReserveRounds() > 0 || !Weapon->AmmoItem
                   ? LOCTEXT("EmptyReload", "Empty: reload")
                   : FText::Format(LOCTEXT("EmptyNoAmmo", "Empty: you need {0}"), Weapon->AmmoItem->DisplayName),
               true);
        return ENexusAttackResult::Empty;
    }
    Shoot(*Weapon);
    return ENexusAttackResult::Fired;
}

void UNexusWeaponComponent::Shoot(const FNexusWeaponStats& Weapon)
{
    --Equipped.LoadedRounds;
    LastShotAt = GetWorld()->GetTimeSeconds();
    if (!Weapon.AttackAnims.IsEmpty())
    {
        PlayAnim(Weapon.AttackAnims[NextAttackAnim++ % Weapon.AttackAnims.Num()], 0.02f, 0.15f, 0.f, false);
    }

    const APawn* Pawn = Cast<APawn>(GetOwner());
    AController* Controller = Pawn ? Pawn->GetController() : nullptr;
    if (USoundBase* Sound = Weapon.FireSound.LoadSynchronous())
    {
        UGameplayStatics::PlaySoundAtLocation(this, Sound, GetOwner()->GetActorLocation());
    }
    if (MuzzleFlash)
    {
        MuzzleFlash->SetVisibility(true);
    }
    if (!Controller)
    {
        return;
    }

    // Aim with the camera, but shoot from the player: a third-person camera
    // can see round a corner the gun can't.
    FVector ViewLoc;
    FRotator ViewRot;
    Controller->GetPlayerViewPoint(ViewLoc, ViewRot);
    const FVector ViewDir = ViewRot.Vector();
    const FVector Eye = Pawn->GetPawnViewLocation();
    const double ToPawn = FMath::Max(0.0, FVector::DotProduct(Eye - ViewLoc, ViewDir));
    const FVector AimStart = ViewLoc + ViewDir * ToPawn;
    const FVector AimEnd = AimStart + ViewDir * Weapon.Range;

    FCollisionQueryParams Params(SCENE_QUERY_STAT(NexusWeaponShot), true, GetOwner());
    Params.bReturnPhysicalMaterial = true;
    // Characters ignore the visibility channel, so look for them separately
    // and keep whichever is nearer.
    auto Trace = [this, &Params](const FVector& From, const FVector& To, FHitResult& Out) {
        const bool bWorld = GetWorld()->LineTraceSingleByChannel(Out, From, To, ECC_Visibility, Params);
        FHitResult Body;
        if (GetWorld()->LineTraceSingleByObjectType(Body, From, bWorld ? Out.ImpactPoint : To,
                                                    FCollisionObjectQueryParams(ECC_Pawn), Params))
        {
            Out = Body;
            return true;
        }
        return bWorld;
    };
    FHitResult Hit;
    const FVector AimPoint = Trace(AimStart, AimEnd, Hit) ? FVector(Hit.ImpactPoint) : AimEnd;
    const FVector Direction = (AimPoint - Eye).GetSafeNormal();
    if (Trace(Eye, AimPoint + Direction * 5.0, Hit))
    {
        StrikeActor(Hit, Direction, Weapon.Damage, 400.f);
    }

    // A little muzzle climb, for the player to pull back down.
    if (APlayerController* PC = Cast<APlayerController>(Controller))
    {
        FRotator Kicked = PC->GetControlRotation();
        Kicked.Pitch = FMath::Min(FRotator::NormalizeAxis(Kicked.Pitch) + 0.7, 85.0);
        Kicked.Yaw += FMath::FRandRange(-0.25, 0.25);
        PC->SetControlRotation(Kicked);
    }
}

void UNexusWeaponComponent::LandSwing()
{
    bSwinging = false;
    const FNexusWeaponStats* Weapon = Stats();
    const APawn* Pawn = Cast<APawn>(GetOwner());
    if (!Weapon || !Pawn)
    {
        return;
    }
    const FVector Forward = Pawn->GetActorForwardVector();
    const FVector From = Pawn->GetActorLocation() + FVector(0.f, 0.f, 30.f);
    TArray<FHitResult> Hits;
    FCollisionObjectQueryParams Objects;
    Objects.AddObjectTypesToQuery(ECC_Pawn);
    Objects.AddObjectTypesToQuery(ECC_PhysicsBody);
    GetWorld()->SweepMultiByObjectType(Hits, From, From + Forward * Weapon->Range, FQuat::Identity, Objects,
                                       FCollisionShape::MakeSphere(45.f),
                                       FCollisionQueryParams(SCENE_QUERY_STAT(NexusWeaponSwing), false, Pawn));
    TSet<AActor*> Struck;
    for (const FHitResult& Hit : Hits)
    {
        AActor* Target = Hit.GetActor();
        FHitResult Wall;
        // Not through walls. Aim at the middle of what was hit: an NPC's actor
        // location is at its feet, which a slope would hide.
        const FVector Middle = Hit.GetComponent() ? Hit.GetComponent()->Bounds.Origin
                                                  : (Target ? Target->GetActorLocation() : FVector::ZeroVector);
        if (!Target || Struck.Contains(Target) ||
            (GetWorld()->LineTraceSingleByObjectType(Wall, From, Middle, FCollisionObjectQueryParams(ECC_WorldStatic),
                                                     FCollisionQueryParams(SCENE_QUERY_STAT(NexusWeaponSwing), false, Pawn))))
        {
            continue;
        }
        Struck.Add(Target);
        StrikeActor(Hit, Forward, Weapon->Damage, 300.f);
    }
}

bool UNexusWeaponComponent::IsCombatAllowed(const FVector& At) const
{
    const UNexusZoneRegistry* Zones = UNexusZoneRegistry::Get(this);
    return !Zones || Zones->IsCombatAllowedAt(At);
}

void UNexusWeaponComponent::StrikeActor(const FHitResult& Hit, const FVector& Direction, float Damage, float Impulse)
{
    // Loose objects get knocked about anywhere.
    UPrimitiveComponent* Component = Hit.GetComponent();
    if (Component && Component->IsSimulatingPhysics(Hit.BoneName))
    {
        Component->AddImpulseAtLocation(Direction * Impulse, Hit.ImpactPoint, Hit.BoneName);
    }
    AActor* Target = Hit.GetActor();
    if (!Target || Damage <= 0.f)
    {
        return;
    }
    if (!IsCombatAllowed(GetOwner()->GetActorLocation()) || !IsCombatAllowed(Target->GetActorLocation()))
    {
        if (Target->IsA<APawn>())
        {
            Notify(LOCTEXT("NoCombat", "Combat is not allowed here"), true);
        }
        return;
    }
    // A server NPC: its health is the server's (nexus_combat), so the hit is
    // only a request. The answer shows through the snapshots (its health bar)
    // and, if it dies, NPC_KILLED.
    if (ANexusRemoteNpc* Npc = Cast<ANexusRemoteNpc>(Target))
    {
        UGameInstance* GI = GetWorld() ? GetWorld()->GetGameInstance() : nullptr;
        UNexusNetSubsystem* Net = GI ? GI->GetSubsystem<UNexusNetSubsystem>() : nullptr;
        const FNexusWeaponStats* Weapon = Stats();
        if (Net && Weapon && !Npc->IsDying())
        {
            // The server measures centre to centre: the weapon reaches the NPC's
            // edge, so add its size, plus slack for the server's view of where we are.
            const float Reach = Weapon->Range + Npc->GetHitRadius() + 100.f;
            const ENexusDamageType Type =
                Weapon->Style == ENexusWeaponStyle::Melee ? ENexusDamageType::Slash : ENexusDamageType::Pierce;
            // Where it struck, for the damage number; a swing that starts inside it has no impact point.
            const FVector At = Hit.bStartPenetrating ? Npc->Hitbox->GetComponentLocation() : FVector(Hit.ImpactPoint);
            Net->RequestNpcHit(Npc->InstanceId, Damage, Reach, Type, At);
        }
        return;
    }
    const APawn* Pawn = Cast<APawn>(GetOwner());
    UGameplayStatics::ApplyPointDamage(Target, Damage, Direction, Hit, Pawn ? Pawn->GetController() : nullptr, GetOwner(),
                                       UDamageType::StaticClass());
}

// --- Reloading ---

bool UNexusWeaponComponent::Reload()
{
    const FNexusWeaponStats* Weapon = Stats();
    if (!IsFirearmDrawn() || IsReloading() || GetWorld()->GetTimeSeconds() < ReadyAt || Equipped.LoadedRounds >= Weapon->MagazineSize)
    {
        return false;
    }
    if (Weapon->AmmoItem && GetReserveRounds() <= 0)
    {
        Notify(FText::Format(LOCTEXT("NoAmmo", "No {0} in your bag"), Weapon->AmmoItem->DisplayName), true);
        return false;
    }
    const float Length = PlayAnim(Weapon->ReloadAnim, 0.1f, 0.15f);
    ReloadLength = Length > 0.f ? Length : 1.5f;
    ReloadStartedAt = GetWorld()->GetTimeSeconds();
    bReloadedFromEmpty = Equipped.LoadedRounds == 0;
    return true;
}

void UNexusWeaponComponent::CancelReload()
{
    ReloadLength = 0.f;
}

void UNexusWeaponComponent::FinishReload()
{
    ReloadLength = 0.f;
    const FNexusWeaponStats* Weapon = Stats();
    UNexusInventoryComponent* Inventory = Bag();
    if (!Weapon || !Inventory)
    {
        return;
    }
    // Whatever is in the bag now: rounds dropped or banked since the reload began don't count.
    const int32 Missing = FMath::Max(0, Weapon->MagazineSize - Equipped.LoadedRounds);
    Equipped.LoadedRounds += Weapon->AmmoItem ? Inventory->TakeFromBag(Weapon->AmmoItem, Missing) : Missing;
}

float UNexusWeaponComponent::PlayAnim(const TSoftObjectPtr<UAnimSequenceBase>& Anim, float BlendIn, float BlendOut, float StartAt, bool bOnArms) const
{
    UAnimSequenceBase* Sequence = Anim.LoadSynchronous();
    USkeletalMeshComponent* Body = BodyMesh();
    UAnimInstance* Instance = Body ? Body->GetAnimInstance() : nullptr;
    if (!Sequence)
    {
        return 0.f;
    }
    // First-person melee swings are Slash instead.
    const bool bArms = bOnArms && UsualArmsAnimClass && Stats() && Stats()->Style != ENexusWeaponStyle::Melee;
    const USkeletalMeshComponent* Arms = bArms ? FirstPersonArms() : nullptr;
    for (UAnimInstance* Each : {Instance, Arms ? Arms->GetAnimInstance() : nullptr})
    {
        if (Each)
        {
            Each->PlaySlotAnimationAsDynamicMontage(Sequence, NexusWeaponDetail::AnimSlot, BlendIn, BlendOut, 1.f, 1, -1.f, StartAt);
        }
    }
    return Sequence->GetPlayLength() - StartAt;
}

// --- The held model ---

void UNexusWeaponComponent::BuildHeldModels()
{
    DestroyHeldModels();
    const UNexusItemDefinition* Item = GetEquippedItem();
    AActor* Owner = GetOwner();
    if (!Item || !Owner)
    {
        return;
    }
    USkeletalMesh* Rigged = Item->Weapon.HeldMesh.LoadSynchronous();
    UStaticMesh* Static = Rigged ? nullptr : Item->WorldMesh.LoadSynchronous();
    if (!Rigged && !Static)
    {
        return;
    }
    const int32 SlideMaterial =
        Rigged ? Rigged->GetMaterials().IndexOfByPredicate(
                     [Item](const FSkeletalMaterial& M) { return M.MaterialSlotName == Item->Weapon.SlideMaterial; })
               : INDEX_NONE;

    auto Prepare = [Owner](UPrimitiveComponent* Part, USceneComponent* Parent, bool bCastShadow) {
        Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Part->SetGenerateOverlapEvents(false);
        Part->SetCanEverAffectNavigation(false);
        Part->SetCastShadow(bCastShadow);
        Part->SetupAttachment(Parent);
        Part->RegisterComponent();
    };

    TArray<USkeletalMeshComponent*> Bodies;
    Owner->GetComponents(Bodies);
    for (USkeletalMeshComponent* Body : Bodies)
    {
        if (!Body->GetSkeletalMeshAsset() || !Body->DoesSocketExist(NexusWeaponDetail::HandSocket))
        {
            continue;
        }
        FNexusHeldWeapon& Copy = Held.AddDefaulted_GetRef();
        Copy.Body = Body;
        Copy.Root = NewObject<USceneComponent>(Owner, NAME_None, RF_Transient);
        Copy.Root->SetupAttachment(Body, NexusWeaponDetail::HandSocket);
        Copy.Root->SetRelativeTransform(Item->Weapon.HeldOffset);
        Copy.Root->RegisterComponent();
        if (Static)
        {
            UStaticMeshComponent* Part = NewObject<UStaticMeshComponent>(Owner, NAME_None, RF_Transient);
            Part->SetStaticMesh(Static);
            Prepare(Part, Copy.Root, Body->CastShadow);
            Copy.Frame = Part;
            continue;
        }

        // Poseable: the magazine bone is moved by hand during a reload.
        auto MakePart = [&](bool bSlide) {
            UPoseableMeshComponent* Part = NewObject<UPoseableMeshComponent>(Owner, NAME_None, RF_Transient);
            Part->SetSkinnedAssetAndUpdate(Rigged);
            Prepare(Part, Copy.Root, Body->CastShadow);
            if (SlideMaterial != INDEX_NONE)
            {
                for (int32 Lod = 0; Lod < Part->GetNumLODs(); ++Lod)
                {
                    for (int32 M = 0; M < Rigged->GetMaterials().Num(); ++M)
                    {
                        Part->ShowMaterialSection(M, M, (M == SlideMaterial) == bSlide, Lod);
                    }
                }
            }
            return Part;
        };
        Copy.Frame = MakePart(false);
        if (SlideMaterial != INDEX_NONE)
        {
            Copy.Slide = MakePart(true);
        }
    }

    // One flash, at the third-person muzzle: it lights the scene either way.
    if (!Held.IsEmpty() && Item->Weapon.Style == ENexusWeaponStyle::Firearm)
    {
        MuzzleFlash = NewObject<UPointLightComponent>(Owner, NAME_None, RF_Transient);
        MuzzleFlash->SetupAttachment(Held[0].Root);
        MuzzleFlash->SetRelativeLocation(Item->Weapon.Muzzle);
        MuzzleFlash->SetIntensityUnits(ELightUnits::Candelas);
        MuzzleFlash->SetIntensity(60.f);
        MuzzleFlash->SetAttenuationRadius(600.f);
        MuzzleFlash->SetLightColor(FLinearColor(1.f, 0.72f, 0.35f));
        MuzzleFlash->SetCastShadows(false);
        MuzzleFlash->SetVisibility(false);
        MuzzleFlash->RegisterComponent();
    }
    UpdateHeldModels();
}

void UNexusWeaponComponent::DestroyHeldModels()
{
    for (const FNexusHeldWeapon& Copy : Held)
    {
        for (USceneComponent* Part : TArray<USceneComponent*>{Copy.Frame, Copy.Slide, Copy.Root})
        {
            if (Part)
            {
                Part->DestroyComponent();
            }
        }
    }
    Held.Reset();
    if (MuzzleFlash)
    {
        MuzzleFlash->DestroyComponent();
        MuzzleFlash = nullptr;
    }
}

USkeletalMeshComponent* UNexusWeaponComponent::FirstPersonArms() const
{
    TInlineComponentArray<USkeletalMeshComponent*> Meshes(GetOwner());
    USkeletalMeshComponent** Arms = Meshes.FindByPredicate([](const USkeletalMeshComponent* Mesh) {
        return Mesh->FirstPersonPrimitiveType == EFirstPersonPrimitiveType::FirstPerson;
    });
    return Arms ? *Arms : nullptr;
}

void UNexusWeaponComponent::PoseFirstPersonArms(bool bWeapon)
{
    USkeletalMeshComponent* Arms = FirstPersonArms();
    const FNexusWeaponStats* Weapon = Stats();
    if (!Arms)
    {
        return;
    }
    UClass* AnimClass = bWeapon && Weapon ? Weapon->FirstPersonAnimClass.LoadSynchronous() : nullptr;
    if (AnimClass)
    {
        UsualArmsAnimClass = Arms->GetAnimClass();
        Arms->SetAnimInstanceClass(AnimClass);
        HideFirstPersonHead(true);
    }
    else if (UsualArmsAnimClass)
    {
        Arms->SetAnimInstanceClass(UsualArmsAnimClass);
        HideFirstPersonHead(false);
        Arms->SetRelativeTransform(FTransform::Identity);
        UsualArmsAnimClass = nullptr;
    }
}

void UNexusWeaponComponent::HideFirstPersonHead(bool bHide)
{
    USkeletalMeshComponent* Arms = FirstPersonArms();
    if (!Arms)
    {
        return;
    }
    if (bHide)
    {
        Arms->HideBoneByName(NexusWeaponDetail::HeadBone, PBO_None);
    }
    else
    {
        Arms->UnHideBoneByName(NexusWeaponDetail::HeadBone);
    }
    // M_Mannequin cuts away whatever is this close to the camera: fine for a head, but it leaves holes in raised arms.
    for (int32 Slot = 0; Slot < Arms->GetNumMaterials(); ++Slot)
    {
        UMaterialInstanceDynamic* Material = Arms->CreateDynamicMaterialInstance(Slot);
        float Usual = 0.f;
        if (Material && Material->GetScalarParameterDefaultValue(NexusWeaponDetail::HeadCutout, Usual))
        {
            Material->SetScalarParameterValue(NexusWeaponDetail::HeadCutout, bHide ? 0.f : Usual);
        }
    }
}

void UNexusWeaponComponent::HandleAppearance(const FNexusAvatarAppearance& Appearance)
{
    if (UsualArmsAnimClass)
    {
        HideFirstPersonHead(true); // a new body comes with its head and materials as they were
    }
}

void UNexusWeaponComponent::PlaceFirstPersonArms()
{
    const FNexusWeaponStats* Weapon = Stats();
    const APawn* Pawn = Cast<APawn>(GetOwner());
    const APlayerController* PC = Pawn ? Cast<APlayerController>(Pawn->GetController()) : nullptr;
    const USkeletalMeshComponent* Body = BodyMesh();
    USkeletalMeshComponent* Arms = UsualArmsAnimClass ? FirstPersonArms() : nullptr;
    if (!Weapon || !PC || !Body || !Arms || !Arms->IsVisible())
    {
        return;
    }
    FVector ViewLoc;
    FRotator ViewRot;
    PC->GetPlayerViewPoint(ViewLoc, ViewRot);
    // Where the arms are when looking straight ahead, then tilted with the view.
    const FTransform Level = Body->GetComponentTransform().GetRelativeTransform(FTransform(FRotator(0.f, ViewRot.Yaw, 0.f), ViewLoc));
    FTransform Placed = Level * Weapon->FirstPersonOffset;
    if (Weapon->Style == ENexusWeaponStyle::Melee)
    {
        Placed = Placed * NexusWeaponDetail::Slash(float(GetWorld()->GetTimeSeconds() - SwungAt), Weapon->HitDelay);
    }
    if (Weapon->Style == ENexusWeaponStyle::Firearm)
    {
        // Both hands kick up and back with the gun. (The body's firing animation turns each arm
        // by itself: from here that would pull the hands apart.)
        const float Kick = NexusWeaponDetail::Recoil(float(GetWorld()->GetTimeSeconds() - LastShotAt));
        const FVector Wrists(26.f, 5.f, -13.f);
        Placed = Placed * FTransform(-Wrists) * FTransform(FRotator(7.f * Kick, 0.f, 0.f), Wrists + FVector(-3.5f, 0.f, 0.8f) * Kick);
    }
    if (IsReloading())
    {
        // Hold the gun out a little: the hand that racks the slide would fill the view.
        const float Reloaded = float(GetWorld()->GetTimeSeconds() - ReloadStartedAt) / ReloadLength;
        const float Out = FMath::SmoothStep(0.f, 0.25f, Reloaded) * (1.f - FMath::SmoothStep(0.8f, 1.f, Reloaded));
        Placed.AddToTranslation(FVector(5.f, 0.f, -5.f) * Out);
    }
    Arms->SetWorldTransform(Placed * FTransform(ViewRot, ViewLoc));
}

void UNexusWeaponComponent::UpdateHeldModels()
{
    using namespace NexusWeaponDetail;
    const FNexusWeaponStats* Weapon = Stats();
    if (!Weapon || Held.IsEmpty())
    {
        return;
    }
    const double Now = GetWorld()->GetTimeSeconds();
    const float SinceShot = float(Now - LastShotAt);
    const float Reloaded = IsReloading() ? float(Now - ReloadStartedAt) / ReloadLength : -1.f;

    // Slide: 0 forward, 1 fully back. It cycles with each shot, stays back on
    // an empty magazine, and is racked at the end of a reload.
    float Back = Equipped.LoadedRounds == 0 ? FMath::Clamp(SinceShot / (SlideCycleTime * 0.4f), 0.f, 1.f)
                                            : 1.f - FMath::Clamp(FMath::Abs(SinceShot / SlideCycleTime * 2.f - 0.8f), 0.f, 1.f);
    if (Reloaded >= 0.f)
    {
        const float Start = bReloadedFromEmpty ? 1.f : 0.f;
        Back = Reloaded < SlideBack ? FMath::Max(Start, FMath::GetRangePct(SlidePulled, SlideBack, FMath::Clamp(Reloaded, SlidePulled, SlideBack)))
                                    : 1.f - FMath::GetRangePct(SlideBack, SlideReleased, FMath::Clamp(Reloaded, SlideBack, SlideReleased));
    }

    for (const FNexusHeldWeapon& Copy : Held)
    {
        if (!Copy.Body || !Copy.Root || !Copy.Frame)
        {
            continue;
        }
        // Seen by whoever sees that body, in the same first-person mode.
        const bool bShow = Copy.Body->IsVisible();
        for (UPrimitiveComponent* Part : {Copy.Frame.Get(), static_cast<UPrimitiveComponent*>(Copy.Slide.Get())})
        {
            if (Part)
            {
                Part->SetVisibility(bShow);
                Part->SetOwnerNoSee(Copy.Body->bOwnerNoSee);
                Part->SetOnlyOwnerSee(Copy.Body->bOnlyOwnerSee);
                Part->SetFirstPersonPrimitiveType(Copy.Body->FirstPersonPrimitiveType);
            }
        }
        if (Copy.Slide)
        {
            Copy.Slide->SetRelativeLocation(Weapon->SlideTravel * Back);
        }

        UPoseableMeshComponent* Gun = Cast<UPoseableMeshComponent>(Copy.Frame);
        const int32 Mag = Gun && !Weapon->MagazineBone.IsNone() ? Gun->GetBoneIndex(Weapon->MagazineBone) : INDEX_NONE;
        const USkeletalMesh* Asset = Mag != INDEX_NONE ? Cast<USkeletalMesh>(Gun->GetSkinnedAsset()) : nullptr;
        if (!Asset || !Gun->BoneSpaceTransforms.IsValidIndex(Mag))
        {
            continue;
        }
        const FReferenceSkeleton& Skeleton = Asset->GetRefSkeleton();
        const FTransform Seated = Skeleton.GetRefBonePose()[Mag];
        FTransform Pose = Seated;
        if (Reloaded >= MagOut && Reloaded < MagSeated)
        {
            FTransform Parent = FTransform::Identity;
            for (int32 Bone = Skeleton.GetParentIndex(Mag); Bone != INDEX_NONE; Bone = Skeleton.GetParentIndex(Bone))
            {
                Parent = Parent * Skeleton.GetRefBonePose()[Bone];
            }
            FTransform InGun = Seated * Parent;
            const FVector Well = InGun.GetLocation();
            const FVector Below = Well - FVector(0.0, 0.0, 11.0); // clear of the grip
            if (Reloaded < MagGone)
            {
                // The old magazine drops out.
                const float Out = FMath::Square(FMath::GetRangePct(MagOut, MagGone, Reloaded));
                InGun.SetLocation(FMath::Lerp(Well, Below - FVector(0.0, 0.0, 14.0), Out));
            }
            else if (Reloaded < MagFetched)
            {
                InGun.SetScale3D(FVector(0.001)); // out of sight while the hand is at the hip
            }
            else
            {
                // The new one comes up in the left hand and slides home.
                const FVector Hand = Gun->GetComponentTransform().InverseTransformPosition(Copy.Body->GetSocketLocation(OffHandSocket));
                InGun.SetLocation(Reloaded < MagAtWell
                                      ? FMath::Lerp(Hand, Below, FMath::SmoothStep(MagFetched + 0.08f, MagAtWell, Reloaded))
                                      : FMath::Lerp(Below, Well, FMath::GetRangePct(MagAtWell, MagSeated, Reloaded)));
            }
            Pose = InGun.GetRelativeTransform(Parent);
        }
        if (!Gun->BoneSpaceTransforms[Mag].Equals(Pose))
        {
            Gun->BoneSpaceTransforms[Mag] = Pose;
            Gun->MarkRefreshTransformDirty();
        }
    }
    if (MuzzleFlash && SinceShot > FlashTime)
    {
        MuzzleFlash->SetVisibility(false);
    }
}

void UNexusWeaponComponent::UpdateHUD() const
{
    UNexusWeaponHUDComponent* HUD = GetOwner() ? GetOwner()->FindComponentByClass<UNexusWeaponHUDComponent>() : nullptr;
    if (!HUD)
    {
        return;
    }
    const FNexusWeaponStats* Weapon = Stats();
    if (!IsFirearmDrawn())
    {
        HUD->ResourceKind = ENexusWeaponResourceKind::None;
        return;
    }
    HUD->ResourceKind = ENexusWeaponResourceKind::Ammo;
    HUD->AmmoInMag = Equipped.LoadedRounds;
    HUD->MagSize = Weapon->MagazineSize;
    HUD->ReserveAmmo = Weapon->AmmoItem ? GetReserveRounds() : -1;
    HUD->ReloadRemaining01 =
        IsReloading() ? FMath::Clamp(1.f - float(GetWorld()->GetTimeSeconds() - ReloadStartedAt) / ReloadLength, 0.001f, 1.f) : 0.f;
}

// --- Lifetime ---

void UNexusWeaponComponent::BeginPlay()
{
    Super::BeginPlay();
    if (UNexusTerrainToolComponent* Tool = GetOwner()->FindComponentByClass<UNexusTerrainToolComponent>())
    {
        Tool->OnEquippedChanged.AddUniqueDynamic(this, &UNexusWeaponComponent::HandleTerrainTool);
    }
    if (UNexusAvatarComponent* Avatar = GetOwner()->FindComponentByClass<UNexusAvatarComponent>())
    {
        Avatar->OnAppearanceChanged.AddUniqueDynamic(this, &UNexusWeaponComponent::HandleAppearance);
    }
    LoadFromStore();
}

void UNexusWeaponComponent::LoadFromStore()
{
    // A pawn can begin play before it is possessed (respawn), so TickComponent retries until it is.
    if (bLoadedFromStore || !IsLocalPlayerPawn())
    {
        return;
    }
    bLoadedFromStore = true;
    if (const UNexusItemStoreSubsystem* Store = UNexusItemStoreSubsystem::Get(this))
    {
        Equipped = Store->EquippedWeapon;
        SetDrawn(Store->bWeaponDrawn, false);
    }
}

void UNexusWeaponComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
    Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
    LoadFromStore();
    if (!bDrawn)
    {
        return;
    }
    const double Now = GetWorld()->GetTimeSeconds();
    if (IsReloading() && Now - ReloadStartedAt >= ReloadLength)
    {
        FinishReload();
    }
    if (bSwinging && Now >= SwingLandsAt)
    {
        LandSwing();
    }
    PlaceFirstPersonArms();
    UpdateHeldModels();
    UpdateHUD();
}

void UNexusWeaponComponent::EndPlay(const EEndPlayReason::Type Reason)
{
    if (bLoadedFromStore)
    {
        if (UNexusItemStoreSubsystem* Store = UNexusItemStoreSubsystem::Get(this))
        {
            Store->EquippedWeapon = Equipped;
            Store->bWeaponDrawn = bDrawn;
        }
    }
    DestroyHeldModels();
    Super::EndPlay(Reason);
}

#undef LOCTEXT_NAMESPACE
