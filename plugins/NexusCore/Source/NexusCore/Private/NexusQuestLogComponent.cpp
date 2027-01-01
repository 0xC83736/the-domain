#include "NexusQuestLogComponent.h"

#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "NexusHUDComponent.h"
#include "NexusUIWidgets.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SSpacer.h"

#define LOCTEXT_NAMESPACE "NexusHUD"

namespace
{
using namespace NexusUI;
using FSelf = TWeakObjectPtr<UNexusQuestLogComponent>;
using FGetEntry = TFunction<const FNexusQuestEntry*()>;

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

/** One field of an entry as live text; empty while there is no entry. */
TAttribute<FText> EntryText(FGetEntry Entry, TFunction<FText(const FNexusQuestEntry&)> Make)
{
    return TAttribute<FText>::CreateLambda([Entry, Make]() { return Entry() ? Make(*Entry()) : FText::GetEmpty(); });
}

TSharedRef<SWidget> TabButton(FSelf Self, ENexusQuestLogTab Tab, FText Name)
{
    auto Active = [Self, Tab]() { return Self.IsValid() && Self->ActiveTab == Tab; };
    return SNew(SButton)
        .IsFocusable(false) // Space/Enter (Jump) must not re-press the last-clicked button
        .ButtonStyle(FCoreStyle::Get(), "NoBorder")
        .ContentPadding(0.f)
        .OnClicked_Lambda([Self, Tab]() {
            if (Self.IsValid())
            {
                Self->SetTab(Tab);
            }
            return FReply::Handled();
        })
        [
            Outlined(TAttribute<FSlateColor>::CreateLambda([Active]() { return FSlateColor(Active() ? Teal().CopyWithNewOpacity(0.45f) : Hairline()); }),
                     TAttribute<FSlateColor>::CreateLambda([Active]() { return FSlateColor(Teal().CopyWithNewOpacity(Active() ? 0.14f : 0.f)); }),
                     7.f, FMargin(16.f, 7.f),
                     Txt(TAttribute<FText>::CreateLambda([Self, Tab, Name]() {
                             return FText::Format(LOCTEXT("TabCount", "{0} · {1}"), Name, Self.IsValid() ? Self->CountInTab(Tab) : 0);
                         }),
                         12.f, TAttribute<FSlateColor>::CreateLambda([Active]() { return FSlateColor(Active() ? Hex(TEXT("5eead4")) : Body()); }), true))
        ];
}

/** The objective a list row reports on: the first unfinished one, else the last. */
const FNexusQuestObjective* RowObjective(const FNexusQuestEntry* E)
{
    if (!E || E->Objectives.Num() == 0)
    {
        return nullptr;
    }
    const FNexusQuestObjective* Open = E->Objectives.FindByPredicate([](const FNexusQuestObjective& O) { return O.Progress < O.Target; });
    return Open ? Open : &E->Objectives.Last();
}

float ObjectiveFraction(const FNexusQuestObjective* O)
{
    return O && O->Target > 0 ? float(O->Progress) / float(O->Target) : 0.f;
}

FText ObjectiveCount(const FNexusQuestObjective* O)
{
    return O ? FText::Format(LOCTEXT("ObjectiveCount", "{0} / {1}"), O->Progress, O->Target) : FText::GetEmpty();
}

/** A small outlined tag: the realm (grey), party (violet) or repeat rule (gold); hidden while empty. */
TSharedRef<SWidget> TagChip(TAttribute<FText> Text, FLinearColor Color)
{
    return SNew(SBox).Visibility_Lambda([Text]() { return DrawnIf(!Text.Get().IsEmpty()); }).Padding(FMargin(6.f, 0.f, 0.f, 0.f))
    [
        Outlined(FSlateColor(Color.CopyWithNewOpacity(0.35f)), FSlateColor(Color.CopyWithNewOpacity(0.08f)), 5.f, FMargin(6.f, 2.f),
                 Txt(Text, 10.f, FSlateColor(Color)))
    ];
}

/** One fixed journal row, bound live to Quests[Index]; collapses when Index is out of range or the tab doesn't match. */
TSharedRef<SWidget> QuestRow(FSelf Self, int32 Index)
{
    FGetEntry Entry = [Self, Index]() -> const FNexusQuestEntry* {
        return Self.IsValid() && Self->Quests.IsValidIndex(Index) ? &Self->Quests[Index] : nullptr;
    };
    auto Picked = [Self, Index]() { return Self.IsValid() && Self->GetSelectedQuest() == Index; };
    auto Objective = [Entry]() { return RowObjective(Entry()); };
    return SNew(SBox)
        .Visibility_Lambda([Self, Entry]() { return ShownIf(Entry() && MatchesTab(*Entry(), Self->ActiveTab)); })
        .Padding(FMargin(0.f, 0.f, 0.f, 10.f))
        [
            SNew(SButton)
            .IsFocusable(false)
            .ButtonStyle(FCoreStyle::Get(), "NoBorder")
            .ContentPadding(0.f)
            .OnClicked_Lambda([Self, Index]() {
                if (Self.IsValid())
                {
                    Self->SelectQuest(Index);
                }
                return FReply::Handled();
            })
            [
                Outlined(TAttribute<FSlateColor>::CreateLambda([Picked]() { return FSlateColor(Picked() ? Teal() : Hairline()); }),
                         TAttribute<FSlateColor>::CreateLambda([Picked]() { return FSlateColor(Teal().CopyWithNewOpacity(Picked() ? 0.06f : 0.f)); }),
                         10.f, FMargin(13.f),
                    SNew(SVerticalBox)
                    + SVerticalBox::Slot().AutoHeight()
                    [
                        SNew(SHorizontalBox)
                        + SHorizontalBox::Slot().FillWidth(1.f)
                        [
                            Txt(EntryText(Entry, [](const FNexusQuestEntry& E) { return E.Title; }), 13.5f, FSlateColor(Ink()), true, true)
                        ]
                        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Top)
                        [
                            TagChip(EntryText(Entry, [](const FNexusQuestEntry& E) { return E.bPartyShareable ? LOCTEXT("PartyTag", "Party") : FText::GetEmpty(); }), Violet())
                        ]
                        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Top)
                        [
                            TagChip(EntryText(Entry, [](const FNexusQuestEntry& E) { return E.RepeatLabel; }), Hex(TEXT("fde68a")))
                        ]
                        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Top)
                        [
                            TagChip(EntryText(Entry, [](const FNexusQuestEntry& E) { return E.RealmName; }), Muted())
                        ]
                    ]
                    + SVerticalBox::Slot().AutoHeight().Padding(0.f, 3.f, 0.f, 0.f)
                    [
                        Txt(EntryText(Entry, [](const FNexusQuestEntry& E) { return E.GiverName; }), 10.5f, FSlateColor(Body()))
                    ]
                    + SVerticalBox::Slot().AutoHeight()
                    [
                        SNew(SVerticalBox)
                        .Visibility_Lambda([Entry, Objective]() { return ShownIf(Entry() && Entry()->bAccepted && Objective()); })
                        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 10.f, 0.f, 0.f)
                        [
                            SNew(SHorizontalBox)
                            + SHorizontalBox::Slot().FillWidth(1.f)
                            [
                                Txt(TAttribute<FText>::CreateLambda([Objective]() { return Objective() ? Objective()->Description : FText::GetEmpty(); }), 10.5f, FSlateColor(Muted()), false, true)
                            ]
                            + SHorizontalBox::Slot().AutoWidth().Padding(8.f, 0.f, 0.f, 0.f)
                            [
                                Txt(TAttribute<FText>::CreateLambda([Objective]() { return ObjectiveCount(Objective()); }), 10.5f, FSlateColor(Muted()))
                            ]
                        ]
                        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 5.f, 0.f, 0.f)
                        [
                            SNew(SBar).Height(4.f).Color(Teal()).Fraction_Lambda([Objective]() { return ObjectiveFraction(Objective()); })
                        ]
                    ])
            ]
        ];
}

