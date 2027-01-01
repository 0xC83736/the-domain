#include "NexusAvatarComponent.h"

#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/SpringArmComponent.h"
#include "HAL/FileManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "NexusAvatarEditor.h"
#include "UObject/ConstructorHelpers.h"

DEFINE_LOG_CATEGORY_STATIC(LogNexusAvatar, Log, All);

namespace
{
const FName PaintTint(TEXT("Paint Tint"));
const FName LogoTint(TEXT("LogoTint"));
const FName Metallic(TEXT("MetalPaintMetallic"));
const FName Roughness(TEXT("MetalPaintRoughness"));
const FName ColorParam(TEXT("Color"));

/** The mannequins' torso is material slot 1; slot 0 is head and legs. */
constexpr int32 TorsoSlot = 1;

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
} // namespace

UNexusAvatarComponent::UNexusAvatarComponent()
{
    PrimaryComponentTick.bCanEverTick = false;
    MannyMesh = TSoftObjectPtr<USkeletalMesh>(
        FSoftObjectPath(TEXT("/Game/Characters/Mannequins/Meshes/SKM_Manny_Simple.SKM_Manny_Simple")));
    QuinnMesh = TSoftObjectPtr<USkeletalMesh>(
        FSoftObjectPath(TEXT("/Game/Characters/Mannequins/Meshes/SKM_Quinn_Simple.SKM_Quinn_Simple")));
    static ConstructorHelpers::FObjectFinder<UMaterialInterface> Shell(TEXT("/Engine/BasicShapes/BasicShapeMaterial"));
    ShellMaterial = Shell.Object;
}

FString UNexusAvatarComponent::GetProfilePath()
{
    return FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Avatar"), TEXT("Avatar.json")));
}

bool UNexusAvatarComponent::IsLocalPlayerPawn() const
{
    const APawn* Pawn = Cast<APawn>(GetOwner());
    return Pawn && Pawn->IsLocallyControlled() && Pawn->IsPlayerControlled();
}

USkeletalMeshComponent* UNexusAvatarComponent::BodyMesh() const
{
    if (const ACharacter* Character = Cast<ACharacter>(GetOwner()))
    {
        return Character->GetMesh();
    }
    return GetOwner() ? GetOwner()->FindComponentByClass<USkeletalMeshComponent>() : nullptr;
}

void UNexusAvatarComponent::BeginPlay()
{
    Super::BeginPlay();
    Appearance.Sanitize();
    if (APawn* Pawn = Cast<APawn>(GetOwner()))
    {
        Pawn->ReceiveControllerChangedDelegate.AddDynamic(this, &UNexusAvatarComponent::HandleControllerChanged);
    }
    if (!(bLoadProfile && IsLocalPlayerPawn() && LoadProfile()))
    {
        Apply();
    }
}

void UNexusAvatarComponent::HandleControllerChanged(APawn* Pawn, AController* OldController, AController* NewController)
{
    if (bLoadProfile && !bProfileLoaded && IsLocalPlayerPawn())
    {
        LoadProfile();
    }
}

void UNexusAvatarComponent::EndPlay(const EEndPlayReason::Type Reason)
{
    if (IsEditorOpen())
    {
        CloseEditor();
    }
    Super::EndPlay(Reason);
}

void UNexusAvatarComponent::SetAppearance(const FNexusAvatarAppearance& InAppearance)
{
    Appearance = InAppearance;
    Appearance.Sanitize();
    Apply();
}

bool UNexusAvatarComponent::SaveProfile() const
{
    const FString Path = GetProfilePath();
    IFileManager::Get().MakeDirectory(*FPaths::GetPath(Path), true);
    const bool bSaved = FFileHelper::SaveStringToFile(Appearance.ToJson(), *Path);
    UE_CLOG(!bSaved, LogNexusAvatar, Warning, TEXT("Could not save the avatar to %s"), *Path);
    return bSaved;
}

bool UNexusAvatarComponent::LoadProfile()
{
    FString Json;
    FNexusAvatarAppearance Loaded;
    if (!FFileHelper::LoadFileToString(Json, *GetProfilePath()))
    {
        return false;
    }
    if (!FNexusAvatarAppearance::FromJson(Json, Loaded))
    {
        UE_LOG(LogNexusAvatar, Warning, TEXT("%s is not a readable avatar; keeping the default look"), *GetProfilePath());
        return false;
    }
    bProfileLoaded = true;
    SetAppearance(Loaded);
    return true;
}

void UNexusAvatarComponent::Apply()
{
    AActor* Owner = GetOwner();
    USkeletalMesh* Manny = MannyMesh.LoadSynchronous();
    USkeletalMesh* Quinn = QuinnMesh.LoadSynchronous();
    USkeletalMesh* Target = Appearance.Body == ENexusAvatarBody::Quinn ? Quinn : Manny;
    if (!Owner || !Target)
    {
        return;
    }

    // Every mannequin mesh on the owner: the body and its first-person copy.
    TArray<USkeletalMeshComponent*> Meshes;
    Owner->GetComponents(Meshes);
    for (USkeletalMeshComponent* Mesh : Meshes)
    {
        const USkeletalMesh* Current = Mesh->GetSkeletalMeshAsset();
        if (Current == Manny || Current == Quinn)
        {
            ApplyToMesh(Mesh, Target);
        }
    }

    // The body's origin is at its feet, so scaling it keeps them on the ground.
    USkeletalMeshComponent* Body = BodyMesh();
    if (Body)
    {
        Body->SetRelativeScale3D(FVector(Appearance.Height));
        RebuildAttachments(Body);
    }
    RefreshVisibility();
    OnAppearanceChanged.Broadcast(Appearance);
}

