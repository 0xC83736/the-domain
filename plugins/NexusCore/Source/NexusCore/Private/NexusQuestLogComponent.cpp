#include "NexusQuestLogComponent.h"

#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SSpacer.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "NexusHUD"

namespace
{
const FLinearColor HudText(0.9f, 0.94f, 1.f, 0.9f);
const FLinearColor HudShadow(0.f, 0.f, 0.f, 0.7f);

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

bool MatchesTab(const FNexusQuestEntry& Q, ENexusQuestLogTab Tab)
{
    switch (Tab)
    {
    case ENexusQuestLogTab::Available:
        return Q.bAvailable && !Q.bAccepted;
    case ENexusQuestLogTab::Active:
        return Q.bAccepted && !Q.bComplete;
    case ENexusQuestLogTab::Completed:
        return Q.bComplete;
    default:
        return false;
    }
}

TSharedRef<SWidget> TabButton(TWeakObjectPtr<UNexusQuestLogComponent> Self, ENexusQuestLogTab Tab, TFunction<FText()> Label)
{
    return SNew(SButton)
        .ButtonStyle(FCoreStyle::Get(), "NoBorder")
        .OnClicked_Lambda([Self, Tab]() {
            if (Self.IsValid())
            {
                Self->ActiveTab = Tab;
            }
            return FReply::Handled();
        })
        [
            SNew(SBorder)
            .BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
            .BorderBackgroundColor_Lambda([Self, Tab]() {
                return Self.IsValid() && Self->ActiveTab == Tab ? FLinearColor(0.13f, 0.83f, 0.93f, 0.3f) : FLinearColor(1.f, 1.f, 1.f, 0.06f);
            })
            .Padding(FMargin(14.f, 5.f))
            [
                SNew(STextBlock)
                .Text_Lambda(MoveTemp(Label))
                .Font(FCoreStyle::GetDefaultFontStyle("Bold", 11))
                .ColorAndOpacity(HudText)
            ]
        ];
}

/** One fixed journal row, bound live to Quests[Index]; collapses when Index is out of range or the tab doesn't match. */
TSharedRef<SWidget> QuestRow(TWeakObjectPtr<UNexusQuestLogComponent> Self, int32 Index)
{
    auto Entry = [Self, Index]() -> const FNexusQuestEntry* {
        return Self.IsValid() && Self->Quests.IsValidIndex(Index) ? &Self->Quests[Index] : nullptr;
    };
    return SNew(SBox)
        .Visibility_Lambda([Self, Entry]() {
            const FNexusQuestEntry* E = Entry();
            return (E && Self.IsValid() && MatchesTab(*E, Self->ActiveTab)) ? EVisibility::Visible : EVisibility::Collapsed;
        })
        .Padding(FMargin(0.f, 3.f))
        [
            SNew(SBorder)
            .BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
            .BorderBackgroundColor(FLinearColor(1.f, 1.f, 1.f, 0.05f))
            .Padding(FMargin(10.f, 6.f))
            [
                SNew(SHorizontalBox)
                + SHorizontalBox::Slot().FillWidth(1.f)
                [
                    SNew(SVerticalBox)
                    + SVerticalBox::Slot().AutoHeight()
                    [
                        SNew(SHorizontalBox)
                        + SHorizontalBox::Slot().AutoWidth()
                        [
                            SNew(STextBlock)
                            .Text_Lambda([Entry]() { const FNexusQuestEntry* E = Entry(); return E ? E->Title : FText::GetEmpty(); })
                            .Font(FCoreStyle::GetDefaultFontStyle("Bold", 13))
                            .ColorAndOpacity(HudText)
                        ]
                        + SHorizontalBox::Slot().AutoWidth().Padding(8.f, 0.f, 0.f, 0.f)
                        [
                            SNew(STextBlock)
                            .Visibility_Lambda([Entry]() { const FNexusQuestEntry* E = Entry(); return E && E->bPartyShareable ? EVisibility::Visible : EVisibility::Collapsed; })
                            .Text(LOCTEXT("PartyShareable", "[Party]"))
                            .Font(FCoreStyle::GetDefaultFontStyle("Regular", 10))
                            .ColorAndOpacity(FLinearColor(0.68f, 0.5f, 0.95f, 0.9f))
                        ]
                    ]
                    + SVerticalBox::Slot().AutoHeight().Padding(0.f, 1.f, 0.f, 0.f)
                    [
                        SNew(STextBlock)
                        .Text_Lambda([Entry]() { const FNexusQuestEntry* E = Entry(); return E ? E->GiverName : FText::GetEmpty(); })
                        .Font(FCoreStyle::GetDefaultFontStyle("Regular", 10))
                        .ColorAndOpacity(HudText.CopyWithNewOpacity(0.65f))
                    ]
                    + SVerticalBox::Slot().AutoHeight().Padding(0.f, 3.f, 0.f, 0.f)
                    [
                        SNew(STextBlock)
                        .Visibility_Lambda([Entry]() { const FNexusQuestEntry* E = Entry(); return E && E->bAccepted ? EVisibility::Visible : EVisibility::Collapsed; })
                        .Text_Lambda([Self, Index]() {
                            return Self.IsValid() ? Self->GetObjectivesSummary(Index) : FText::GetEmpty();
                        })
                        .Font(FCoreStyle::GetDefaultFontStyle("Regular", 11))
                        .ColorAndOpacity(FLinearColor(0.7f, 0.78f, 0.85f, 0.95f))
                    ]
                ]
                + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(10.f, 0.f, 0.f, 0.f)
                [
                    SNew(SButton)
                    .Visibility_Lambda([Entry]() { const FNexusQuestEntry* E = Entry(); return E && !E->bAccepted && E->bAvailable ? EVisibility::Visible : EVisibility::Collapsed; })
                    .OnClicked_Lambda([Self, Index]() {
                        if (Self.IsValid())
                        {
                            Self->RequestAcceptQuest(Index);
                        }
                        return FReply::Handled();
                    })
                    [
                        SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
                        .BorderBackgroundColor(FLinearColor(0.2f, 0.6f, 0.95f, 0.5f)).Padding(FMargin(10.f, 4.f))
                        [ SNew(STextBlock).Text(LOCTEXT("Accept", "Accept")).Font(FCoreStyle::GetDefaultFontStyle("Bold", 11)).ColorAndOpacity(FLinearColor::White) ]
                    ]
                ]
                + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(10.f, 0.f, 0.f, 0.f)
                [
                    SNew(SButton)
                    .Visibility_Lambda([Entry]() { const FNexusQuestEntry* E = Entry(); return E && E->bAccepted && !E->bComplete ? EVisibility::Visible : EVisibility::Collapsed; })
                    .IsEnabled_Lambda([Self, Index]() { return Self.IsValid() && Self->IsQuestTurnable(Index); })
                    .OnClicked_Lambda([Self, Index]() {
                        if (Self.IsValid())
                        {
                            Self->RequestTurnIn(Index);
                        }
                        return FReply::Handled();
                    })
                    [
                        SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
                        .BorderBackgroundColor(FLinearColor(0.96f, 0.76f, 0.26f, 0.5f)).Padding(FMargin(10.f, 4.f))
                        [ SNew(STextBlock).Text(LOCTEXT("TurnIn", "Turn In")).Font(FCoreStyle::GetDefaultFontStyle("Bold", 11)).ColorAndOpacity(FLinearColor::White) ]
                    ]
                ]
            ]
        ];
}
} // namespace