/** One line of the page's OBJECTIVES: a box (ticked when done), the text, and the count. */
TSharedRef<SWidget> ObjectiveRow(FGetEntry Entry, int32 Index)
{
    auto Obj = [Entry, Index]() -> const FNexusQuestObjective* {
        return Entry() && Entry()->Objectives.IsValidIndex(Index) ? &Entry()->Objectives[Index] : nullptr;
    };
    auto Done = [Obj]() { return Obj() && Obj()->Progress >= Obj()->Target; };
    return SNew(SHorizontalBox)
        .Visibility_Lambda([Obj]() { return ShownIf(Obj() != nullptr); })
        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
        [
            SNew(SBox).WidthOverride(17.f).HeightOverride(17.f)
            [
                Outlined(TAttribute<FSlateColor>::CreateLambda([Done]() { return FSlateColor(Done() ? Teal() : Hex(TEXT("3d4756"))); }),
                         TAttribute<FSlateColor>::CreateLambda([Done]() { return FSlateColor(Teal().CopyWithNewOpacity(Done() ? 1.f : 0.f)); }), 4.f, FMargin(0.f),
                         SNew(SBox).HAlign(HAlign_Center).VAlign(VAlign_Center)
                         .Visibility_Lambda([Done]() { return Done() ? EVisibility::HitTestInvisible : EVisibility::Hidden; })
                         [
                             Icon(TEXT("check"), 11.f, FSlateColor(Hex(TEXT("062428"))))
                         ])
            ]
        ]
        + SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center).Padding(10.f, 5.f)
        [
            Txt(TAttribute<FText>::CreateLambda([Obj]() { return Obj() ? Obj()->Description : FText::GetEmpty(); }), 12.f,
                TAttribute<FSlateColor>::CreateLambda([Done]() { return FSlateColor(Done() ? Faint() : Hex(TEXT("dce3eb"))); }), false, true)
        ]
        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
        [
            Txt(TAttribute<FText>::CreateLambda([Obj]() { return ObjectiveCount(Obj()); }), 11.f,
                TAttribute<FSlateColor>::CreateLambda([Done]() { return FSlateColor(Done() ? Faint() : Hex(TEXT("5eead4"))); }), true)
        ];
}