void UNexusAvatarComponent::ApplyToMesh(USkeletalMeshComponent* Mesh, USkeletalMesh* Target) const
{
    if (Mesh->GetSkeletalMeshAsset() != Target)
    {
        // The old body's material overrides would otherwise stay on the new one.
        Mesh->EmptyOverrideMaterials();
        Mesh->SetSkeletalMeshAsset(Target);
    }
    const bool bMetal = Appearance.Finish == ENexusAvatarFinish::Metallic;
    for (int32 Slot = 0; Slot < Mesh->GetNumMaterials(); ++Slot)
    {
        UMaterialInstanceDynamic* MID = Mesh->CreateDynamicMaterialInstance(Slot);
        if (!MID)
        {
            continue;
        }
        MID->SetVectorParameterValue(PaintTint, Slot == TorsoSlot ? Appearance.SuitColor : Appearance.TrimColor);
        MID->SetVectorParameterValue(LogoTint, Appearance.AccentColor);
        MID->SetScalarParameterValue(Metallic, bMetal ? 1.f : 0.f);
        MID->SetScalarParameterValue(Roughness, bMetal ? 0.25f : 0.6f);
    }
}

UStaticMeshComponent* UNexusAvatarComponent::AddPart(USkeletalMeshComponent* Body, UStaticMesh* Shape, FName Bone,
                                                     const FVector& Offset, const FRotator& Rotation,
                                                     const FVector& Size, const FLinearColor& Color, bool bGlow)
{
    if (!Shape || Body->GetBoneIndex(Bone) == INDEX_NONE)
    {
        return nullptr;
    }
    // Offsets are given in the mesh's own space (+Y forward, +Z up) from the
    // bone's reference position, so they read the same whatever way each
    // bone's axes point. Basic shapes are 100 cm across.
    const FTransform BoneCS = RefPoseComponentSpace(Body->GetSkeletalMeshAsset(), Bone);
    const FTransform PartCS(Rotation, BoneCS.GetLocation() + Offset, Size / 100.0);

    UStaticMeshComponent* Part = NewObject<UStaticMeshComponent>(GetOwner(), NAME_None, RF_Transient);
    Part->SetStaticMesh(Shape);
    Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Part->SetGenerateOverlapEvents(false);
    Part->SetCanEverAffectNavigation(false);
    Part->SetupAttachment(Body, Bone);
    Part->SetRelativeTransform(PartCS.GetRelativeTransform(BoneCS));
    Part->RegisterComponent();

    UMaterialInterface* Base = bGlow && GlowMaterial ? GlowMaterial.Get() : ShellMaterial.Get();
    if (UMaterialInstanceDynamic* MID = Base ? Part->CreateDynamicMaterialInstance(0, Base) : nullptr)
    {
        MID->SetVectorParameterValue(ColorParam, Color);
    }
    Attachments.Add(Part);
    return Part;
}

void UNexusAvatarComponent::RebuildAttachments(USkeletalMeshComponent* Body)
{
    for (UStaticMeshComponent* Part : Attachments)
    {
        if (Part)
        {
            Part->DestroyComponent();
        }
    }
    Attachments.Reset();
    if (!Body->GetSkeletalMeshAsset())
    {
        return;
    }

    UStaticMesh* Sphere = BasicShape(TEXT("Sphere"));
    UStaticMesh* Cylinder = BasicShape(TEXT("Cylinder"));
    UStaticMesh* Cube = BasicShape(TEXT("Cube"));
    const FLinearColor Shell = Appearance.SuitColor;
    const FLinearColor Glow = Appearance.AccentColor;
    const FName Head(TEXT("head"));
    const FName Chest(TEXT("spine_05"));

    switch (Appearance.Headgear)
    {
    case ENexusAvatarHeadgear::Helmet:
        AddPart(Body, Sphere, Head, FVector(0, 2, 11), FRotator::ZeroRotator, FVector(31, 33, 33), Shell, false);
        AddPart(Body, Sphere, Head, FVector(0, 15, 12), FRotator::ZeroRotator, FVector(24, 12, 13), Glow, true);
        break;
    case ENexusAvatarHeadgear::Antenna:
        AddPart(Body, Cylinder, Head, FVector(7, -2, 26), FRotator(0, 0, -12), FVector(1.5, 1.5, 26), Shell, false);
        AddPart(Body, Sphere, Head, FVector(7, -5, 39), FRotator::ZeroRotator, FVector(5, 5, 5), Glow, true);
        break;
    default:
        break;
    }

    switch (Appearance.Backpack)
    {
    case ENexusAvatarBackpack::Pack:
        AddPart(Body, Cube, Chest, FVector(0, -19, -8), FRotator::ZeroRotator, FVector(30, 14, 38), Shell, false);
        AddPart(Body, Cube, Chest, FVector(0, -26.5, -4), FRotator::ZeroRotator, FVector(18, 1.5, 4), Glow, true);
        break;
    case ENexusAvatarBackpack::Jetpack:
        AddPart(Body, Cube, Chest, FVector(0, -16, -6), FRotator::ZeroRotator, FVector(14, 8, 26), Shell, false);
        for (const double X : {-9.0, 9.0})
        {
            AddPart(Body, Cylinder, Chest, FVector(X, -21, -8), FRotator::ZeroRotator, FVector(11, 11, 38), Shell, false);
            AddPart(Body, Sphere, Chest, FVector(X, -21, -28), FRotator::ZeroRotator, FVector(8, 8, 5), Glow, true);
        }
        break;
    default:
        break;
    }
}

