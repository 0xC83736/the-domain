#include "NexusZoneBannerComponent.h"

#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "NexusRealmManifest.h"
#include "NexusZoneRegistry.h"
#include "NexusZoneVolume.h"
#include "Styling/CoreStyle.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SCompoundWidget.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "NexusZoneBanner"

namespace
{
/** The banner: a big title, a rules line under it, and a notice below that. */
class SNexusZoneBanner : public SCompoundWidget
{
public:
    SLATE_BEGIN_ARGS(SNexusZoneBanner) {}
    SLATE_ARGUMENT(TWeakObjectPtr<UNexusZoneBannerComponent>, Owner)
    SLATE_END_ARGS()

    void Construct(const FArguments& Args)
    {
        Owner = Args._Owner;
        SetVisibility(EVisibility::HitTestInvisible);

        ChildSlot.HAlign(HAlign_Center).VAlign(VAlign_Top).Padding(FMargin(0.f, 110.f, 0.f, 0.f))
        [
            SNew(SVerticalBox)
            + SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
            [
                Line(&UNexusZoneBannerComponent::GetBannerTitle, &UNexusZoneBannerComponent::GetBannerOpacity,
                     FCoreStyle::GetDefaultFontStyle("Bold", 34), FLinearColor(1.f, 0.97f, 0.9f))
            ]
            + SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0.f, 4.f, 0.f, 0.f)
            [
                Line(&UNexusZoneBannerComponent::GetBannerSubtitle, &UNexusZoneBannerComponent::GetBannerOpacity,
                     FCoreStyle::GetDefaultFontStyle("Regular", 16), FLinearColor(0.75f, 0.85f, 0.95f))
            ]
            + SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0.f, 28.f, 0.f, 0.f)
            [
                Line(&UNexusZoneBannerComponent::GetNotice, &UNexusZoneBannerComponent::GetNoticeOpacity,
                     FCoreStyle::GetDefaultFontStyle("Bold", 18), FLinearColor(1.f, 0.45f, 0.3f))
            ]
        ];
    }

private:
    using FTextGetter = FText (UNexusZoneBannerComponent::*)() const;
    using FOpacityGetter = float (UNexusZoneBannerComponent::*)() const;

    TSharedRef<SWidget> Line(FTextGetter GetText, FOpacityGetter GetOpacity, const FSlateFontInfo& Font,
                             const FLinearColor& Color)
    {
        auto Opacity = [this, GetOpacity]() {
            const UNexusZoneBannerComponent* C = Owner.Get();
            return C ? (C->*GetOpacity)() : 0.f;
        };
        return SNew(STextBlock)
            .Font(Font)
            .Text_Lambda([this, GetText]() {
                const UNexusZoneBannerComponent* C = Owner.Get();
                return C ? (C->*GetText)() : FText::GetEmpty();
            })
            .ColorAndOpacity_Lambda([Color, Opacity]() { return FSlateColor(Color.CopyWithNewOpacity(Opacity())); })
            .ShadowOffset(FVector2D(2.f, 2.f))
            .ShadowColorAndOpacity_Lambda([Opacity]() { return FLinearColor(0.f, 0.f, 0.f, 0.8f * Opacity()); });
    }

    TWeakObjectPtr<UNexusZoneBannerComponent> Owner;
};

/** 0 -> 1 over Fade, hold, then 1 -> 0 over Fade. */
float Envelope(float Age, float Fade, float Hold)
{
    if (Age < 0.f)
    {
        return 0.f;
    }
    if (Age < Fade)
    {
        return Age / Fade;
    }
    if (Age < Fade + Hold)
    {
        return 1.f;
    }
    return FMath::Clamp(1.f - (Age - Fade - Hold) / Fade, 0.f, 1.f);
}
} // namespace

UNexusZoneBannerComponent::UNexusZoneBannerComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.TickGroup = TG_PostPhysics;
}

FText UNexusZoneBannerComponent::DescribeRules(const ANexusZoneVolume* Zone, const UNexusRealmManifest* Realm)
{
    if (Zone && Zone->Kind == ENexusZoneKind::Portal)
    {
        return LOCTEXT("Portal", "Step through to travel");
    }
    const FNexusZoneRules Rules = Zone ? Zone->Rules : (Realm ? Realm->DefaultRules : FNexusZoneRules());
    const bool bBuild = Zone && Zone->Kind == ENexusZoneKind::Sandbox && Rules.bAllowBuilding;
    return FText::Format(LOCTEXT("Rules", "{0}  ·  {1}"),
                         Rules.bAllowCombat ? LOCTEXT("Combat", "Combat allowed") : LOCTEXT("Safe", "Safe zone"),
                         bBuild ? LOCTEXT("Build", "Building allowed") : LOCTEXT("NoBuild", "No building"));
}