TSharedRef<SWidget> Section(FText Title) { return Txt(Title, 10.5f, FSlateColor(Body()), true); }

/** The turn-in button's label: says what is left while it is disabled. */
FText TurnInText(const UNexusQuestLogComponent* Self, int32 Index)
{
    if (!Self || !Self->Quests.IsValidIndex(Index) || Self->IsQuestTurnable(Index))
    {
        return LOCTEXT("TurnIn", "Turn In");
    }
    const FNexusQuestObjective* Open = RowObjective(&Self->Quests[Index]);
    return Open ? FText::Format(LOCTEXT("TurnInLeft", "Turn In — {0} more needed"), Open->Target - Open->Progress) : LOCTEXT("TurnIn", "Turn In");
}

/** The middle card: everything about the selected quest. */
TSharedRef<SWidget> QuestPage(FSelf Self)
{
    auto Index = [Self]() { return Self.IsValid() ? Self->GetSelectedQuest() : INDEX_NONE; };
    FGetEntry Entry = [Self, Index]() -> const FNexusQuestEntry* {
        const int32 At = Index();
        return At != INDEX_NONE ? &Self->Quests[At] : nullptr;
    };

    TSharedRef<SVerticalBox> Objectives = SNew(SVerticalBox);
    for (int32 I = 0; I < UNexusQuestLogComponent::MaxObjectivesPerQuest; ++I)
    {
        Objectives->AddSlot().AutoHeight()[ObjectiveRow(Entry, I)];
    }

    const TSharedRef<SWidget> Rewards =
        SNew(SVerticalBox)
        .Visibility_Lambda([Entry]() { return ShownIf(Entry() && (Entry()->RewardXP > 0 || Entry()->RewardShards > 0)); })
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 22.f)[Rule()]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 10.f)[Section(LOCTEXT("Rewards", "REWARDS"))]
        + SVerticalBox::Slot().AutoHeight()
        [
            SNew(SHorizontalBox)
            + SHorizontalBox::Slot().AutoWidth().Padding(0.f, 0.f, 10.f, 0.f)
            [
                SNew(SBox).Visibility_Lambda([Entry]() { return ShownIf(Entry() && Entry()->RewardXP > 0); })
                [
                    IconPill(TEXT("sparkle"), EntryText(Entry, [](const FNexusQuestEntry& E) { return FText::Format(LOCTEXT("RewardXP", "+{0} XP"), E.RewardXP); }), Gold(), Hex(TEXT("fde68a")))
                ]
            ]
            + SHorizontalBox::Slot().AutoWidth()
            [
                SNew(SBox).Visibility_Lambda([Entry]() { return ShownIf(Entry() && Entry()->RewardShards > 0); })
                [
                    IconPill(TEXT("diamond"), EntryText(Entry, [](const FNexusQuestEntry& E) { return FText::Format(LOCTEXT("RewardShards", "{0} Shards"), E.RewardShards); }), Gold(), Hex(TEXT("fde68a")))
                ]
            ]
        ];

    const TSharedRef<SWidget> Actions =
        SNew(SVerticalBox)
        + SVerticalBox::Slot().AutoHeight()
        [
            SNew(SBox).Visibility_Lambda([Entry]() { return ShownIf(Entry() && MatchesTab(*Entry(), ENexusQuestLogTab::Available)); })
            [
                Button(LOCTEXT("Accept", "Accept Quest"), Teal(), FOnClicked::CreateLambda([Self, Index]() {
                           if (Self.IsValid())
                           {
                               const int32 Quest = Index();
                               Self->RequestAcceptQuest(Quest);
                               if (Self->Quests.IsValidIndex(Quest) && Self->Quests[Quest].bAccepted)
                               {
                                   Self->SelectQuest(Quest);
                                   Self->SetTab(ENexusQuestLogTab::Active);
                               }
                           }
                           return FReply::Handled();
                       }), true, false, 10)
            ]
        ]
        + SVerticalBox::Slot().AutoHeight()
        [
            SNew(SBox).Visibility_Lambda([Entry]() { return ShownIf(Entry() && MatchesTab(*Entry(), ENexusQuestLogTab::Active)); })
            [
                Button(TAttribute<FText>::CreateLambda([Self, Index]() { return TurnInText(Self.Get(), Index()); }), Teal(), FOnClicked::CreateLambda([Self, Index]() {
                           if (Self.IsValid())
                           {
                               Self->RequestTurnIn(Index());
                           }
                           return FReply::Handled();
                       }),
                       TAttribute<bool>::CreateLambda([Self, Index]() { return Self.IsValid() && Self->IsQuestTurnable(Index()); }), false, 10)
            ]
        ];

    const TSharedRef<SWidget> Page =
        SNew(SVerticalBox)
        .Visibility_Lambda([Entry]() { return ShownIf(Entry() != nullptr); })
        + SVerticalBox::Slot().AutoHeight()
        [
            SNew(SHorizontalBox)
            + SHorizontalBox::Slot().FillWidth(1.f)
            [
                Txt(EntryText(Entry, [](const FNexusQuestEntry& E) { return E.Title; }), 19.f, FSlateColor(Ink()), true, true)
            ]
            + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Top)
            [
                TagChip(EntryText(Entry, [](const FNexusQuestEntry& E) { return E.RepeatLabel.ToUpper(); }), Hex(TEXT("5eead4")))
            ]
        ]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 4.f, 0.f, 0.f)
        [
            Txt(EntryText(Entry, [](const FNexusQuestEntry& E) {
                    if (E.RealmName.IsEmpty() || E.GiverName.IsEmpty())
                    {
                        return E.GiverName.IsEmpty() ? E.RealmName : E.GiverName;
                    }
                    return FText::Format(LOCTEXT("GiverRealm", "{0} · {1}"), E.GiverName, E.RealmName);
                }), 11.f, FSlateColor(Body()))
        ]
        + SVerticalBox::Slot().AutoHeight()
        [
            SNew(SBox).Visibility_Lambda([Entry]() { return ShownIf(Entry() && !Entry()->Description.IsEmpty()); }).Padding(FMargin(0.f, 16.f, 0.f, 0.f))
            [
                Txt(EntryText(Entry, [](const FNexusQuestEntry& E) { return E.Description; }), 12.f, FSlateColor(Muted()), false, true)
            ]
        ]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 22.f, 0.f, 5.f)[Section(LOCTEXT("Objectives", "OBJECTIVES"))]
        + SVerticalBox::Slot().AutoHeight()[Objectives]
        + SVerticalBox::Slot().AutoHeight()[Rewards]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 28.f, 0.f, 0.f)[Actions];

    return SNew(SOverlay)
        + SOverlay::Slot()[Page]
        + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
        [
            SNew(SBox).Visibility_Lambda([Entry]() { return DrawnIf(Entry() == nullptr); })
            [
                Txt(LOCTEXT("NoQuestPicked", "The quest you pick is shown here"), 12.f, FSlateColor(Faint()))
            ]
        ];
}