void UNexusAvatarComponent::RefreshVisibility()
{
    const USkeletalMeshComponent* Body = BodyMesh();
    if (!Body)
    {
        return;
    }
    for (UStaticMeshComponent* Part : Attachments)
    {
        if (Part)
        {
            Part->SetOwnerNoSee(Body->bOwnerNoSee);
            Part->SetFirstPersonPrimitiveType(Body->FirstPersonPrimitiveType);
        }
    }
}

void UNexusAvatarComponent::ToggleEditor()
{
    if (IsEditorOpen())
    {
        CloseEditor();
    }
    else
    {
        OpenEditor();
    }
}

void UNexusAvatarComponent::OpenEditor()
{
    if (IsEditorOpen() || !IsLocalPlayerPawn())
    {
        return;
    }
    const APawn* Pawn = CastChecked<APawn>(GetOwner());
    APlayerController* PC = Cast<APlayerController>(Pawn->GetController());
    UGameViewportClient* Viewport = GetWorld() ? GetWorld()->GetGameViewport() : nullptr;
    if (!PC || !PC->GetLocalPlayer())
    {
        return;
    }

    OnEditorOpening.Broadcast();

    // Swing the third-person camera round to face the avatar.
    if (USpringArmComponent* Boom = GetOwner()->FindComponentByClass<USpringArmComponent>())
    {
        SavedBoom.bValid = true;
        SavedBoom.bUsePawnControlRotation = Boom->bUsePawnControlRotation;
        SavedBoom.ArmLength = Boom->TargetArmLength;
        SavedBoom.Rotation = Boom->GetRelativeRotation();
        Boom->bUsePawnControlRotation = false;
        Boom->TargetArmLength = 280.f;
        Boom->SetRelativeRotation(FRotator(-8.f, 160.f, 0.f));
    }

    const TSharedRef<SNexusAvatarEditor> Editor = SNew(SNexusAvatarEditor).Avatar(this);
    EditorWidget = Editor;
    EditorPlayer = PC->GetLocalPlayer();
    if (Viewport)
    {
        Viewport->AddViewportWidgetForPlayer(PC->GetLocalPlayer(), Editor, 20);
        FInputModeUIOnly Mode;
        Mode.SetWidgetToFocus(Editor->GetFocusTarget());
        Mode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
        PC->SetInputMode(Mode);
        PC->SetShowMouseCursor(true);
    }
}

void UNexusAvatarComponent::TurnEditorView(float Degrees)
{
    USpringArmComponent* Boom = GetOwner()->FindComponentByClass<USpringArmComponent>();
    if (Boom && SavedBoom.bValid)
    {
        FRotator View = Boom->GetRelativeRotation();
        View.Yaw += Degrees;
        Boom->SetRelativeRotation(View);
    }
}

void UNexusAvatarComponent::CloseEditor()
{
    if (!IsEditorOpen())
    {
        return;
    }
    UGameViewportClient* Viewport = GetWorld() ? GetWorld()->GetGameViewport() : nullptr;
    if (Viewport && EditorPlayer.IsValid())
    {
        Viewport->RemoveViewportWidgetForPlayer(EditorPlayer.Get(), EditorWidget.ToSharedRef());
    }
    EditorWidget.Reset();
    EditorPlayer.Reset();

    if (USpringArmComponent* Boom = GetOwner()->FindComponentByClass<USpringArmComponent>(); Boom && SavedBoom.bValid)
    {
        Boom->bUsePawnControlRotation = SavedBoom.bUsePawnControlRotation;
        Boom->TargetArmLength = SavedBoom.ArmLength;
        Boom->SetRelativeRotation(SavedBoom.Rotation);
    }
    SavedBoom = FSavedBoom();

    if (const APawn* Pawn = Cast<APawn>(GetOwner()))
    {
        if (APlayerController* PC = Cast<APlayerController>(Pawn->GetController()))
        {
            PC->SetInputMode(FInputModeGameOnly());
            PC->SetShowMouseCursor(false);
        }
    }
    SaveProfile();
}
