#include "NexusHUDComponent.h"

#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "Fonts/FontMeasure.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "NexusAvatarComponent.h"
#include "NexusInputLabels.h"
#include "NexusPauseMenuComponent.h"
#include "NexusRealmManifest.h"
#include "NexusTerrainToolComponent.h"
#include "NexusZoneBannerComponent.h"
#include "NexusZoneRegistry.h"
#include "NexusZoneVolume.h"
#include "Rendering/DrawElements.h"
#include "Styling/CoreStyle.h"
#include "Widgets/SLeafWidget.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "NexusHUD"

namespace
{
const FLinearColor HudText(0.9f, 0.94f, 1.f, 0.9f);
const FLinearColor HudShadow(0.f, 0.f, 0.f, 0.7f);

/** A strip showing the compass points within 90 degrees either side of the view. */
class SNexusCompass : public SLeafWidget
{
public:
    SLATE_BEGIN_ARGS(SNexusCompass) {}
    SLATE_ATTRIBUTE(float, Heading)
    SLATE_END_ARGS()

    void Construct(const FArguments& Args) { Heading = Args._Heading; }

    virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(520.f, 36.f); }

    virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& Geometry, const FSlateRect& Culling,
                          FSlateWindowElementList& Out, int32 Layer, const FWidgetStyle& Style,
                          bool bParentEnabled) const override
    {
        const FVector2D Size = Geometry.GetLocalSize();
        const float Half = Size.X * 0.5f;
        const float View = Heading.Get();
        const FSlateBrush* White = FCoreStyle::Get().GetBrush("WhiteBrush");
        const FSlateFontInfo Big = FCoreStyle::GetDefaultFontStyle("Bold", 13);
        const FSlateFontInfo Small = FCoreStyle::GetDefaultFontStyle("Regular", 10);
        const TSharedRef<FSlateFontMeasure> Measure = FSlateApplication::Get().GetRenderer()->GetFontMeasureService();

        FSlateDrawElement::MakeBox(Out, Layer, Geometry.ToPaintGeometry(), White, ESlateDrawEffect::None,
                                   FLinearColor(0.f, 0.f, 0.f, 0.3f));
        static const TCHAR* Points[] = {TEXT("N"), TEXT("NE"), TEXT("E"), TEXT("SE"),
                                        TEXT("S"), TEXT("SW"), TEXT("W"), TEXT("NW")};
        for (int32 Deg = 0; Deg < 360; Deg += 15)
        {
            const float Delta = FMath::UnwindDegrees(static_cast<float>(Deg) - View);
            if (FMath::Abs(Delta) > 90.f)
            {
                continue;
            }
            const float X = Half + Delta / 90.f * Half;
            const float Fade = 1.f - FMath::Abs(Delta) / 90.f;
            const bool bPoint = Deg % 45 == 0;
            const float TickH = bPoint ? 8.f : 5.f;
            FSlateDrawElement::MakeBox(Out, Layer + 1,
                                       Geometry.ToPaintGeometry(FVector2f(1.5f, TickH), FSlateLayoutTransform(FVector2f(X - 0.75f, Size.Y - TickH))),
                                       White, ESlateDrawEffect::None, HudText.CopyWithNewOpacity(0.8f * Fade));
            if (bPoint)
            {
                const FString Label = Points[Deg / 45];
                const FSlateFontInfo& Font = Deg % 90 == 0 ? Big : Small;
                const FVector2D TextSize = Measure->Measure(Label, Font);
                FSlateDrawElement::MakeText(
                    Out, Layer + 1,
                    Geometry.ToPaintGeometry(FVector2f(TextSize), FSlateLayoutTransform(FVector2f(X - TextSize.X * 0.5f, 3.f))),
                    Label, Font, ESlateDrawEffect::None, (Deg == 0 ? FLinearColor(1.f, 0.45f, 0.3f) : HudText).CopyWithNewOpacity(Fade));
            }
        }
        // The view direction.
        FSlateDrawElement::MakeBox(Out, Layer + 2,
                                   Geometry.ToPaintGeometry(FVector2f(2.f, Size.Y), FSlateLayoutTransform(FVector2f(Half - 1.f, 0.f))),
                                   White, ESlateDrawEffect::None, FLinearColor(1.f, 1.f, 1.f, 0.9f));
        return Layer + 2;
    }

