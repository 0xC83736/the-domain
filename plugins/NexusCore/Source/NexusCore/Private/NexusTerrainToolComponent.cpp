#include "NexusTerrainToolComponent.h"

#include "Components/SceneComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Controller.h"
#include "GameFramework/Pawn.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Engine/GameInstance.h"
#include "NexusAvatarComponent.h"
#include "NexusNetSubsystem.h"
#include "NexusSandboxZone.h"
#include "NexusZoneBannerComponent.h"
#include "NexusZoneRegistry.h"
#include "UObject/ConstructorHelpers.h"

#define LOCTEXT_NAMESPACE "NexusTerrainTool"

// Named, not anonymous: unity builds put this file next to the avatar
// component's helpers of the same names.
namespace NexusTerrainToolDetail
{
const FName ColorParam(TEXT("Color"));

UStaticMesh* BasicShape(const TCHAR* Name)
{
    return LoadObject<UStaticMesh>(nullptr, *FString::Printf(TEXT("/Engine/BasicShapes/%s.%s"), Name, Name));
}

/** A bone's reference-pose transform in the mesh's own space. */
FTransform RefPoseComponentSpace(const USkeletalMesh* Mesh, FName Bone)
{
    const FReferenceSkeleton& Ref = Mesh->GetRefSkeleton();
    int32 Index = Ref.FindBoneIndex(Bone);
    FTransform Result = FTransform::Identity;
    while (Index != INDEX_NONE)
    {
        Result = Result * Ref.GetRefBonePose()[Index];
        Index = Ref.GetParentIndex(Index);
    }
    return Result;
}
} // namespace NexusTerrainToolDetail

UNexusTerrainToolComponent::UNexusTerrainToolComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.TickGroup = TG_PostUpdateWork; // after the camera has moved

    // Referenced from the class default, so it is cooked with the game.
    static ConstructorHelpers::FObjectFinder<UStaticMesh> Sphere(TEXT("/Engine/BasicShapes/Sphere.Sphere"));
    PreviewMesh = Sphere.Object;

    DisplayName = LOCTEXT("DisplayName", "Terrain Tool");
    // Held like a pistol in the reference pose: muzzle forward (+Y), in the palm.
    HeldOffset = FTransform(FRotator::ZeroRotator, FVector(4.0, 6.0, -9.0), FVector(1.4));
}

void UNexusTerrainToolComponent::Equip()
{
    SetEquipped(true);
}

void UNexusTerrainToolComponent::Holster()
{
    SetEquipped(false);
}

void UNexusTerrainToolComponent::ToggleEquipped()
{
    SetEquipped(!bEquipped);
}

void UNexusTerrainToolComponent::SetEquipped(bool bNew)
{
    if (bEquipped == bNew)
    {
        return;
    }
    bEquipped = bNew;
    if (!bEquipped)
    {
        Target = ENexusTerrainTarget::None;
        TargetZone.Reset();
    }
    UpdateHeldModel();
    UpdatePreview();
    OnEquippedChanged.Broadcast(bEquipped);
}

