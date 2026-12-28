#include "NexusWeaponHUDComponent.h"

#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "NexusAvatarComponent.h"
#include "NexusPauseMenuComponent.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "NexusHUD"

namespace
{
const FLinearColor HudText(0.9f, 0.94f, 1.f, 0.9f);
const FLinearColor HudShadow(0.f, 0.f, 0.f, 0.7f);

TSharedRef<SWidget> HudBar(FVector2D Size, TAttribute<float> Fraction, TAttribute<FLinearColor> Color)
{
    return SNew(SOverlay)
        + SOverlay::Slot()
        [
            SNew(SBox).WidthOverride(Size.X).HeightOverride(Size.Y)
            [
                SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
                .BorderBackgroundColor(FLinearColor(0.f, 0.f, 0.f, 0.45f))
            ]
        ]
        + SOverlay::Slot().HAlign(HAlign_Left)
        [
            SNew(SBox).HeightOverride(Size.Y)
            .WidthOverride_Lambda([Size, Fraction]() { return Size.X * FMath::Clamp(Fraction.Get(), 0.f, 1.f); })
            [
                SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).BorderBackgroundColor_Lambda([Color]() {
                    return FSlateColor(Color.Get());
                })
            ]
        ];
}

/** A thin notch mark on top of a bar, at Position01 along its width; hidden when Position01 is negative. */
TSharedRef<SWidget> HudNotch(float BarWidth, TAttribute<float> Position01)
{
    return SNew(SBox)
        .Visibility_Lambda([Position01]() { return Position01.Get() >= 0.f ? EVisibility::HitTestInvisible : EVisibility::Collapsed; })
        .HAlign(HAlign_Left)
        .Padding(TAttribute<FMargin>::CreateLambda([BarWidth, Position01]() {
            return FMargin(BarWidth * FMath::Clamp(Position01.Get(), 0.f, 1.f) - 1.f, 0.f, 0.f, 0.f);
        }))
        [
            SNew(SBox).WidthOverride(2.f).HeightOverride(10.f)
            [
                SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
                .BorderBackgroundColor(FLinearColor(1.f, 1.f, 1.f, 0.85f))
            ]
        ];
}
} // namespace

UNexusWeaponHUDComponent::UNexusWeaponHUDComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.TickGroup = TG_PostUpdateWork;
}

bool UNexusWeaponHUDComponent::IsLocalPlayerPawn() const
{
    const APawn* Pawn = Cast<APawn>(GetOwner());
    return Pawn && Pawn->IsLocallyControlled() && Pawn->IsPlayerControlled();
}

bool UNexusWeaponHUDComponent::IsHUDVisible() const
{
    if (!IsLocalPlayerPawn() || ResourceKind == ENexusWeaponResourceKind::None)
    {
        return false;
    }
    const AActor* Owner = GetOwner();
    if (const UNexusAvatarComponent* Avatar = Owner->FindComponentByClass<UNexusAvatarComponent>())
    {
        if (Avatar->IsEditorOpen())
        {
            return false;
        }
    }
    if (const UNexusPauseMenuComponent* Pause = Owner->FindComponentByClass<UNexusPauseMenuComponent>())
    {
        if (Pause->IsOpen())
        {
            return false;
        }
    }
    return true;
}

void UNexusWeaponHUDComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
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

    TWeakObjectPtr<UNexusWeaponHUDComponent> Self(this);
    auto Visible = [Self]() {
        return Self.IsValid() && Self->IsHUDVisible() ? EVisibility::HitTestInvisible : EVisibility::Collapsed;
    };
    auto KindIs = [Self](ENexusWeaponResourceKind Kind) {
        return [Self, Kind]() { return Self.IsValid() && Self->ResourceKind == Kind ? EVisibility::HitTestInvisible : EVisibility::Collapsed; };
    };

    Widget = SNew(SOverlay)
        .Visibility_Lambda(Visible)
        + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Bottom).Padding(0.f, 0.f, 0.f, 100.f)
        [
            SNew(SOverlay)
            // Ammo: "12 / 30" readout, with a bar that drains as the reload (ReloadRemaining01) completes.
            + SOverlay::Slot()
            [
                SNew(SVerticalBox)
                .Visibility_Lambda(KindIs(ENexusWeaponResourceKind::Ammo))
                + SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
                [
                    SNew(STextBlock)
                    .Text_Lambda([Self]() {
                        if (!Self.IsValid())
                        {
                            return FText::GetEmpty();
                        }
                        if (Self->ReloadRemaining01 > 0.f)
                        {
                            return LOCTEXT("Reloading", "RELOADING");
                        }
                        return FText::Format(LOCTEXT("Ammo", "{0} / {1}"), Self->AmmoInMag, Self->MagSize);
                    })
                    .Font(FCoreStyle::GetDefaultFontStyle("Bold", 14))
                    .ColorAndOpacity_Lambda([Self]() {
                        const bool bEmpty = Self.IsValid() && Self->AmmoInMag == 0 && Self->ReloadRemaining01 <= 0.f;
                        return FSlateColor(bEmpty ? FLinearColor(0.9f, 0.3f, 0.25f, 0.95f) : HudText);
                    })
                    .Justification(ETextJustify::Center)
                    .ShadowOffset(FVector2D(1.f, 1.f))
                    .ShadowColorAndOpacity(HudShadow)
                ]
                + SVerticalBox::Slot().AutoHeight().Padding(0.f, 3.f, 0.f, 0.f).HAlign(HAlign_Center)
                [
                    // The reload radial, simplified to a horizontal wipe: full while reloading, empty once done.
                    HudBar(FVector2D(140.f, 5.f),
                           TAttribute<float>::CreateLambda([Self]() { return Self.IsValid() ? 1.f - Self->ReloadRemaining01 : 1.f; }),
                           FLinearColor(0.85f, 0.7f, 0.25f, 0.95f))
                ]
            ]
            // Heat: a gauge that fills with use and flashes red once bOverheated.
            + SOverlay::Slot()
            [
                SNew(SVerticalBox)
                .Visibility_Lambda(KindIs(ENexusWeaponResourceKind::Heat))
                + SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
                [
                    SNew(STextBlock)
                    .Text_Lambda([Self]() {
                        return Self.IsValid() && Self->bOverheated ? LOCTEXT("Overheated", "OVERHEATED") : LOCTEXT("Heat", "HEAT");
                    })
                    .Font(FCoreStyle::GetDefaultFontStyle("Bold", 11))
                    .ColorAndOpacity_Lambda([Self]() {
                        return FSlateColor(Self.IsValid() && Self->bOverheated ? FLinearColor(0.95f, 0.25f, 0.2f, 0.95f) : HudText);
                    })
                    .Justification(ETextJustify::Center)
                    .ShadowOffset(FVector2D(1.f, 1.f))
                    .ShadowColorAndOpacity(HudShadow)
                ]
                + SVerticalBox::Slot().AutoHeight().Padding(0.f, 2.f, 0.f, 0.f).HAlign(HAlign_Center)
                [
                    HudBar(FVector2D(140.f, 8.f),
                           TAttribute<float>::CreateLambda([Self]() { return Self.IsValid() ? Self->Heat01 : 0.f; }),
                           TAttribute<FLinearColor>::CreateLambda([Self]() {
                               const float H = Self.IsValid() ? Self->Heat01 : 0.f;
                               return FMath::Lerp(FLinearColor(0.95f, 0.75f, 0.2f, 0.95f), FLinearColor(0.95f, 0.25f, 0.2f, 0.95f), H);
                           }))
                ]
            ]
            // Focus/Mana: a bar with a notch marking the next cast's cost.
            + SOverlay::Slot()
            [
                SNew(SVerticalBox)
                .Visibility_Lambda(KindIs(ENexusWeaponResourceKind::Focus))
                + SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
                [
                    SNew(STextBlock)
                    .Text_Lambda([Self]() {
                        return Self.IsValid() ? FText::Format(LOCTEXT("Focus", "{0} / {1}"), FMath::RoundToInt(Self->Focus),
                                                               FMath::RoundToInt(Self->MaxFocus))
                                              : FText::GetEmpty();
                    })
                    .Font(FCoreStyle::GetDefaultFontStyle("Bold", 12))
                    .ColorAndOpacity(HudText)
                    .Justification(ETextJustify::Center)
                    .ShadowOffset(FVector2D(1.f, 1.f))
                    .ShadowColorAndOpacity(HudShadow)
                ]
                + SVerticalBox::Slot().AutoHeight().Padding(0.f, 2.f, 0.f, 0.f).HAlign(HAlign_Center)
                [
                    SNew(SOverlay)
                    + SOverlay::Slot()
                    [
                        HudBar(FVector2D(140.f, 8.f),
                               TAttribute<float>::CreateLambda([Self]() { return Self.IsValid() ? Self->GetFocus01() : 0.f; }),
                               FLinearColor(0.36f, 0.6f, 0.95f, 0.95f))
                    ]
                    + SOverlay::Slot()
                    [
                        HudNotch(140.f, TAttribute<float>::CreateLambda([Self]() { return Self.IsValid() ? Self->GetCastCostNotch01() : -1.f; }))
                    ]
                ]
            ]
        ];

    WidgetPlayer = PC->GetLocalPlayer();
    Viewport->AddViewportWidgetForPlayer(PC->GetLocalPlayer(), Widget.ToSharedRef(), 6);
}

void UNexusWeaponHUDComponent::EndPlay(const EEndPlayReason::Type Reason)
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
