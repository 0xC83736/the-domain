#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "NexusZoneBannerComponent.generated.h"

class ANexusZoneVolume;
class SWidget;
class ULocalPlayer;
class UNexusRealmManifest;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FNexusZoneChangedSignature, ANexusZoneVolume*, OldZone,
                                             ANexusZoneVolume*, NewZone);

/**
 * UNexusZoneBannerComponent
 *
 * Put on the player's pawn. Watches which zone the pawn stands in (via
 * UNexusZoneRegistry) and, whenever it changes, fades in a banner at the top
 * of the screen: the zone's name and what its rules allow, e.g.
 * "Dig Site / Safe zone · Building allowed". It shows once on arrival too.
 *
 * It also shows short notices under the banner, such as why the terrain
 * tool refused an edit.
 *
 * Only a locally controlled player's pawn shows anything.
 */
UCLASS(ClassGroup = (Nexus), meta = (BlueprintSpawnableComponent))
class NEXUSCORE_API UNexusZoneBannerComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    UNexusZoneBannerComponent();

    /** Seconds the banner stays fully visible. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Nexus|Banner", meta = (ClampMin = "0"))
    float HoldTime = 3.f;

    /** Seconds to fade in, and again to fade out. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Nexus|Banner", meta = (ClampMin = "0.01"))
    float FadeTime = 0.4f;

    /** Seconds a notice stays visible. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Nexus|Banner", meta = (ClampMin = "0"))
    float NoticeTime = 2.f;

    /** Raised when the pawn moves into a different zone (either may be null: outside every zone). */
    UPROPERTY(BlueprintAssignable, Category = "Nexus|Banner")
    FNexusZoneChangedSignature OnZoneChanged;

    /** The zone the pawn was last seen in, or null. */
    UFUNCTION(BlueprintPure, Category = "Nexus|Banner")
    ANexusZoneVolume* GetCurrentZone() const { return CurrentZone.Get(); }

    UFUNCTION(BlueprintPure, Category = "Nexus|Banner")
    FText GetBannerTitle() const { return Title; }

    UFUNCTION(BlueprintPure, Category = "Nexus|Banner")
    FText GetBannerSubtitle() const { return Subtitle; }

    /** 0 hidden .. 1 fully shown. */
    UFUNCTION(BlueprintPure, Category = "Nexus|Banner")
    float GetBannerOpacity() const;

    UFUNCTION(BlueprintPure, Category = "Nexus|Banner")
    FText GetNotice() const { return Notice; }

    UFUNCTION(BlueprintPure, Category = "Nexus|Banner")
    float GetNoticeOpacity() const;

    /** Shows the banner now with the given text. */
    UFUNCTION(BlueprintCallable, Category = "Nexus|Banner")
    void ShowBanner(const FText& InTitle, const FText& InSubtitle);

    /** Shows a short message under the banner. */
    UFUNCTION(BlueprintCallable, Category = "Nexus|Banner")
    void ShowNotice(const FText& InNotice);

    /** What a zone's rules allow, e.g. "Safe zone · Building allowed". Null zone: the realm's defaults. */
    static FText DescribeRules(const ANexusZoneVolume* Zone, const UNexusRealmManifest* Realm);

    virtual void TickComponent(float DeltaTime, ELevelTick TickType,
                               FActorComponentTickFunction* ThisTickFunction) override;

protected:
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
    bool IsLocalPlayerPawn() const;
    void UpdateZone();
    void EnsureWidget();
    void RemoveWidget();
    float Now() const;

    TWeakObjectPtr<ANexusZoneVolume> CurrentZone;
    bool bZoneKnown = false;

    FText Title;
    FText Subtitle;
    FText Notice;
    float BannerShownAt = -1000.f;
    float NoticeShownAt = -1000.f;

    TSharedPtr<SWidget> Widget;
    TWeakObjectPtr<ULocalPlayer> WidgetPlayer;
};