void UNexusTerrainToolComponent::UpdateHeldModel()
{
    AActor* Owner = GetOwner();
    if (!Owner)
    {
        return;
    }

    if (HeldModels.IsEmpty() && bEquipped)
    {
        // A small handheld emitter from basic shapes (100 cm across, so sizes
        // are in cm / 100): body, grip, barrel and a glowing tip. Laid out in
        // the tool's own space: +Y is the muzzle, +Z up.
        struct FPart
        {
            const TCHAR* Shape;
            FVector Offset;
            FRotator Rotation;
            FVector Size;
            bool bEmitter;
        };
        static const FPart Parts[] = {
            {TEXT("Cube"), FVector(0, 2, 3), FRotator::ZeroRotator, FVector(4.5, 16, 6), false},
            {TEXT("Cube"), FVector(0, -2, -3), FRotator(0, 0, -15), FVector(3.5, 4, 9), false},
            {TEXT("Cylinder"), FVector(0, 13, 4), FRotator(0, 0, 90), FVector(3, 3, 8), false},
            {TEXT("Sphere"), FVector(0, 17.5, 4), FRotator::ZeroRotator, FVector(3.2, 3.2, 3.2), true},
            {TEXT("Cube"), FVector(0, 1, 6.4), FRotator::ZeroRotator, FVector(1.2, 8, 0.8), true},
        };

        TArray<USkeletalMeshComponent*> Meshes;
        Owner->GetComponents(Meshes);
        for (USkeletalMeshComponent* Mesh : Meshes)
        {
            if (!Mesh->GetSkeletalMeshAsset() || Mesh->GetBoneIndex(HandBone) == INDEX_NONE)
            {
                continue;
            }
            // Placed in the mesh's reference pose, then carried by the hand.
            const FTransform BoneCS = NexusTerrainToolDetail::RefPoseComponentSpace(Mesh->GetSkeletalMeshAsset(), HandBone);
            const FTransform ModelCS(HeldOffset.GetRotation(), BoneCS.GetLocation() + HeldOffset.GetLocation(),
                                     HeldOffset.GetScale3D());

            USceneComponent* Root = NewObject<USceneComponent>(Owner, NAME_None, RF_Transient);
            Root->SetupAttachment(Mesh, HandBone);
            Root->SetRelativeTransform(ModelCS.GetRelativeTransform(BoneCS));
            Root->RegisterComponent();
            HeldModels.Add(Root);

            for (const FPart& Def : Parts)
            {
                UStaticMeshComponent* Part = NewObject<UStaticMeshComponent>(Owner, NAME_None, RF_Transient);
                Part->SetStaticMesh(NexusTerrainToolDetail::BasicShape(Def.Shape));
                Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
                Part->SetGenerateOverlapEvents(false);
                Part->SetCanEverAffectNavigation(false);
                Part->SetCastShadow(Mesh->CastShadow);
                Part->SetupAttachment(Root);
                Part->SetRelativeTransform(FTransform(Def.Rotation, Def.Offset, Def.Size / 100.0));
                Part->RegisterComponent();
                UMaterialInterface* Base = Def.bEmitter && PreviewMaterial ? PreviewMaterial.Get() : Part->GetMaterial(0);
                if (UMaterialInstanceDynamic* MID = Base ? Part->CreateDynamicMaterialInstance(0, Base) : nullptr)
                {
                    MID->SetVectorParameterValue(NexusTerrainToolDetail::ColorParam, Def.bEmitter ? EditableColor : FLinearColor(0.06f, 0.07f, 0.08f));
                    if (Def.bEmitter)
                    {
                        EmitterMIDs.Add(MID);
                    }
                }
                HeldParts.Add(Part);
            }
        }
    }

    // Each copy follows its hand: seen by whoever sees that body, in the
    // same first-person mode.
    for (USceneComponent* Root : HeldModels)
    {
        const USkeletalMeshComponent* Mesh = Root ? Cast<USkeletalMeshComponent>(Root->GetAttachParent()) : nullptr;
        if (!Mesh)
        {
            continue;
        }
        const bool bShow = bEquipped && Mesh->IsVisible();
        for (USceneComponent* Child : Root->GetAttachChildren())
        {
            if (UStaticMeshComponent* Part = Cast<UStaticMeshComponent>(Child))
            {
                Part->SetVisibility(bShow);
                Part->SetOwnerNoSee(Mesh->bOwnerNoSee);
                Part->SetOnlyOwnerSee(Mesh->bOnlyOwnerSee);
                Part->SetFirstPersonPrimitiveType(Mesh->FirstPersonPrimitiveType);
            }
        }
    }
}

void UNexusTerrainToolComponent::ShowRefusal(ENexusTerrainTarget InTarget, const FText& Reason)
{
    OnEditRefused.Broadcast(InTarget, Reason);
    if (UNexusZoneBannerComponent* Banner = GetOwner()->FindComponentByClass<UNexusZoneBannerComponent>())
    {
        Banner->ShowNotice(Reason);
    }
    else if (GEngine)
    {
        GEngine->AddOnScreenDebugMessage(static_cast<uint64>(GetUniqueID()), 2.f, ForbiddenColor.ToFColor(true),
                                         Reason.ToString());
    }
}

void UNexusTerrainToolComponent::HandleServerRefusal(int32 RequestId, const FString& Reason)
{
    if (PendingServerEdits.Remove(RequestId))
    {
        ShowRefusal(ENexusTerrainTarget::Forbidden, FText::FromString(Reason));
    }
}