float UNexusZoneBannerComponent::Now() const
{
    const UWorld* World = GetWorld();
    return World ? World->GetTimeSeconds() : 0.f;
}

float UNexusZoneBannerComponent::GetBannerOpacity() const
{
    return Envelope(Now() - BannerShownAt, FadeTime, HoldTime);
}

float UNexusZoneBannerComponent::GetNoticeOpacity() const
{
    return Envelope(Now() - NoticeShownAt, 0.15f, NoticeTime);
}

void UNexusZoneBannerComponent::ShowBanner(const FText& InTitle, const FText& InSubtitle)
{
    Title = InTitle;
    Subtitle = InSubtitle;
    BannerShownAt = Now();
    EnsureWidget();
}

void UNexusZoneBannerComponent::ShowNotice(const FText& InNotice)
{
    Notice = InNotice;
    NoticeShownAt = Now();
    EnsureWidget();
}

bool UNexusZoneBannerComponent::IsLocalPlayerPawn() const
{
    const APawn* Pawn = Cast<APawn>(GetOwner());
    return Pawn && Pawn->IsLocallyControlled() && Pawn->IsPlayerControlled();
}

void UNexusZoneBannerComponent::TickComponent(float DeltaTime, ELevelTick TickType,
                                              FActorComponentTickFunction* ThisTickFunction)
{
    Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
    if (IsLocalPlayerPawn())
    {
        UpdateZone();
    }
}

void UNexusZoneBannerComponent::UpdateZone()
{
    const UNexusZoneRegistry* Registry = UNexusZoneRegistry::Get(this);
    if (!Registry)
    {
        return;
    }
    ANexusZoneVolume* Zone = Registry->FindZoneAt(GetOwner()->GetActorLocation());
    if (bZoneKnown && Zone == CurrentZone.Get())
    {
        return;
    }
    ANexusZoneVolume* Old = CurrentZone.Get();
    CurrentZone = Zone;
    bZoneKnown = true;

    const UNexusRealmManifest* Realm = Registry->GetRealm();
    if (Zone)
    {
        ShowBanner(Zone->GetDisplayName(), DescribeRules(Zone, Realm));
    }
    else if (Realm)
    {
        ShowBanner(Realm->DisplayName.IsEmpty() ? FText::FromName(Realm->RealmId) : Realm->DisplayName,
                   DescribeRules(nullptr, Realm));
    }
    if (Old != Zone)
    {
        OnZoneChanged.Broadcast(Old, Zone);
    }
}

void UNexusZoneBannerComponent::EnsureWidget()
{
    if (Widget.IsValid() || !IsLocalPlayerPawn())
    {
        return;
    }
    const APawn* Pawn = CastChecked<APawn>(GetOwner());
    const APlayerController* PC = Cast<APlayerController>(Pawn->GetController());
    UGameViewportClient* Viewport = GetWorld() ? GetWorld()->GetGameViewport() : nullptr;
    if (!PC || !PC->GetLocalPlayer() || !Viewport)
    {
        return;
    }
    Widget = SNew(SNexusZoneBanner).Owner(this);
    WidgetPlayer = PC->GetLocalPlayer();
    Viewport->AddViewportWidgetForPlayer(PC->GetLocalPlayer(), Widget.ToSharedRef(), 10);
}

void UNexusZoneBannerComponent::RemoveWidget()
{
    if (!Widget.IsValid())
    {
        return;
    }
    UGameViewportClient* Viewport = GetWorld() ? GetWorld()->GetGameViewport() : nullptr;
    if (Viewport && WidgetPlayer.IsValid())
    {
        Viewport->RemoveViewportWidgetForPlayer(WidgetPlayer.Get(), Widget.ToSharedRef());
    }
    Widget.Reset();
    WidgetPlayer.Reset();
}

void UNexusZoneBannerComponent::EndPlay(const EEndPlayReason::Type Reason)
{
    RemoveWidget();
    Super::EndPlay(Reason);
}

#undef LOCTEXT_NAMESPACE
