#include "NexusLevelXPComponent.h"

#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "NexusPauseMenuComponent.h"
#include "NexusSkillTreeComponent.h"
#include "NexusUIWidgets.h"

#define LOCTEXT_NAMESPACE "NexusHUD"

namespace
{
using namespace NexusUI;
using FSelf = TWeakObjectPtr<UNexusLevelXPComponent>;

/** Full for most of the time left, fading over the last part. */
float FadeOut(float Remaining) { return FMath::Clamp(Remaining / 0.5f, 0.f, 1.f); }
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
    return IsHUDShown(GetOwner());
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
    Toast.Text = Amount > 0 ? FText::Format(LOCTEXT("XPGain", "+{0} XP"), Amount) : FText::Format(LOCTEXT("XPLoss", "{0} XP"), Amount);
    Toast.Source = Source;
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
        // One Skill Point per level (skills-progression-system.md).
        AddSkillPoints(LevelsGained);
        LevelUpText = FText::Format(LOCTEXT("LevelUpPoints", "+{0} Skill {0}|plural(one=Point,other=Points) awarded"), LevelsGained);
        // Display setting "Reduce motion": skip the big banner (the toast above still shows either way).
        const UNexusPauseMenuComponent* Menu = GetOwner()->FindComponentByClass<UNexusPauseMenuComponent>();
        if (!Menu || !Menu->bReduceMotion)
        {
            LevelUpRemaining = LevelUpCelebrationSeconds;
        }
    }
}

void UNexusLevelXPComponent::AddSkillPoints(int32 Points)
{
    if (UNexusSkillTreeComponent* Skills = GetOwner()->FindComponentByClass<UNexusSkillTreeComponent>())
    {
        Skills->SkillPointsTotal += Points;
    }
}