FText UNexusTerrainToolComponent::RefusalReason(ENexusTerrainTarget InTarget)
{
    switch (InTarget)
    {
    case ENexusTerrainTarget::None:
        return LOCTEXT("NoTarget", "Nothing within reach to dig or build on");
    case ENexusTerrainTarget::Forbidden:
        return LOCTEXT("Forbidden", "Building is not allowed here");
    case ENexusTerrainTarget::NotSandbox:
        return LOCTEXT("NotSandbox", "This ground can't be dug: find a dig site or creator plot");
    default:
        return FText::GetEmpty();
    }
}

bool UNexusTerrainToolComponent::IsLocallyControlled() const
{
    const APawn* Pawn = Cast<APawn>(GetOwner());
    return Pawn && Pawn->IsLocallyControlled() && Pawn->IsPlayerControlled();
}

void UNexusTerrainToolComponent::EndPlay(const EEndPlayReason::Type Reason)
{
    if (UNexusNetSubsystem* Net = GetWorld() && GetWorld()->GetGameInstance()
                                      ? GetWorld()->GetGameInstance()->GetSubsystem<UNexusNetSubsystem>()
                                      : nullptr)
    {
        Net->OnTerrainEditRefused.RemoveDynamic(this, &UNexusTerrainToolComponent::HandleServerRefusal);
    }
    if (Preview)
    {
        Preview->DestroyComponent();
        Preview = nullptr;
    }
    for (UStaticMeshComponent* Part : HeldParts)
    {
        if (Part)
        {
            Part->DestroyComponent();
        }
    }
    for (USceneComponent* Root : HeldModels)
    {
        if (Root)
        {
            Root->DestroyComponent();
        }
    }
    HeldParts.Reset();
    HeldModels.Reset();
    EmitterMIDs.Reset();
    Super::EndPlay(Reason);
}

void UNexusTerrainToolComponent::TickComponent(float DeltaTime, ELevelTick TickType,
                                               FActorComponentTickFunction* ThisTickFunction)
{
    Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
    UpdateTarget();
    UpdatePreview();
    UpdateHeldModel();
}

void UNexusTerrainToolComponent::UpdateTarget()
{
    Target = ENexusTerrainTarget::None;
    TargetZone.Reset();

    const APawn* Pawn = Cast<APawn>(GetOwner());
    const AController* Controller = Pawn ? Pawn->GetController() : nullptr;
    UWorld* World = GetWorld();
    if (!bEquipped || !Controller || !World || !IsLocallyControlled())
    {
        return;
    }

    FVector ViewLoc;
    FRotator ViewRot;
    Controller->GetPlayerViewPoint(ViewLoc, ViewRot);
    // Measure reach from the pawn, not the camera: a third-person camera
    // sits several metres behind it.
    const FVector Dir = ViewRot.Vector();
    const double CameraToPawn = FMath::Max(0.0, FVector::DotProduct(Pawn->GetActorLocation() - ViewLoc, Dir));
    const FVector End = ViewLoc + Dir * (CameraToPawn + Reach);

    FHitResult Hit;
    FCollisionQueryParams Params(SCENE_QUERY_STAT(NexusTerrainTool), /*bTraceComplex=*/true, Pawn);
    if (!World->LineTraceSingleByChannel(Hit, ViewLoc, End, ECC_Visibility, Params))
    {
        return;
    }
    TargetLocation = Hit.ImpactPoint;

    ANexusSandboxZone* Zone = Cast<ANexusSandboxZone>(Hit.GetActor());
    if (!Zone)
    {
        Target = ENexusTerrainTarget::NotSandbox;
        return;
    }
    TargetZone = Zone;
    const UNexusZoneRegistry* Registry = UNexusZoneRegistry::Get(this);
    Target = !Registry || Registry->IsBuildingAllowedAt(TargetLocation) ? ENexusTerrainTarget::Editable
                                                                        : ENexusTerrainTarget::Forbidden;
}