UNexusQuestLogComponent::UNexusQuestLogComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.TickGroup = TG_PostUpdateWork;
}

bool UNexusQuestLogComponent::IsLocalPlayerPawn() const
{
    const APawn* Pawn = Cast<APawn>(GetOwner());
    return Pawn && Pawn->IsLocallyControlled() && Pawn->IsPlayerControlled();
}

void UNexusQuestLogComponent::OpenJournal() { bOpen = true; }
void UNexusQuestLogComponent::CloseJournal() { bOpen = false; }
void UNexusQuestLogComponent::ToggleJournal() { bOpen = !bOpen; }

bool UNexusQuestLogComponent::IsQuestTurnable(int32 QuestIndex) const
{
    if (!Quests.IsValidIndex(QuestIndex))
    {
        return false;
    }
    for (const FNexusQuestObjective& Obj : Quests[QuestIndex].Objectives)
    {
        if (Obj.Progress < Obj.Target)
        {
            return false;
        }
    }
    return true;
}

FText UNexusQuestLogComponent::GetObjectivesSummary(int32 QuestIndex) const
{
    if (!Quests.IsValidIndex(QuestIndex))
    {
        return FText::GetEmpty();
    }
    TArray<FText> Parts;
    for (const FNexusQuestObjective& Obj : Quests[QuestIndex].Objectives)
    {
        Parts.Add(FText::Format(LOCTEXT("Objective", "{0} {1}/{2}"), Obj.Description, Obj.Progress, Obj.Target));
    }
    return FText::Join(LOCTEXT("ObjectiveSep", "   ·   "), Parts);
}

