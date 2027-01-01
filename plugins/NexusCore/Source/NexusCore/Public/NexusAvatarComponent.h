#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "NexusAvatarAppearance.h"
#include "NexusAvatarComponent.generated.h"

class AController;
class APawn;
class SWidget;
class ULocalPlayer;
class UMaterialInterface;
class USkeletalMesh;
class USkeletalMeshComponent;
class UStaticMesh;
class UStaticMeshComponent;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FNexusAvatarChangedSignature, const FNexusAvatarAppearance&, Appearance);

/**
 * UNexusAvatarComponent
 *
 * Put on a character. Dresses the character's skeletal meshes from an
 * FNexusAvatarAppearance (ADR-007):
 *  - body: Manny or Quinn, on every skeletal mesh of the owner that uses
 *    either (the body and its first-person copy);
 *  - paint: suit, trim and accent colours and a matte or metallic finish,
 *    through the mannequin material's "Paint Tint", "LogoTint" and
 *    "MetalPaint*" parameters;
 *  - height: the body mesh's scale, feet kept on the ground;
 *  - headgear and backpack: simple shapes attached to the head and spine
 *    bones, hidden from the owner whenever the body is (first person).
 *
 * For the local player it loads the saved appearance (GetProfilePath) when
 * play starts, so the look carries across realm travel and sessions, and it
 * opens the avatar editor panel (OpenEditor).
 */
UCLASS(ClassGroup = (Nexus), meta = (BlueprintSpawnableComponent))
class NEXUSCORE_API UNexusAvatarComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    UNexusAvatarComponent();

    /** The look applied when play starts if there is no saved profile. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Avatar")
    FNexusAvatarAppearance Appearance;

    UPROPERTY(EditAnywhere, Category = "Avatar|Assets")
    TSoftObjectPtr<USkeletalMesh> MannyMesh;

    UPROPERTY(EditAnywhere, Category = "Avatar|Assets")
    TSoftObjectPtr<USkeletalMesh> QuinnMesh;

    /** Material for headgear and backpack shells; needs a "Color" vector parameter. */
    UPROPERTY(EditAnywhere, Category = "Avatar|Assets")
    TObjectPtr<UMaterialInterface> ShellMaterial;

    /** Material for their glowing parts; needs a "Color" vector parameter. Falls back to ShellMaterial. */
    UPROPERTY(EditAnywhere, Category = "Avatar|Assets")
    TObjectPtr<UMaterialInterface> GlowMaterial;

    /** Load the local player's saved appearance when play starts. */
    UPROPERTY(EditAnywhere, Category = "Avatar")
    bool bLoadProfile = true;

    UPROPERTY(BlueprintAssignable, Category = "Avatar")
    FNexusAvatarChangedSignature OnAppearanceChanged;

    UFUNCTION(BlueprintPure, Category = "Avatar")
    const FNexusAvatarAppearance& GetAppearance() const { return Appearance; }

    /** Sanitizes and applies InAppearance. */
    UFUNCTION(BlueprintCallable, Category = "Avatar")
    void SetAppearance(const FNexusAvatarAppearance& InAppearance);

    /** Writes the current appearance to GetProfilePath(). */
    UFUNCTION(BlueprintCallable, Category = "Avatar")
    bool SaveProfile() const;

    /** Reads and applies GetProfilePath(). False (and nothing changes) if it is missing or unreadable. */
    UFUNCTION(BlueprintCallable, Category = "Avatar")
    bool LoadProfile();

    /** Saved/Avatar/Avatar.json under the project, as a full path. */
    static FString GetProfilePath();

    /** Matches the attachments' owner visibility to the body mesh's. Call after toggling first person. */
    UFUNCTION(BlueprintCallable, Category = "Avatar")
    void RefreshVisibility();

    /** Headgear and backpack parts currently attached. */
    const TArray<TObjectPtr<UStaticMeshComponent>>& GetAttachments() const { return Attachments; }

    /** Opens the avatar editor: a panel of choices, the camera turned to face the avatar. */
    UFUNCTION(BlueprintCallable, Category = "Avatar")
    void OpenEditor();

    /** Closes the editor and saves the profile. */
    UFUNCTION(BlueprintCallable, Category = "Avatar")
    void CloseEditor();

    /** Swings the editor's camera around the avatar; does nothing while the editor is closed. */
    void TurnEditorView(float Degrees);

    UFUNCTION(BlueprintCallable, Category = "Avatar")
    void ToggleEditor();

    UFUNCTION(BlueprintPure, Category = "Avatar")
    bool IsEditorOpen() const { return EditorWidget.IsValid(); }

    /** Raised just before the editor opens, e.g. so the character can leave first person. */
    FSimpleMulticastDelegate OnEditorOpening;

protected:
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
    void Apply();
    void ApplyToMesh(USkeletalMeshComponent* Mesh, USkeletalMesh* BodyMesh) const;
    void RebuildAttachments(USkeletalMeshComponent* Body);
    UStaticMeshComponent* AddPart(USkeletalMeshComponent* Body, UStaticMesh* Shape, FName Bone, const FVector& Offset,
                                  const FRotator& Rotation, const FVector& Size, const FLinearColor& Color, bool bGlow);
    USkeletalMeshComponent* BodyMesh() const;
    bool IsLocalPlayerPawn() const;

    /** A pawn spawned mid-game begins play before it is possessed: load the profile once it is. */
    UFUNCTION()
    void HandleControllerChanged(APawn* Pawn, AController* OldController, AController* NewController);

    bool bProfileLoaded = false;

    UPROPERTY(Transient)
    TArray<TObjectPtr<UStaticMeshComponent>> Attachments;

    TSharedPtr<SWidget> EditorWidget;
    TWeakObjectPtr<ULocalPlayer> EditorPlayer;

    /** Camera boom settings saved while the editor turns the camera around. */
    struct FSavedBoom
    {
        bool bValid = false;
        bool bUsePawnControlRotation = true;
        float ArmLength = 0.f;
        FRotator Rotation;
    } SavedBoom;
};