void UNexusTerrainToolComponent::UpdatePreview()
{
    // No brush while the avatar editor is open: the camera is turned round
    // and the preview would only get in the way.
    const UNexusAvatarComponent* Avatar = GetOwner()->FindComponentByClass<UNexusAvatarComponent>();
    if (!bEquipped || !IsLocallyControlled() || !PreviewMesh || (Avatar && Avatar->IsEditorOpen()))
    {
        if (Preview)
        {
            Preview->SetVisibility(false);
        }
        return;
    }
    if (!Preview)
    {
        Preview = NewObject<UStaticMeshComponent>(GetOwner(), TEXT("TerrainToolPreview"), RF_Transient);
        Preview->SetStaticMesh(PreviewMesh);
        Preview->SetUsingAbsoluteLocation(true);
        Preview->SetUsingAbsoluteRotation(true);
        Preview->SetUsingAbsoluteScale(true);
        Preview->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Preview->SetCastShadow(false);
        Preview->SetCanEverAffectNavigation(false);
        Preview->SetOnlyOwnerSee(true); // other players don't see your brush
        if (PreviewMaterial)
        {
            PreviewMID = UMaterialInstanceDynamic::Create(PreviewMaterial, this);
            Preview->SetMaterial(0, PreviewMID);
        }
        Preview->RegisterComponent();
    }

    const bool bShow = Target != ENexusTerrainTarget::None;
    Preview->SetVisibility(bShow);
    if (!bShow)
    {
        return;
    }
    Preview->SetWorldLocation(TargetLocation);
    Preview->SetWorldScale3D(FVector(BrushRadius / 50.0)); // the basic sphere is 1 m across
    const FLinearColor Color = Target == ENexusTerrainTarget::Editable ? EditableColor : ForbiddenColor;
    if (PreviewMID)
    {
        PreviewMID->SetVectorParameterValue(NexusTerrainToolDetail::ColorParam, Color);
    }
    for (UMaterialInstanceDynamic* MID : EmitterMIDs)
    {
        MID->SetVectorParameterValue(NexusTerrainToolDetail::ColorParam, Color); // the tip glows like the brush
    }
}

ENexusTerrainEditResult UNexusTerrainToolComponent::Dig()
{
    return Edit(/*bAdd=*/false);
}

ENexusTerrainEditResult UNexusTerrainToolComponent::Build()
{
    return Edit(/*bAdd=*/true);
}

ENexusTerrainEditResult UNexusTerrainToolComponent::Edit(bool bAdd)
{
    if (!bEquipped)
    {
        return ENexusTerrainEditResult::NotEquipped; // the keys belong to whatever else is in hand
    }
    UpdateTarget();
    ANexusSandboxZone* Zone = TargetZone.Get();
    if (Target != ENexusTerrainTarget::Editable || !Zone)
    {
        ShowRefusal(Target, RefusalReason(Target));
        return Target == ENexusTerrainTarget::None ? ENexusTerrainEditResult::NoTarget
                                                   : ENexusTerrainEditResult::NotAllowed;
    }
    if (Zone->IsServerOwned())
    {
        // Online: the realm server decides, and sends the edit to everyone.
        UGameInstance* GI = GetWorld() ? GetWorld()->GetGameInstance() : nullptr;
        UNexusNetSubsystem* Net = GI ? GI->GetSubsystem<UNexusNetSubsystem>() : nullptr;
        const int32 Id = Net ? Net->RequestTerrainEdit(Zone, TargetLocation, BrushRadius, bAdd) : 0;
        if (!Id)
        {
            ShowRefusal(Target, LOCTEXT("Offline", "Not connected to the realm server"));
            return ENexusTerrainEditResult::NotAllowed;
        }
        Net->OnTerrainEditRefused.AddUniqueDynamic(this, &UNexusTerrainToolComponent::HandleServerRefusal);
        // Forget the ones the server has answered.
        for (auto It = PendingServerEdits.CreateIterator(); It; ++It)
        {
            if (!Net->IsTerrainRequestPending(*It))
            {
                It.RemoveCurrent();
            }
        }
        PendingServerEdits.Add(Id);
        return ENexusTerrainEditResult::Sent;
    }
    return Zone->ApplySphereEdit(TargetLocation, BrushRadius, bAdd) ? ENexusTerrainEditResult::Applied
                                                                    : ENexusTerrainEditResult::NoChange;
}

void UNexusTerrainToolComponent::AdjustBrush(float Steps)
{
    if (!bEquipped)
    {
        return;
    }
    BrushRadius = FMath::Clamp(BrushRadius + Steps * BrushStep, MinBrushRadius, MaxBrushRadius);
}

#undef LOCTEXT_NAMESPACE