void UNexusLevelXPComponent::GrantMilestoneBonusPoint(const FText& Reason)
{
    AddSkillPoints(1);
    MilestoneText = Reason;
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

    FSelf Self(this);

    // XP-gain toasts, newest at the bottom, each fading as its time runs out.
    TSharedRef<SVerticalBox> ToastStack = SNew(SVerticalBox);
    for (int32 I = FMath::Max(MaxToasts, 1) - 1; I >= 0; --I)
    {
        auto Toast = [Self, I]() -> const FNexusXPToast* { return Self.IsValid() && Self->Toasts.IsValidIndex(I) ? &Self->Toasts[I] : nullptr; };
        ToastStack->AddSlot().AutoHeight().HAlign(HAlign_Left).Padding(0.f, 6.f, 0.f, 0.f)
        [
            SNew(SBox)
            .Visibility_Lambda([Toast]() { return DrawnIf(Toast() != nullptr); })
            [
                Faded(TAttribute<float>::CreateLambda([Toast]() { return Toast() ? FadeOut(Toast()->Remaining) : 0.f; }), Outlined(FSlateColor(Gold().CopyWithNewOpacity(0.35f)), FSlateColor(Gold().CopyWithNewOpacity(0.1f)), 10.f, FMargin(14.f, 9.f),
                    SNew(SHorizontalBox)
                    + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[Icon(TEXT("diamond"), 16.f, FSlateColor(Gold()))]
                    + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(10.f, 0.f, 0.f, 0.f)
                    [
                        SNew(SVerticalBox)
                        + SVerticalBox::Slot().AutoHeight()
                        [
                            Txt(TAttribute<FText>::CreateLambda([Toast]() { return Toast() ? Toast()->Text : FText::GetEmpty(); }), 13.f, FSlateColor(Hex(TEXT("fde68a"))), true)
                        ]
                        + SVerticalBox::Slot().AutoHeight()
                        [
                            SNew(SBox).Visibility_Lambda([Toast]() { return DrawnIf(Toast() && !Toast()->Source.IsEmpty()); })
                            [
                                Txt(TAttribute<FText>::CreateLambda([Toast]() { return Toast() ? Toast()->Source : FText::GetEmpty(); }), 10.f, FSlateColor(Muted()))
                            ]
                        ]
                    ]))
            ]
        ];
    }

    // The persistent readout: a small ring with the level in it and a sliver of XP, right of the health bar.
    const TSharedRef<SWidget> Readout =
        SNew(SHorizontalBox)
        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
        [
            SNew(SOverlay)
            + SOverlay::Slot()
            [
                SNew(SRing).Size(26.f).Thickness(2.5f).Track(FLinearColor(1.f, 1.f, 1.f, 0.16f)).Color(Gold())
                .Fraction_Lambda([Self]() { return Self.IsValid() ? Self->GetProgress01() : 0.f; })
            ]
            + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
            [
                HudText(TAttribute<FText>::CreateLambda([Self]() { return FText::AsNumber(Self.IsValid() ? Self->Level : 1); }), 9.f, FSlateColor(Ink()))
            ]
        ]
        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(8.f, 0.f, 0.f, 0.f)
        [
            SNew(SBar).Width(110.f).Height(4.f).Color(Gold()).Fraction_Lambda([Self]() { return Self.IsValid() ? Self->GetProgress01() : 0.f; })
        ];

    // Level-up: a moment in the upper middle, not a screen.
    const TSharedRef<SWidget> LevelUp =
        SNew(SVerticalBox)
        + SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)[HudText(LOCTEXT("LevelUpCaps", "LEVEL UP"), 13.f, FSlateColor(Hex(TEXT("c4b5fd"))))]
        + SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
        [
            HudText(TAttribute<FText>::CreateLambda([Self]() { return FText::AsNumber(Self.IsValid() ? Self->Level : 1); }), 46.f, FSlateColor(Gold()))
        ]
        + SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
        [
            HudText(TAttribute<FText>::CreateLambda([Self]() { return Self.IsValid() ? Self->LevelUpText : FText::GetEmpty(); }), 12.f, FSlateColor(Hex(TEXT("dce3eb"))), false)
        ];

    // A milestone's bonus point.
    const TSharedRef<SWidget> Milestone =
        SNew(SBox)
        .Visibility_Lambda([Self]() { return DrawnIf(Self.IsValid() && Self->MilestoneRemaining > 0.f); })
        [
            Outlined(FSlateColor(Violet().CopyWithNewOpacity(0.35f)), FSlateColor(Violet().CopyWithNewOpacity(0.1f)), 10.f, FMargin(16.f, 12.f),
                SNew(SHorizontalBox)
                + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[Icon(TEXT("star"), 20.f, FSlateColor(Hex(TEXT("c4b5fd"))))]
                + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(14.f, 0.f, 0.f, 0.f)
                [
                    SNew(SVerticalBox)
                    + SVerticalBox::Slot().AutoHeight()[Txt(LOCTEXT("MilestonePoint", "Bonus +1 Skill Point"), 13.f, FSlateColor(Hex(TEXT("c4b5fd"))), true)]
                    + SVerticalBox::Slot().AutoHeight().Padding(0.f, 3.f, 0.f, 0.f)
                    [
                        Txt(TAttribute<FText>::CreateLambda([Self]() { return Self.IsValid() ? Self->MilestoneText : FText::GetEmpty(); }), 10.5f, FSlateColor(Muted()))
                    ]
                ])
        ];

    Widget = SNew(SBox).Visibility_Lambda([Self]() { return DrawnIf(Self.IsValid() && Self->IsHUDVisible()); })
    [
        HudLayer(Self,
            SNew(SOverlay)
            + SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Bottom).Padding(248.f, 0.f, 0.f, 23.f)[Readout]
            + SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Bottom).Padding(32.f, 0.f, 0.f, 64.f)[ToastStack]
            + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Top).Padding(0.f, 190.f, 0.f, 0.f)
            [
                Faded(TAttribute<float>::CreateLambda([Self]() { return Self.IsValid() ? FadeOut(Self->LevelUpRemaining) : 0.f; }),
                      // A dark plate: the realms' neon signs are often right behind it.
                      SNew(SBorder).BorderImage(Rounded(14.f)).BorderBackgroundColor(Hex(TEXT("0a0c10"), 0.72f)).Padding(FMargin(30.f, 14.f))
                      .Visibility_Lambda([Self]() { return DrawnIf(Self.IsValid() && Self->LevelUpRemaining > 0.f); })
                      [
                          LevelUp
                      ])
            ]
            + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Top).Padding(0.f, 300.f, 0.f, 0.f)
            [
                Faded(TAttribute<float>::CreateLambda([Self]() { return Self.IsValid() ? FadeOut(Self->MilestoneRemaining) : 0.f; }), Milestone)
            ])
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