/** What an empty tab says. */
FText EmptyTitle(ENexusQuestLogTab Tab)
{
    return Tab == ENexusQuestLogTab::Active      ? LOCTEXT("NoActive", "No active quests")
           : Tab == ENexusQuestLogTab::Available ? LOCTEXT("NoAvailable", "No quests on offer")
                                                 : LOCTEXT("NoCompleted", "Nothing completed yet");
}

FText EmptyBody(ENexusQuestLogTab Tab)
{
    return Tab == ENexusQuestLogTab::Active      ? LOCTEXT("NoActiveBody", "Quests you accept are tracked here and on your HUD.")
           : Tab == ENexusQuestLogTab::Available ? LOCTEXT("NoAvailableBody", "Quests you can take on will be listed here.")
                                                 : LOCTEXT("NoCompletedBody", "Quests you turn in are kept here.");
}

TSharedRef<SWidget> KeyValue(FText Key, TAttribute<FText> Value, FLinearColor ValueColor)
{
    return SNew(SHorizontalBox)
        + SHorizontalBox::Slot().FillWidth(1.f)[Txt(Key, 11.5f, FSlateColor(Muted()))]
        + SHorizontalBox::Slot().AutoWidth()[Txt(Value, 11.5f, FSlateColor(ValueColor))];
}

