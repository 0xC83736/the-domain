#include "NexusLevelXPComponent.h"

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

/** A thin fill bar: a dark track with a coloured bar over the Fraction (0..1) read. Mirrors NexusHUDComponent's HudBar. */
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
} // namespace

UNexusLevelXPComponent::UNexusLevelXPComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.TickGroup = TG_PostUpdateWork;
}

bool UNexusLevelXPComponent::IsLocalPlayerPawn() const
{
    const APawn* Pawn = Cast<APawn>(GetOwner());
    return Pawn && Pawn->IsLocallyControlled() && Pawn->IsPlayerControlled();
}

bool UNexusLevelXPComponent::IsHUDVisible() const
{
    if (!IsLocalPlayerPawn())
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

float UNexusLevelXPComponent::GetProgress01() const
{
    return XPForNextLevel > 0 ? FMath::Clamp(static_cast<float>(CurrentXP) / XPForNextLevel, 0.f, 1.f) : 0.f;
}

void UNexusLevelXPComponent::GrantXP(int32 Amount, const FText& Source)
{
    if (Amount == 0)
    {
        return;
    }
    CurrentXP += Amount;
    FNexusXPToast Toast;
    Toast.Text = Amount > 0 ? FText::Format(LOCTEXT("XPGain", "+{0} XP  ·  {1}"), Amount, Source)
                            : FText::Format(LOCTEXT("XPLoss", "{0} XP  ·  {1}"), Amount, Source);
    Toast.Remaining = ToastSeconds;
    Toasts.Insert(Toast, 0);
    if (Toasts.Num() > FMath::Max(MaxToasts, 1))
    {
        Toasts.SetNum(FMath::Max(MaxToasts, 1));
    }

    // A big grant can span several levels; loop so each threshold crossed bumps Level and carries the remainder over.
    int32 LevelsGained = 0;
    while (XPForNextLevel > 0 && CurrentXP >= XPForNextLevel)
    {
        CurrentXP -= XPForNextLevel;
        ++Level;
        ++LevelsGained;
    }
    if (LevelsGained > 0)
    {
        LevelUpText = LevelsGained == 1 ? FText::Format(LOCTEXT("LevelUp", "LEVEL {0}"), Level)
                                        : FText::Format(LOCTEXT("LevelUpMulti", "LEVEL {0}  (+{1})"), Level, LevelsGained);
        // Display setting "Reduce motion": skip the big banner (the toast above still shows either way).
        const UNexusPauseMenuComponent* Menu = GetOwner()->FindComponentByClass<UNexusPauseMenuComponent>();
        if (!Menu || !Menu->bReduceMotion)
        {
            LevelUpRemaining = LevelUpCelebrationSeconds;
        }
    }
}

void UNexusLevelXPComponent::GrantMilestoneBonusPoint(const FText& Reason)
{
    MilestoneText = FText::Format(LOCTEXT("Milestone", "+1 SKILL POINT  ·  {0}"), Reason);
    const UNexusPauseMenuComponent* Menu = GetOwner()->FindComponentByClass<UNexusPauseMenuComponent>();
    if (!Menu || !Menu->bReduceMotion)
    {
        MilestoneRemaining = MilestoneCelebrationSeconds;
    }
}

void UNexusLevelXPComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
    Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

    // Timers advance every frame, independent of whether the viewport widget has been built yet.
    for (int32 I = Toasts.Num() - 1; I >= 0; --I)
    {
        Toasts[I].Remaining -= DeltaTime;
        if (Toasts[I].Remaining <= 0.f)
        {
            Toasts.RemoveAt(I);
        }
    }
    LevelUpRemaining = FMath::Max(LevelUpRemaining - DeltaTime, 0.f);
    MilestoneRemaining = FMath::Max(MilestoneRemaining - DeltaTime, 0.f);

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

    TWeakObjectPtr<UNexusLevelXPComponent> Self(this);
    auto Visible = [Self]() {
        return Self.IsValid() && Self->IsHUDVisible() ? EVisibility::HitTestInvisible : EVisibility::Collapsed;
    };

    Widget = SNew(SOverlay)
        .Visibility_Lambda(Visible)
        // The persistent readout: level, then an XP bar, docked above the ability hotbar (which sits ~76px up).
        + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Bottom).Padding(0.f, 0.f, 0.f, 132.f)
        [
            SNew(SVerticalBox)
            + SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
            [
                SNew(STextBlock)
                .Text_Lambda([Self]() {
                    return Self.IsValid() ? FText::Format(LOCTEXT("LevelReadout", "LEVEL {0}"), Self->Level) : FText::GetEmpty();
                })
                .Font(FCoreStyle::GetDefaultFontStyle("Bold", 11))
                .ColorAndOpacity(HudText)
                .Justification(ETextJustify::Center)
                .ShadowOffset(FVector2D(1.f, 1.f))
                .ShadowColorAndOpacity(HudShadow)
            ]
            + SVerticalBox::Slot().AutoHeight().Padding(0.f, 2.f, 0.f, 0.f)
            [
                HudBar(FVector2D(220.f, 6.f),
                       TAttribute<float>::CreateLambda([Self]() { return Self.IsValid() ? Self->GetProgress01() : 0.f; }),
                       FLinearColor(0.68f, 0.5f, 0.95f, 0.95f))
            ]
        ]
        // XP-gain toasts, stacked upward, each fading as its Remaining runs out.
        + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Bottom).Padding(0.f, 0.f, 0.f, 160.f)
        [
            SNew(SVerticalBox)
            .Visibility_Lambda([Self]() {
                return Self.IsValid() && Self->Toasts.Num() > 0 ? EVisibility::HitTestInvisible : EVisibility::Collapsed;
            })
            + SVerticalBox::Slot().AutoHeight()
            [
                SNew(STextBlock)
                .Text_Lambda([Self]() { return Self.IsValid() && Self->Toasts.IsValidIndex(0) ? Self->Toasts[0].Text : FText::GetEmpty(); })
                .Font(FCoreStyle::GetDefaultFontStyle("Regular", 12))
                .ColorAndOpacity_Lambda([Self]() {
                    const float A = Self.IsValid() && Self->Toasts.IsValidIndex(0)
                                       ? FMath::Clamp(Self->Toasts[0].Remaining / FMath::Max(Self->ToastSeconds, 0.01f), 0.f, 1.f)
                                       : 0.f;
                    return FSlateColor(FLinearColor(0.68f, 0.5f, 0.95f, A));
                })
                .Justification(ETextJustify::Center)
                .ShadowOffset(FVector2D(1.f, 1.f))
                .ShadowColorAndOpacity(HudShadow)
            ]
        ]
        // Level-up celebration: a large centred banner for LevelUpCelebrationSeconds.
        + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center).Padding(0.f, -120.f, 0.f, 0.f)
        [
            SNew(STextBlock)
            .Visibility_Lambda([Self]() {
                return Self.IsValid() && Self->LevelUpRemaining > 0.f ? EVisibility::HitTestInvisible : EVisibility::Collapsed;
            })
            .Text_Lambda([Self]() { return Self.IsValid() ? Self->LevelUpText : FText::GetEmpty(); })
            .Font(FCoreStyle::GetDefaultFontStyle("Bold", 28))
            .ColorAndOpacity_Lambda([Self]() {
                const float A = Self.IsValid() ? FMath::Clamp(Self->LevelUpRemaining / FMath::Max(Self->LevelUpCelebrationSeconds, 0.01f), 0.f, 1.f) : 0.f;
                return FSlateColor(FLinearColor(1.f, 0.85f, 0.3f, A));
            })
            .Justification(ETextJustify::Center)
            .ShadowOffset(FVector2D(2.f, 2.f))
            .ShadowColorAndOpacity(HudShadow)
        ]
        // Milestone bonus-point callout: a smaller banner just under where the level-up banner sits.
        + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center).Padding(0.f, -80.f, 0.f, 0.f)
        [
            SNew(STextBlock)
            .Visibility_Lambda([Self]() {
                return Self.IsValid() && Self->MilestoneRemaining > 0.f ? EVisibility::HitTestInvisible : EVisibility::Collapsed;
            })
            .Text_Lambda([Self]() { return Self.IsValid() ? Self->MilestoneText : FText::GetEmpty(); })
            .Font(FCoreStyle::GetDefaultFontStyle("Bold", 16))
            .ColorAndOpacity_Lambda([Self]() {
                const float A = Self.IsValid() ? FMath::Clamp(Self->MilestoneRemaining / FMath::Max(Self->MilestoneCelebrationSeconds, 0.01f), 0.f, 1.f) : 0.f;
                return FSlateColor(FLinearColor(0.36f, 0.86f, 0.95f, A));
            })
            .Justification(ETextJustify::Center)
            .ShadowOffset(FVector2D(1.f, 1.f))
            .ShadowColorAndOpacity(HudShadow)
        ];

    WidgetPlayer = PC->GetLocalPlayer();
    Viewport->AddViewportWidgetForPlayer(PC->GetLocalPlayer(), Widget.ToSharedRef(), 6);
}

void UNexusLevelXPComponent::EndPlay(const EEndPlayReason::Type Reason)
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