private:
    TAttribute<float> Heading;
};

/** A dot with four ticks around it. */
class SNexusCrosshair : public SLeafWidget
{
public:
    SLATE_BEGIN_ARGS(SNexusCrosshair) {}
    SLATE_ATTRIBUTE(FLinearColor, Color)
    SLATE_END_ARGS()

    void Construct(const FArguments& Args) { Color = Args._Color; }

    virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(32.f, 32.f); }

    virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& Geometry, const FSlateRect& Culling,
                          FSlateWindowElementList& Out, int32 Layer, const FWidgetStyle& Style,
                          bool bParentEnabled) const override
    {
        const FSlateBrush* White = FCoreStyle::Get().GetBrush("WhiteBrush");
        const FLinearColor C = Color.Get();
        const FVector2f Mid = FVector2f(Geometry.GetLocalSize()) * 0.5f;
        auto Box = [&](FVector2f Centre, FVector2f BoxSize, const FLinearColor& Tint, int32 L) {
            FSlateDrawElement::MakeBox(Out, L, Geometry.ToPaintGeometry(BoxSize, FSlateLayoutTransform(Mid + Centre - BoxSize * 0.5f)),
                                       White, ESlateDrawEffect::None, Tint);
        };
        const FLinearColor Shadow(0.f, 0.f, 0.f, 0.5f * C.A);
        // Shadows first, one pixel larger, so the crosshair reads on bright ground.
        Box(FVector2f(0, 0), FVector2f(6, 6), Shadow, Layer);
        for (const FVector2f& Dir : {FVector2f(1, 0), FVector2f(-1, 0), FVector2f(0, 1), FVector2f(0, -1)})
        {
            const FVector2f Size = Dir.X != 0 ? FVector2f(8, 2) : FVector2f(2, 8);
            Box(Dir * 10.f, Size + FVector2f(2, 2), Shadow, Layer);
            Box(Dir * 10.f, Size, C, Layer + 1);
        }
        Box(FVector2f(0, 0), FVector2f(4, 4), C, Layer + 1);
        return Layer + 1;
    }

private:
    TAttribute<FLinearColor> Color;
};

TSharedRef<SWidget> HudLabel(TFunction<FText()> Text, int32 Size, ETextJustify::Type Justify = ETextJustify::Left)
{
    return SNew(STextBlock)
        .Text_Lambda(MoveTemp(Text))
        .Font(FCoreStyle::GetDefaultFontStyle("Regular", Size))
        .ColorAndOpacity(HudText)
        .Justification(Justify)
        .ShadowOffset(FVector2D(1.f, 1.f))
        .ShadowColorAndOpacity(HudShadow);
}
} // namespace

UNexusHUDComponent::UNexusHUDComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.TickGroup = TG_PostUpdateWork;
}

bool UNexusHUDComponent::IsLocalPlayerPawn() const
{
    const APawn* Pawn = Cast<APawn>(GetOwner());
    return Pawn && Pawn->IsLocallyControlled() && Pawn->IsPlayerControlled();
}

bool UNexusHUDComponent::IsHUDVisible() const
{
    const AActor* Owner = GetOwner();
    const UNexusAvatarComponent* Avatar = Owner ? Owner->FindComponentByClass<UNexusAvatarComponent>() : nullptr;
    const UNexusPauseMenuComponent* Menu = Owner ? Owner->FindComponentByClass<UNexusPauseMenuComponent>() : nullptr;
    return IsLocalPlayerPawn() && !(Avatar && Avatar->IsEditorOpen()) && !(Menu && Menu->IsOpen());
}

FLinearColor UNexusHUDComponent::GetCrosshairColor() const
{
    const UNexusTerrainToolComponent* Tool = GetOwner()->FindComponentByClass<UNexusTerrainToolComponent>();
    switch (Tool ? Tool->GetTarget() : ENexusTerrainTarget::None)
    {
    case ENexusTerrainTarget::Editable:
        return EditableColor;
    case ENexusTerrainTarget::Forbidden:
        return ForbiddenColor;
    default:
        return FLinearColor(1.f, 1.f, 1.f, 0.85f);
    }
}