/** The right card: the player's level, what earns XP, and what the next level gives. */
TSharedRef<SWidget> LevelCard(FSelf Self)
{
    const FLinearColor Value = Hex(TEXT("dce3eb"));
    return SNew(SVerticalBox)
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 12.f)[Section(LOCTEXT("Leveling", "LEVELING"))]
        + SVerticalBox::Slot().AutoHeight()
        [
            KeyValue(LOCTEXT("CurrentLevel", "Current level"), InfoText(Self, [](const FPlayerInfo& I) { return FText::AsNumber(I.Level); }), Hex(TEXT("fde68a")))
        ]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 8.f, 0.f, 0.f)[SNew(SBar).Height(6.f).Color(Gold()).Fraction(InfoProgress(Self))]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 5.f, 0.f, 0.f)
        [
            SNew(SHorizontalBox)
            + SHorizontalBox::Slot().FillWidth(1.f)
            [
                Txt(InfoText(Self, [](const FPlayerInfo& I) { return FText::Format(LOCTEXT("XP", "{0} XP"), I.XP); }), 10.f, FSlateColor(Dim()))
            ]
            + SHorizontalBox::Slot().AutoWidth()
            [
                Txt(InfoText(Self, [](const FPlayerInfo& I) { return FText::Format(LOCTEXT("XP", "{0} XP"), I.XPForNext); }), 10.f, FSlateColor(Dim()))
            ]
        ]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 18.f)[Rule()]
        // Only what the realm server really pays XP for: quest turn-ins and combat kills.
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 10.f)[Section(LOCTEXT("XPSources", "XP SOURCES"))]
        + SVerticalBox::Slot().AutoHeight()[KeyValue(LOCTEXT("SrcQuest", "Quest completion"), LOCTEXT("SrcQuestV", "set per quest"), Value)]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 8.f, 0.f, 0.f)[KeyValue(LOCTEXT("SrcKill", "Combat kills"), LOCTEXT("SrcKillV", "set per enemy"), Value)]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 18.f)[Rule()]
        + SVerticalBox::Slot().AutoHeight()
        [
            Outlined(FSlateColor(Violet().CopyWithNewOpacity(0.3f)), FSlateColor(Violet().CopyWithNewOpacity(0.08f)), 10.f, FMargin(12.f),
                SNew(SVerticalBox)
                + SVerticalBox::Slot().AutoHeight()
                [
                    Txt(InfoText(Self, [](const FPlayerInfo& I) { return FText::Format(LOCTEXT("NextLevel", "Next milestone — Level {0}"), I.Level + 1); }), 11.5f, FSlateColor(Hex(TEXT("c4b5fd"))), true)
                ]
                + SVerticalBox::Slot().AutoHeight().Padding(0.f, 4.f, 0.f, 0.f)
                [
                    Txt(LOCTEXT("NextLevelBody", "Awards 1 skill point"), 10.5f, FSlateColor(Hex(TEXT("9684b3"))), false, true)
                ])
        ];
}

