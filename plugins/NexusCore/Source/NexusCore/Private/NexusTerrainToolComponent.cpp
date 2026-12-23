#include "NexusTerrainToolComponent.h"

#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Controller.h"
#include "GameFramework/Pawn.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "NexusAvatarComponent.h"
#include "NexusSandboxZone.h"
#include "NexusZoneBannerComponent.h"
#include "NexusZoneRegistry.h"
#include "UObject/ConstructorHelpers.h"

#define LOCTEXT_NAMESPACE "NexusTerrainTool"

UNexusTerrainToolComponent::UNexusTerrainToolComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.TickGroup = TG_PostUpdateWork; // after the camera has moved

    // Referenced from the class default, so it is cooked with the game.
    static ConstructorHelpers::FObjectFinder<UStaticMesh> Sphere(TEXT("/Engine/BasicShapes/Sphere.Sphere"));
    PreviewMesh = Sphere.Object;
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
    if (Preview)
    {
        Preview->DestroyComponent();
        Preview = nullptr;
    }
    Super::EndPlay(Reason);
}

void UNexusTerrainToolComponent::TickComponent(float DeltaTime, ELevelTick TickType,
                                               FActorComponentTickFunction* ThisTickFunction)
{
    Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
    UpdateTarget();
    UpdatePreview();
}

void UNexusTerrainToolComponent::UpdateTarget()
{
    Target = ENexusTerrainTarget::None;
    TargetZone.Reset();

    const APawn* Pawn = Cast<APawn>(GetOwner());
    const AController* Controller = Pawn ? Pawn->GetController() : nullptr;
    UWorld* World = GetWorld();
    if (!Controller || !World || !IsLocallyControlled())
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
    if (!IsLocallyControlled() || !PreviewMesh || (Avatar && Avatar->IsEditorOpen()))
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
    if (PreviewMID)
    {
        PreviewMID->SetVectorParameterValue(TEXT("Color"),
                                            Target == ENexusTerrainTarget::Editable ? EditableColor : ForbiddenColor);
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
    UpdateTarget();
    ANexusSandboxZone* Zone = TargetZone.Get();
    if (Target != ENexusTerrainTarget::Editable || !Zone)
    {
        const FText Reason = RefusalReason(Target);
        OnEditRefused.Broadcast(Target, Reason);
        if (UNexusZoneBannerComponent* Banner = GetOwner()->FindComponentByClass<UNexusZoneBannerComponent>())
        {
            Banner->ShowNotice(Reason);
        }
        else if (GEngine)
        {
            GEngine->AddOnScreenDebugMessage(static_cast<uint64>(GetUniqueID()), 2.f, ForbiddenColor.ToFColor(true),
                                             Reason.ToString());
        }
        return Target == ENexusTerrainTarget::None ? ENexusTerrainEditResult::NoTarget
                                                   : ENexusTerrainEditResult::NotAllowed;
    }
    return Zone->ApplySphereEdit(TargetLocation, BrushRadius, bAdd) ? ENexusTerrainEditResult::Applied
                                                                    : ENexusTerrainEditResult::NoChange;
}

void UNexusTerrainToolComponent::AdjustBrush(float Steps)
{
    BrushRadius = FMath::Clamp(BrushRadius + Steps * BrushStep, MinBrushRadius, MaxBrushRadius);
}

#undef LOCTEXT_NAMESPACE