float UNexusHUDComponent::GetHeading() const
{
    const APawn* Pawn = Cast<APawn>(GetOwner());
    const float Yaw = Pawn && Pawn->GetController() ? Pawn->GetController()->GetControlRotation().Yaw
                                                    : (Pawn ? Pawn->GetActorRotation().Yaw : 0.f);
    return FMath::Fmod(FMath::Fmod(Yaw, 360.f) + 360.f, 360.f);
}

FText UNexusHUDComponent::HeadingLabel(float Heading)
{
    static const TCHAR* Points[] = {TEXT("N"), TEXT("NE"), TEXT("E"), TEXT("SE"),
                                    TEXT("S"), TEXT("SW"), TEXT("W"), TEXT("NW")};
    const int32 Index = FMath::RoundToInt(FMath::Fmod(FMath::Fmod(Heading, 360.f) + 360.f, 360.f) / 45.f) % 8;
    return FText::FromString(Points[Index]);
}

FText UNexusHUDComponent::GetLocationText() const
{
    const UNexusZoneRegistry* Registry = UNexusZoneRegistry::Get(this);
    const UNexusRealmManifest* Realm = Registry ? Registry->GetRealm() : nullptr;
    const UNexusZoneBannerComponent* Banner = GetOwner()->FindComponentByClass<UNexusZoneBannerComponent>();
    const ANexusZoneVolume* Zone = Banner ? Banner->GetCurrentZone() : nullptr;

    const FText RealmName = Realm ? (Realm->DisplayName.IsEmpty() ? FText::FromName(Realm->RealmId) : Realm->DisplayName)
                                  : FText::GetEmpty();
    const bool bZoneIsRealm = !Zone || (Realm && Zone->ZoneId == Realm->RealmId);
    if (bZoneIsRealm)
    {
        return RealmName;
    }
    if (RealmName.IsEmpty())
    {
        return Zone->GetDisplayName();
    }
    return FText::Format(LOCTEXT("Location", "{0}  ·  {1}"), RealmName, Zone->GetDisplayName());
}

FText UNexusHUDComponent::GetToolText() const
{
    const UNexusTerrainToolComponent* Tool = GetOwner()->FindComponentByClass<UNexusTerrainToolComponent>();
    if (!Tool)
    {
        return FText::GetEmpty();
    }
    switch (Tool->GetTarget())
    {
    case ENexusTerrainTarget::Editable:
    {
        FNumberFormattingOptions OneDecimal;
        OneDecimal.SetMinimumFractionalDigits(1).SetMaximumFractionalDigits(1);
        return FText::Format(LOCTEXT("Tool", "Brush {0} m      {1} Dig  ·  {2} Build"),
                             FText::AsNumber(Tool->BrushRadius / 100.f, &OneDecimal),
                             FNexusInputLabels::KeyFor(Controls, DigAction), FNexusInputLabels::KeyFor(Controls, BuildAction));
    }
    case ENexusTerrainTarget::Forbidden:
        return UNexusTerrainToolComponent::RefusalReason(ENexusTerrainTarget::Forbidden);
    default:
        return FText::GetEmpty();
    }
}

FText UNexusHUDComponent::GetHintsText() const
{
    TArray<FString> Parts;
    for (const FNexusHUDHint& Hint : Hints)
    {
        const FText Key = FNexusInputLabels::KeyFor(Controls, Hint.Action);
        if (!Key.IsEmpty())
        {
            Parts.Add(FString::Printf(TEXT("%s  %s"), *Key.ToString(), *Hint.Label.ToString()));
        }
    }
    return FText::FromString(FString::Join(Parts, TEXT("      ")));
}

FText UNexusHUDComponent::GetHotbarText() const
{
    const UNexusTerrainToolComponent* Tool = GetOwner()->FindComponentByClass<UNexusTerrainToolComponent>();
    if (!Tool)
    {
        return FText::GetEmpty();
    }
    const FText Key = FNexusInputLabels::KeyFor(Controls, EquipAction);
    return Key.IsEmpty() ? Tool->DisplayName : FText::Format(LOCTEXT("Hotbar", "{0}   {1}"), Key, Tool->DisplayName);
}

bool UNexusHUDComponent::IsToolEquipped() const
{
    const UNexusTerrainToolComponent* Tool = GetOwner()->FindComponentByClass<UNexusTerrainToolComponent>();
    return Tool && Tool->IsEquipped();
}

void UNexusHUDComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
    Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
    if (Widget.IsValid() || !IsLocalPlayerPawn())
    {
        return;
    }
    const APlayerController* PC = Cast<APlayerController>(CastChecked<APawn>(GetOwner())->GetController());
    UGameViewportClient* Viewport = GetWorld() ? GetWorld()->GetGameViewport() : nullptr;
    if (!PC || !PC->GetLocalPlayer() || !Viewport)
    {
        return;
    }

    TWeakObjectPtr<UNexusHUDComponent> Self(this);
    auto Visible = [Self]() {
        return Self.IsValid() && Self->IsHUDVisible() ? EVisibility::HitTestInvisible : EVisibility::Collapsed;
    };
    auto Get = [Self](FText (UNexusHUDComponent::*Fn)() const) {
        return [Self, Fn]() { return Self.IsValid() ? (Self.Get()->*Fn)() : FText::GetEmpty(); };
    };

    Widget = SNew(SOverlay)
        .Visibility_Lambda(Visible)
        + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Top).Padding(0.f, 14.f, 0.f, 0.f)
        [
            SNew(SNexusCompass).Heading_Lambda([Self]() { return Self.IsValid() ? Self->GetHeading() : 0.f; })
        ]
        + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
        [
            SNew(SNexusCrosshair).Color_Lambda([Self]() {
                return Self.IsValid() ? Self->GetCrosshairColor() : FLinearColor::Transparent;
            })
        ]
        + SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Top).Padding(24.f, 18.f)
        [
            HudLabel(Get(&UNexusHUDComponent::GetLocationText), 14)
        ]
        + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Bottom).Padding(0.f, 0.f, 0.f, 76.f)
        [
            HudLabel(Get(&UNexusHUDComponent::GetToolText), 13, ETextJustify::Center)
        ]
        + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Bottom).Padding(0.f, 0.f, 0.f, 22.f)
        [
            // The hotbar slot: dark while holstered, lit with a bright edge while equipped.
            SNew(SBorder)
            .Visibility_Lambda([Self]() {
                return Self.IsValid() && !Self->GetHotbarText().IsEmpty() ? EVisibility::HitTestInvisible
                                                                         : EVisibility::Collapsed;
            })
            .BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
            .BorderBackgroundColor_Lambda([Self]() {
                const bool bOn = Self.IsValid() && Self->IsToolEquipped();
                return bOn ? Self->EditableColor.CopyWithNewOpacity(0.85f) : FLinearColor(1.f, 1.f, 1.f, 0.18f);
            })
            .Padding(1.5f)
            [
                SNew(SBorder)
                .BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
                .BorderBackgroundColor_Lambda([Self]() {
                    const bool bOn = Self.IsValid() && Self->IsToolEquipped();
                    return bOn ? FLinearColor(0.02f, 0.12f, 0.15f, 0.75f) : FLinearColor(0.f, 0.f, 0.f, 0.4f);
                })
                .Padding(FMargin(16.f, 7.f))
                [
                    SNew(STextBlock)
                    .Text_Lambda(Get(&UNexusHUDComponent::GetHotbarText))
                    .Font(FCoreStyle::GetDefaultFontStyle("Bold", 12))
                    .ColorAndOpacity_Lambda([Self]() {
                        const bool bOn = Self.IsValid() && Self->IsToolEquipped();
                        return FSlateColor(bOn ? FLinearColor::White : HudText.CopyWithNewOpacity(0.6f));
                    })
                ]
            ]
        ]
        + SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Bottom).Padding(24.f, 18.f)
        [
            HudLabel(Get(&UNexusHUDComponent::GetHintsText), 12, ETextJustify::Right)
        ];
    WidgetPlayer = PC->GetLocalPlayer();
    Viewport->AddViewportWidgetForPlayer(PC->GetLocalPlayer(), Widget.ToSharedRef(), 5);
}

void UNexusHUDComponent::EndPlay(const EEndPlayReason::Type Reason)
{
    UGameViewportClient* Viewport = GetWorld() ? GetWorld()->GetGameViewport() : nullptr;
    if (Widget.IsValid() && Viewport && WidgetPlayer.IsValid())
    {
        Viewport->RemoveViewportWidgetForPlayer(WidgetPlayer.Get(), Widget.ToSharedRef());
    }
    Widget.Reset();
    WidgetPlayer.Reset();
    Super::EndPlay(Reason);
}

#undef LOCTEXT_NAMESPACE