/** Top-right: the level ring and XP. */
TSharedRef<SWidget> LevelSummary(FSelf Self)
{
    return Panel(
        SNew(SHorizontalBox)
        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
        [
            SNew(SOverlay)
            + SOverlay::Slot()[SNew(SRing).Size(46.f).Thickness(4.f).Track(FLinearColor(1.f, 1.f, 1.f, 0.12f)).Color(Gold()).Fraction(InfoProgress(Self))]
            + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
            [
                Txt(InfoText(Self, [](const FPlayerInfo& I) { return FText::AsNumber(I.Level); }), 14.f, FSlateColor(Ink()), true)
            ]
        ]
        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(12.f, 0.f, 0.f, 0.f)
        [
            SNew(SVerticalBox)
            + SVerticalBox::Slot().AutoHeight()
            [
                Txt(InfoText(Self, [](const FPlayerInfo& I) { return FText::Format(LOCTEXT("LevelCaps", "LEVEL {0}"), I.Level); }), 11.f, FSlateColor(Hex(TEXT("fde68a"))), true)
            ]
            + SVerticalBox::Slot().AutoHeight().Padding(0.f, 2.f, 0.f, 0.f)
            [
                Txt(InfoText(Self, [](const FPlayerInfo& I) { return FText::Format(LOCTEXT("XPOf", "{0} / {1} XP"), I.XP, I.XPForNext); }), 10.5f, FSlateColor(Body()))
            ]
        ],
        FSlateColor(Hairline()), FMargin(18.f, 10.f));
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

int32 UNexusQuestLogComponent::GetSelectedQuest() const
{
    if (Quests.IsValidIndex(SelectedQuest) && MatchesTab(Quests[SelectedQuest], ActiveTab))
    {
        return SelectedQuest;
    }
    return Quests.IndexOfByPredicate([this](const FNexusQuestEntry& Q) { return MatchesTab(Q, ActiveTab); });
}

int32 UNexusQuestLogComponent::CountInTab(ENexusQuestLogTab Tab) const
{
    int32 Count = 0;
    for (const FNexusQuestEntry& Quest : Quests)
    {
        Count += MatchesTab(Quest, Tab) ? 1 : 0;
    }
    return Count;
}

void UNexusQuestLogComponent::UpdateTracker()
{
    UNexusHUDComponent* HUD = GetOwner() ? GetOwner()->FindComponentByClass<UNexusHUDComponent>() : nullptr;
    if (!HUD)
    {
        return;
    }
    auto IsActive = [](const FNexusQuestEntry& Q) { return MatchesTab(Q, ENexusQuestLogTab::Active); };
    const FNexusQuestEntry* Quest = Quests.IsValidIndex(SelectedQuest) && IsActive(Quests[SelectedQuest]) ? &Quests[SelectedQuest]
                                                                                                        : Quests.FindByPredicate(IsActive);
    if (Quest)
    {
        const FNexusQuestObjective* Objective = RowObjective(Quest);
        HUD->ObjectiveText = Objective ? FText::Format(LOCTEXT("Tracked", "{0}\n{1}  {2} / {3}"), Quest->Title, Objective->Description,
                                                       Objective->Progress, Objective->Target)
                                       : Quest->Title;
        HUD->ObjectiveProgress01 = Objective ? ObjectiveFraction(Objective) : -1.f;
        bTracking = true;
    }
    else if (bTracking)
    {
        HUD->ObjectiveText = FText::GetEmpty();
        HUD->ObjectiveProgress01 = -1.f;
        bTracking = false;
    }
}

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
    UpdateTracker();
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
    auto TabIsEmpty = [Self]() { return Self.IsValid() && Self->CountInTab(Self->ActiveTab) == 0; };

    TSharedRef<SScrollBox> List = SNew(SScrollBox).ScrollBarThickness(FVector2D(4.f, 4.f));
    for (int32 I = 0; I < MaxRows; ++I)
    {
        List->AddSlot()[QuestRow(Self, I)];
    }

    const TSharedRef<SWidget> Header =
        SNew(SHorizontalBox)
        + SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
        [
            SNew(SVerticalBox)
            + SVerticalBox::Slot().AutoHeight()[Txt(LOCTEXT("Journal", "Quest Journal"), 22.f, FSlateColor(Ink()), true)]
            + SVerticalBox::Slot().AutoHeight().Padding(0.f, 4.f, 0.f, 0.f)
            [
                Txt(LOCTEXT("JournalSub", "What you have taken on, and what is on offer"), 11.5f, FSlateColor(Body()))
            ]
        ]
        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[LevelSummary(Self)];

    const TSharedRef<SWidget> Tabs =
        SNew(SHorizontalBox)
        + SHorizontalBox::Slot().AutoWidth()[TabButton(Self, ENexusQuestLogTab::Active, LOCTEXT("Active", "Active"))]
        + SHorizontalBox::Slot().AutoWidth().Padding(8.f, 0.f, 0.f, 0.f)[TabButton(Self, ENexusQuestLogTab::Available, LOCTEXT("Available", "Available"))]
        + SHorizontalBox::Slot().AutoWidth().Padding(8.f, 0.f, 0.f, 0.f)[TabButton(Self, ENexusQuestLogTab::Completed, LOCTEXT("Completed", "Completed"))]
        + SHorizontalBox::Slot().FillWidth(1.f)[SNew(SSpacer)]
        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[Txt(LOCTEXT("JournalClose", "J or Esc to close"), 11.f, FSlateColor(Dim()))];

    const TSharedRef<SWidget> ListCard =
        SNew(SOverlay)
        + SOverlay::Slot()[List]
        + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
        [
            SNew(SVerticalBox)
            .Visibility_Lambda([TabIsEmpty]() { return DrawnIf(TabIsEmpty()); })
            + SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
            [
                Txt(TAttribute<FText>::CreateLambda([Self]() { return Self.IsValid() ? EmptyTitle(Self->ActiveTab) : FText::GetEmpty(); }), 13.5f, FSlateColor(Muted()), true)
            ]
            + SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0.f, 6.f, 0.f, 0.f)
            [
                Txt(TAttribute<FText>::CreateLambda([Self]() { return Self.IsValid() ? EmptyBody(Self->ActiveTab) : FText::GetEmpty(); }), 11.f, FSlateColor(Dim()))
            ]
        ];

    Widget = SNew(SBox)
        .Visibility_Lambda([Self]() { return ShownIf(Self.IsValid() && Self->IsOpen() && Self->IsLocalPlayerPawn()); })
        [
            Screen(SNew(SBoardBackground).Glow(Teal()),
                SNew(SBox).Padding(FMargin(40.f, 30.f, 40.f, 40.f))
                [
                    SNew(SVerticalBox)
                    + SVerticalBox::Slot().AutoHeight()[Header]
                    + SVerticalBox::Slot().AutoHeight().Padding(0.f, 12.f, 0.f, 16.f)[Tabs]
                    + SVerticalBox::Slot().FillHeight(1.f)
                    [
                        SNew(SHorizontalBox)
                        + SHorizontalBox::Slot().AutoWidth()
                        [
                            SNew(SBox).WidthOverride(420.f)[Panel(ListCard, FSlateColor(Hairline()), FMargin(16.f))]
                        ]
                        + SHorizontalBox::Slot().FillWidth(1.f).Padding(24.f, 0.f)
                        [
                            Panel(QuestPage(Self), FSlateColor(Teal().CopyWithNewOpacity(0.3f)), FMargin(24.f))
                        ]
                        + SHorizontalBox::Slot().AutoWidth()
                        [
                            SNew(SBox).WidthOverride(300.f)[Panel(LevelCard(Self), FSlateColor(Hairline()), FMargin(18.f))]
                        ]
                    ]
                ])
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
