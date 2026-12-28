#include "NexusPartyPanelComponent.h"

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
constexpr int32 MaxPartyRows = 6;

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

/** One fixed party row; collapses entirely when Members has nothing at Index. */
TSharedRef<SWidget> PartyRow(TWeakObjectPtr<UNexusPartyPanelComponent> Self, int32 Index)
{
    auto Member = [Self, Index]() -> const FNexusPartyMember* {
        return Self.IsValid() && Self->Members.IsValidIndex(Index) ? &Self->Members[Index] : nullptr;
    };
    return SNew(SBox)
        .Visibility_Lambda([Member]() { return Member() ? EVisibility::HitTestInvisible : EVisibility::Collapsed; })
        .Padding(FMargin(0.f, 2.f))
        [
            SNew(SBorder)
            .BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
            .BorderBackgroundColor_Lambda([Member]() {
                const FNexusPartyMember* M = Member();
                return M && M->bLocalPlayer ? FLinearColor(0.13f, 0.83f, 0.93f, 0.12f) : FLinearColor(0.f, 0.f, 0.f, 0.3f);
            })
            .Padding(FMargin(8.f, 4.f))
            [
                SNew(SHorizontalBox)
                + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 0.f, 6.f, 0.f)
                [
                    SNew(STextBlock)
                    .Visibility_Lambda([Member]() { const FNexusPartyMember* M = Member(); return M && M->bLeader ? EVisibility::Visible : EVisibility::Collapsed; })
                    .Text(FText::FromString(TEXT("\u2605"))) // a plain star glyph, not an asset icon
                    .Font(FCoreStyle::GetDefaultFontStyle("Bold", 12))
                    .ColorAndOpacity(FLinearColor(0.96f, 0.76f, 0.26f, 0.95f))
                ]
                + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
                [
                    SNew(SBox).WidthOverride(96.f)
                    [
                        SNew(STextBlock)
                        .Text_Lambda([Member]() { const FNexusPartyMember* M = Member(); return M ? M->DisplayName : FText::GetEmpty(); })
                        .Font(FCoreStyle::GetDefaultFontStyle("Regular", 12))
                        .ColorAndOpacity(HudText)
                        .ShadowOffset(FVector2D(1.f, 1.f))
                        .ShadowColorAndOpacity(HudShadow)
                    ]
                ]
                + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(8.f, 0.f, 0.f, 0.f)
                [
                    HudBar(FVector2D(90.f, 8.f),
                           TAttribute<float>::CreateLambda([Member]() { const FNexusPartyMember* M = Member(); return M ? M->Health01 : 1.f; }),
                           TAttribute<FLinearColor>::CreateLambda([Member]() {
                               const float H = Member() ? Member()->Health01 : 1.f;
                               return H > 0.5f ? FLinearColor(0.2f, 0.85f, 0.55f, 0.95f)
                                               : FMath::Lerp(FLinearColor(0.9f, 0.3f, 0.25f, 0.95f),
                                                              FLinearColor(0.95f, 0.75f, 0.2f, 0.95f), H / 0.5f);
                           }))
                ]
            ]
        ];
}
} // namespace

UNexusPartyPanelComponent::UNexusPartyPanelComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.TickGroup = TG_PostUpdateWork;
}

bool UNexusPartyPanelComponent::IsLocalPlayerPawn() const
{
    const APawn* Pawn = Cast<APawn>(GetOwner());
    return Pawn && Pawn->IsLocallyControlled() && Pawn->IsPlayerControlled();
}

bool UNexusPartyPanelComponent::IsHUDVisible() const
{
    if (!IsLocalPlayerPawn() || Members.Num() == 0)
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

FText UNexusPartyPanelComponent::GetLootRuleText() const
{
    switch (LootRule)
    {
    case ENexusLootRule::FreeForAll:
        return LOCTEXT("LootFFA", "Free for All");
    case ENexusLootRule::RoundRobin:
        return LOCTEXT("LootRR", "Round Robin");
    case ENexusLootRule::LeaderDecides:
        return LOCTEXT("LootLeader", "Leader Decides");
    default:
        return FText::GetEmpty();
    }
}

void UNexusPartyPanelComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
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

    TWeakObjectPtr<UNexusPartyPanelComponent> Self(this);
    auto Visible = [Self]() {
        return Self.IsValid() && Self->IsHUDVisible() ? EVisibility::HitTestInvisible : EVisibility::Collapsed;
    };

    TSharedRef<SVerticalBox> Rows = SNew(SVerticalBox);
    for (int32 I = 0; I < MaxPartyRows; ++I)
    {
        Rows->AddSlot().AutoHeight()
        [
            PartyRow(Self, I)
        ];
    }

    Widget = SNew(SOverlay)
        .Visibility_Lambda(Visible)
        + SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Top).Padding(24.f, 90.f, 0.f, 0.f)
        [
            SNew(SVerticalBox)
            + SVerticalBox::Slot().AutoHeight()
            [
                Rows
            ]
            + SVerticalBox::Slot().AutoHeight().Padding(8.f, 4.f, 0.f, 0.f)
            [
                SNew(STextBlock)
                .Text_Lambda([Self]() {
                    if (!Self.IsValid())
                    {
                        return FText::GetEmpty();
                    }
                    return FText::Format(LOCTEXT("PartyLoot", "PARTY {0}/{1}  ·  {2}"), Self->Members.Num(), MaxPartyRows,
                                         Self->GetLootRuleText());
                })
                .Font(FCoreStyle::GetDefaultFontStyle("Regular", 10))
                .ColorAndOpacity(HudText.CopyWithNewOpacity(0.75f))
                .ShadowOffset(FVector2D(1.f, 1.f))
                .ShadowColorAndOpacity(HudShadow)
            ]
        ];

    WidgetPlayer = PC->GetLocalPlayer();
    Viewport->AddViewportWidgetForPlayer(PC->GetLocalPlayer(), Widget.ToSharedRef(), 6);
}

void UNexusPartyPanelComponent::EndPlay(const EEndPlayReason::Type Reason)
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
