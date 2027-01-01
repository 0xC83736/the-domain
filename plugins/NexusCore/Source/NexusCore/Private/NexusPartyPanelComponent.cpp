#include "NexusPartyPanelComponent.h"

#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "NexusUIWidgets.h"

#define LOCTEXT_NAMESPACE "NexusHUD"

namespace
{
using namespace NexusUI;
using FSelf = TWeakObjectPtr<UNexusPartyPanelComponent>;
constexpr int32 MaxPartyRows = 6;

FLinearColor Indigo() { return Hex(TEXT("a5b4fc")); }

/** One fixed party row; collapses entirely when Members has nothing at Index. */
TSharedRef<SWidget> PartyRow(FSelf Self, int32 Index)
{
    auto Member = [Self, Index]() -> const FNexusPartyMember* { return Self.IsValid() && Self->Members.IsValidIndex(Index) ? &Self->Members[Index] : nullptr; };
    auto IsSelf = [Member]() { return Member() && Member()->bLocalPlayer; };
    return SNew(SHorizontalBox)
        .Visibility_Lambda([Member]() { return DrawnIf(Member() != nullptr); })
        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 6.f, 8.f, 0.f)
        [
            SNew(SOverlay)
            + SOverlay::Slot()
            [
                SNew(SBorder).BorderImage(Rounded(13.f))
                .BorderBackgroundColor_Lambda([IsSelf]() { return FSlateColor(IsSelf() ? Indigo().CopyWithNewOpacity(0.2f) : FLinearColor(1.f, 1.f, 1.f, 0.06f)); })
            ]
            + SOverlay::Slot()
            [
                SNew(SRing).Size(26.f).Thickness(1.5f).Color_Lambda([IsSelf]() { return IsSelf() ? Indigo() : FLinearColor(1.f, 1.f, 1.f, 0.2f); })
            ]
            + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
            [
                Txt(TAttribute<FText>::CreateLambda([Member]() { return Member() ? FText::FromString(Member()->DisplayName.ToString().Left(1).ToUpper()) : FText::GetEmpty(); }), 11.f, FSlateColor(Ink()), true)
            ]
        ]
        + SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center).Padding(0.f, 6.f, 0.f, 0.f)
        [
            SNew(SVerticalBox)
            + SVerticalBox::Slot().AutoHeight()
            [
                SNew(SHorizontalBox)
                + SHorizontalBox::Slot().AutoWidth()
                [
                    Txt(TAttribute<FText>::CreateLambda([Member]() { return Member() ? Member()->DisplayName : FText::GetEmpty(); }), 10.5f,
                        TAttribute<FSlateColor>::CreateLambda([IsSelf]() { return FSlateColor(IsSelf() ? Ink() : Hex(TEXT("dce3eb"))); }))
                ]
                + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(5.f, 0.f, 0.f, 0.f)
                [
                    SNew(SBox).Visibility_Lambda([Member]() { return DrawnIf(Member() && Member()->bLeader); })
                    [
                        SNew(SHorizontalBox)
                        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[Icon(TEXT("star"), 9.f, FSlateColor(Indigo()))]
                        + SHorizontalBox::Slot().AutoWidth().Padding(3.f, 0.f, 0.f, 0.f)[Txt(LOCTEXT("Leader", "Leader"), 10.f, FSlateColor(Indigo()))]
                    ]
                ]
            ]
            + SVerticalBox::Slot().AutoHeight().Padding(0.f, 3.f, 0.f, 0.f)
            [
                SNew(SBar).Height(3.f)
                .Fraction_Lambda([Member]() { return Member() ? Member()->Health01 : 1.f; })
                .Color_Lambda([Member]() { return Member() && Member()->Health01 <= 0.3f ? Red() : Hex(TEXT("6ee7b7")); })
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
    return IsLocalPlayerPawn() && Members.Num() > 0 && IsHUDShown(GetOwner());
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

    FSelf Self(this);
    TSharedRef<SVerticalBox> Rows = SNew(SVerticalBox)
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 2.f)
        [
            SNew(SHorizontalBox)
            + SHorizontalBox::Slot().FillWidth(1.f)
            [
                Txt(TAttribute<FText>::CreateLambda([Self]() { return FText::Format(LOCTEXT("PartyCount", "PARTY ({0}/{1})"), Self.IsValid() ? Self->Members.Num() : 0, MaxPartyRows); }),
                    9.5f, FSlateColor(Indigo()), true)
            ]
            + SHorizontalBox::Slot().AutoWidth()
            [
                Txt(TAttribute<FText>::CreateLambda([Self]() { return Self.IsValid() ? Self->GetLootRuleText() : FText::GetEmpty(); }), 9.f, FSlateColor(Muted()))
            ]
        ];
    for (int32 I = 0; I < MaxPartyRows; ++I)
    {
        Rows->AddSlot().AutoHeight()[PartyRow(Self, I)];
    }

    Widget = SNew(SBox).Visibility_Lambda([Self]() { return DrawnIf(Self.IsValid() && Self->IsHUDVisible()); })
    [
        HudLayer(Self,
            SNew(SOverlay)
            + SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Top).Padding(32.f, 128.f, 0.f, 0.f)
            [
                SNew(SBox).WidthOverride(220.f)
                [
                    SNew(SBorder).BorderImage(Rounded(10.f)).BorderBackgroundColor(Indigo().CopyWithNewOpacity(0.2f)).Padding(1.f)
                    [
                        SNew(SBorder).BorderImage(Rounded(9.f)).BorderBackgroundColor(Hex(TEXT("0a0d12"), 0.8f)).Padding(10.f)[Rows]
                    ]
                ]
            ])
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