void UNexusQuestLogComponent::RequestAcceptQuest(int32 QuestIndex)
{
    if (Quests.IsValidIndex(QuestIndex) && Quests[QuestIndex].bAvailable && !Quests[QuestIndex].bAccepted)
    {
        Quests[QuestIndex].bAccepted = true;
    }
}

void UNexusQuestLogComponent::RequestTurnIn(int32 QuestIndex)
{
    if (Quests.IsValidIndex(QuestIndex) && Quests[QuestIndex].bAccepted && !Quests[QuestIndex].bComplete && IsQuestTurnable(QuestIndex))
    {
        Quests[QuestIndex].bComplete = true;
    }
}

void UNexusQuestLogComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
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

    TWeakObjectPtr<UNexusQuestLogComponent> Self(this);

    TSharedRef<SScrollBox> List = SNew(SScrollBox);
    for (int32 I = 0; I < MaxRows; ++I)
    {
        List->AddSlot()
        [
            QuestRow(Self, I)
        ];
    }

    Widget = SNew(SOverlay)
        .Visibility_Lambda([Self]() {
            return Self.IsValid() && Self->IsOpen() && Self->IsLocalPlayerPawn() ? EVisibility::Visible : EVisibility::Collapsed;
        })
        + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
        [
            SNew(SBox).WidthOverride(520.f).HeightOverride(460.f)
            [
                SNew(SBorder)
                .BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
                .BorderBackgroundColor(FLinearColor(0.02f, 0.03f, 0.05f, 0.92f))
                .Padding(18.f)
                [
                    SNew(SVerticalBox)
                    + SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 10.f)
                    [
                        SNew(SHorizontalBox)
                        + SHorizontalBox::Slot().AutoWidth()
                        [
                            HudLabel([]() { return LOCTEXT("Journal", "JOURNAL"); }, 16)
                        ]
                        + SHorizontalBox::Slot().FillWidth(1.f)[SNew(SSpacer)]
                        + SHorizontalBox::Slot().AutoWidth()
                        [
                            SNew(SHorizontalBox)
                            + SHorizontalBox::Slot().AutoWidth()[TabButton(Self, ENexusQuestLogTab::Available, []() { return LOCTEXT("Available", "Available"); })]
                            + SHorizontalBox::Slot().AutoWidth().Padding(4.f, 0.f, 0.f, 0.f)[TabButton(Self, ENexusQuestLogTab::Active, []() { return LOCTEXT("Active", "Active"); })]
                            + SHorizontalBox::Slot().AutoWidth().Padding(4.f, 0.f, 0.f, 0.f)[TabButton(Self, ENexusQuestLogTab::Completed, []() { return LOCTEXT("Completed", "Completed"); })]
                        ]
                    ]
                    + SVerticalBox::Slot().FillHeight(1.f)
                    [
                        List
                    ]
                ]
            ]
        ];

    WidgetPlayer = PC->GetLocalPlayer();
    Viewport->AddViewportWidgetForPlayer(PC->GetLocalPlayer(), Widget.ToSharedRef(), 10);
}

void UNexusQuestLogComponent::EndPlay(const EEndPlayReason::Type Reason)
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
