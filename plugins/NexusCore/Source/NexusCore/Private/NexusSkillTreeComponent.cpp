#include "NexusSkillTreeComponent.h"

#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "NexusHUDComponent.h"
#include "NexusLevelXPComponent.h"
#include "NexusUIWidgets.h"
#include "Widgets/Layout/SSpacer.h"
#include "Widgets/SCanvas.h"

#define LOCTEXT_NAMESPACE "NexusHUD"

namespace
{
using namespace NexusUI;
using FSelf = TWeakObjectPtr<UNexusSkillTreeComponent>;
using FGetNode = TFunction<const FNexusSkillNode*()>;

// The board's layout, in its own pixels.
constexpr float TopBarHeight = 72.f;
constexpr float RailWidth = 112.f;
constexpr float SidebarWidth = 308.f;
constexpr float TreeWidth = 1020.f;
constexpr float TierOneY = 536.f;
constexpr float TierStep = 200.f;
constexpr float NodeWidth = 180.f;
constexpr float NodeHeight = 132.f;
constexpr int32 MaxNodes = 32; // per tree

/** Centre of a node's ring on the tree canvas. */
FVector2D NodeCentre(const FNexusSkillNode& Node)
{
    return FVector2D(108.f + Node.Column * 200.f, TierOneY - (Node.Tier - 1) * TierStep);
}

float RingSize(const FNexusSkillNode& Node) { return Node.bCapstone ? 72.f : 64.f; }

/** What a node is bought with: Skill Points behind a level, Shards alone, or both. */
enum class EGate : uint8
{
    Level,
    Shards,
    Hybrid,
};

EGate GateOf(const FNexusSkillNode& Node)
{
    return Node.ShardCost < 0 ? EGate::Level : Node.SkillPointCost > 0 ? EGate::Hybrid : EGate::Shards;
}

FLinearColor GateColor(EGate Gate) { return Gate == EGate::Level ? Cyan() : Gate == EGate::Shards ? Gold() : Violet(); }

struct FNodeColors
{
    FLinearColor Ring = FLinearColor::Transparent;
    FLinearColor Name = FLinearColor::Transparent;
    FLinearColor Status = FLinearColor::Transparent;
};

/** Per the board: teal once unlocked, its gate's colour when it can be bought, that colour dimmed when it can't. */
FNodeColors ColorsOf(const FNexusSkillNode& Node, bool bBuyable)
{
    auto Make = [](const TCHAR* Ring, const TCHAR* Name, const TCHAR* Status) { return FNodeColors{Hex(Ring), Hex(Name), Hex(Status)}; };
    if (Node.bUnlocked)
    {
        return Make(TEXT("2dd4bf"), TEXT("9ae6db"), TEXT("5b6676"));
    }
    switch (GateOf(Node))
    {
    case EGate::Shards:
        return bBuyable ? Make(TEXT("fbbf24"), TEXT("fde68a"), TEXT("c7a04a")) : Make(TEXT("5c4a1c"), TEXT("caa355"), TEXT("a9893f"));
    case EGate::Hybrid:
        return bBuyable ? Make(TEXT("a78bfa"), TEXT("c4b5fd"), TEXT("9684b3")) : Make(TEXT("4b3f66"), TEXT("b7a9d6"), TEXT("8878ad"));
    default:
        return bBuyable ? Make(TEXT("22d3ee"), TEXT("a5f3fc"), TEXT("4bb8c9")) : Make(TEXT("343b46"), TEXT("7a8494"), TEXT("ef8a8a"));
    }
}

FText CostText(const FNexusSkillNode& Node)
{
    switch (GateOf(Node))
    {
    case EGate::Shards:
        return FText::Format(LOCTEXT("CostShards", "{0} Shards"), Node.ShardCost);
    case EGate::Hybrid:
        return FText::Format(LOCTEXT("CostBoth", "{0} SP · {1} Shards"), Node.SkillPointCost, Node.ShardCost);
    default:
        return FText::Format(LOCTEXT("CostPoints", "{0} SP"), Node.SkillPointCost);
    }
}

FText TreeName(ENexusSkillTree Tree)
{
    switch (Tree)
    {
    case ENexusSkillTree::Traversal:
        return LOCTEXT("TreeTraversal", "Traversal");
    case ENexusSkillTree::CraftingEngineering:
        return LOCTEXT("TreeCrafting", "Crafting");
    case ENexusSkillTree::TradeInfluence:
        return LOCTEXT("TreeTrade", "Trade");
    default:
        return LOCTEXT("TreeCombat", "Combat");
    }
}

bool IsBuyable(const UNexusSkillTreeComponent* Self, const FNexusSkillNode* Node)
{
    return Self && Node && Self->IsNodeAffordable(Node->NodeId, Self->GetPlayerLevel());
}

/** The square-cornered lines from each node down to its prerequisites; the nodes themselves are buttons on top. */
class SNexusSkillConnectors : public SLeafWidget
{
public:
    SLATE_BEGIN_ARGS(SNexusSkillConnectors) {}
    SLATE_END_ARGS()

    void Construct(const FArguments&, FSelf InSelf) { Self = InSelf; }

    virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D::ZeroVector; }

    virtual int32 OnPaint(const FPaintArgs&, const FGeometry& Geometry, const FSlateRect&, FSlateWindowElementList& Out, int32 Layer,
                          const FWidgetStyle&, bool) const override
    {
        if (!Self.IsValid())
        {
            return Layer;
        }
        const TArray<FNexusSkillNode>& Nodes = Self->ActiveNodes();
        for (const FNexusSkillNode& Node : Nodes)
        {
            // Starts under the node's two lines of text.
            const FVector2D Top = NodeCentre(Node) + FVector2D(0.0, RingSize(Node) * 0.5 + 50.0);
            for (const FName& PrereqId : Node.Prerequisites)
            {
                const FNexusSkillNode* Prereq = Nodes.FindByPredicate([&](const FNexusSkillNode& N) { return N.NodeId == PrereqId; });
                if (!Prereq)
                {
                    continue;
                }
                const FVector2D Bottom = NodeCentre(*Prereq) - FVector2D(0.0, RingSize(*Prereq) * 0.5 + 6.0);
                const double Bend = (Top.Y + Bottom.Y) * 0.5;
                const bool bLit = Prereq->bUnlocked;
                const TArray<FVector2D> Points = {Top, FVector2D(Top.X, Bend), FVector2D(Bottom.X, Bend), Bottom};
                FSlateDrawElement::MakeLines(Out, bLit ? Layer + 1 : Layer, Geometry.ToPaintGeometry(), Points, ESlateDrawEffect::None,
                                             bLit ? Teal().CopyWithNewOpacity(0.7f) : Hex(TEXT("2a3444")), true, 2.f);
            }
        }
        return Layer + 1;
    }

private:
    FSelf Self;
};

/** The symbol inside a node: a tick once unlocked, else what it is bought with (a lock while its level is out of reach). */
TSharedRef<SWidget> NodeIcon(FSelf Self, FGetNode Node, float Size, TAttribute<FSlateColor> Color)
{
    auto Which = [Self, Node]() -> int32 {
        const FNexusSkillNode* N = Node();
        if (!N || !Self.IsValid())
        {
            return INDEX_NONE;
        }
        const EGate Gate = GateOf(*N);
        return N->bUnlocked ? 0 : Gate == EGate::Shards ? 2 : Gate == EGate::Hybrid ? 3 : Self->GetPlayerLevel() < N->MinLevel ? 4 : 1;
    };
    static const TCHAR* const Names[] = {TEXT("check"), TEXT("sparkle"), TEXT("diamond"), TEXT("star"), TEXT("lock")};
    TSharedRef<SOverlay> Icons = SNew(SOverlay);
    for (int32 I = 0; I < UE_ARRAY_COUNT(Names); ++I)
    {
        Icons->AddSlot()
        [
            SNew(SBox).Visibility_Lambda([Which, I]() { return DrawnIf(Which() == I); })[Icon(Names[I], Size, Color)]
        ];
    }
    return Icons;
}

/** A node: ring, name and either its cost or what is missing. Clicking selects it for the detail card. */
TSharedRef<SWidget> NodeButton(FSelf Self, int32 Index)
{
    FGetNode Node = [Self, Index]() -> const FNexusSkillNode* {
        return Self.IsValid() && Self->ActiveNodes().IsValidIndex(Index) ? &Self->ActiveNodes()[Index] : nullptr;
    };
    auto Colors = [Self, Node]() {
        const FNexusSkillNode* N = Node();
        return N ? ColorsOf(*N, IsBuyable(Self.Get(), N)) : FNodeColors();
    };
    auto Locked = [Self, Node]() { return Node() && !Node()->bUnlocked && !IsBuyable(Self.Get(), Node()); };
    auto Ring = [Self, Node, Colors, Locked](bool bCapstone) -> TSharedRef<SWidget> {
        const float Size = bCapstone ? 72.f : 64.f;
        return SNew(SOverlay)
            .Visibility_Lambda([Node, bCapstone]() { return DrawnIf(Node() && Node()->bCapstone == bCapstone); })
            + SOverlay::Slot()
            [
                SNew(SBorder).BorderImage(Rounded(Size * 0.5f))
                .BorderBackgroundColor_Lambda([Colors]() { return FSlateColor(FMath::Lerp(Hex(TEXT("0f131a")), Colors().Ring, 0.1f)); })
            ]
            + SOverlay::Slot()
            [
                SNew(SRing).Size(Size).Thickness(2.5f)
                .Color_Lambda([Colors, Locked, bCapstone]() { return bCapstone ? Violet().CopyWithNewOpacity(Locked() ? 0.5f : 1.f) : Colors().Ring; })
                .Dashed_Lambda([bCapstone, Locked]() { return !bCapstone && Locked(); })
            ]
            + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
            [
                NodeIcon(Self, Node, bCapstone ? 26.f : 22.f,
                         TAttribute<FSlateColor>::CreateLambda([Colors, Locked, bCapstone]() { return FSlateColor(bCapstone ? Violet().CopyWithNewOpacity(Locked() ? 0.6f : 1.f) : Colors().Name); }))
            ];
    };
    return SNew(SButton)
        .IsFocusable(false) // Space/Enter (Jump) must not re-press the last-clicked button
        .ButtonStyle(FCoreStyle::Get(), "NoBorder")
        .ContentPadding(0.f)
        .HAlign(HAlign_Fill)
        .Visibility_Lambda([Node]() { return ShownIf(Node() != nullptr); })
        .OnClicked_Lambda([Self, Node]() {
            if (Self.IsValid() && Node())
            {
                Self->SelectNode(Node()->NodeId);
            }
            return FReply::Handled();
        })
        [
            SNew(SVerticalBox)
            + SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
            [
                // A halo marks the selected node.
                SNew(SBorder)
                .BorderImage(Rounded(40.f))
                .Padding(5.f)
                .BorderBackgroundColor_Lambda([Self, Node, Colors]() {
                    const bool bPicked = Self.IsValid() && Node() && Self->GetSelectedNode() == Node();
                    return FSlateColor(Colors().Name.CopyWithNewOpacity(bPicked ? 0.25f : 0.f));
                })
                [
                    SNew(SVerticalBox)
                    + SVerticalBox::Slot().AutoHeight()[Ring(false)]
                    + SVerticalBox::Slot().AutoHeight()[Ring(true)]
                ]
            ]
            + SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0.f, 3.f, 0.f, 0.f)
            [
                Txt(TAttribute<FText>::CreateLambda([Node]() { return Node() ? Node()->DisplayName : FText::GetEmpty(); }), 12.5f,
                    TAttribute<FSlateColor>::CreateLambda([Colors]() { return FSlateColor(Colors().Name); }), true)
            ]
            + SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0.f, 2.f, 0.f, 0.f)
            [
                Txt(TAttribute<FText>::CreateLambda([Self, Node]() {
                        const FNexusSkillNode* N = Node();
                        if (!N || !Self.IsValid())
                        {
                            return FText::GetEmpty();
                        }
                        const FText Reason = Self->GetLockReason(N->NodeId, Self->GetPlayerLevel());
                        return N->bUnlocked ? LOCTEXT("Unlocked", "Unlocked") : Reason.IsEmpty() ? CostText(*N) : Reason;
                    }),
                    10.f, TAttribute<FSlateColor>::CreateLambda([Colors]() { return FSlateColor(Colors().Status); }))
            ]
        ];
}

/** One of the left rail's four trees. */
TSharedRef<SWidget> TreeButton(FSelf Self, ENexusSkillTree Tree, const TCHAR* IconName)
{
    auto Active = [Self, Tree]() { return Self.IsValid() && Self->ActiveTree == Tree; };
    const TAttribute<FSlateColor> Color =
        TAttribute<FSlateColor>::CreateLambda([Active]() { return FSlateColor(Active() ? Hex(TEXT("a5f3fc")) : Dim()); });
    return SNew(SButton)
        .IsFocusable(false)
        .ButtonStyle(FCoreStyle::Get(), "NoBorder")
        .ContentPadding(0.f)
        .HAlign(HAlign_Fill)
        .VAlign(VAlign_Fill)
        .OnClicked_Lambda([Self, Tree]() {
            if (Self.IsValid())
            {
                Self->SetTree(Tree);
            }
            return FReply::Handled();
        })
        [
            SNew(SBox).HeightOverride(76.f)
            [
                Outlined(TAttribute<FSlateColor>::CreateLambda([Active]() { return FSlateColor(Active() ? Cyan().CopyWithNewOpacity(0.45f) : FLinearColor::Transparent); }),
                         TAttribute<FSlateColor>::CreateLambda([Active]() { return FSlateColor(Cyan().CopyWithNewOpacity(Active() ? 0.1f : 0.f)); }), 12.f, FMargin(4.f),
                    SNew(SBox).HAlign(HAlign_Center).VAlign(VAlign_Center)
                    [
                        SNew(SVerticalBox)
                        + SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)[Icon(IconName, 22.f, Color)]
                        + SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0.f, 6.f, 0.f, 0.f)[Txt(TreeName(Tree), 11.f, Color, true)]
                    ])
            ]
        ];
}

/** A line of the NODE KEY. */
TSharedRef<SWidget> KeyRow(FLinearColor Color, bool bDashed, FText Text)
{
    return SNew(SHorizontalBox)
        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[SNew(SRing).Size(16.f).Thickness(2.f).Color(Color).Dashed(bDashed)]
        + SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center).Padding(10.f, 0.f, 0.f, 0.f)[Txt(Text, 11.f, FSlateColor(Muted()))];
}

/** A line of the detail card, hidden when it doesn't apply to the node. */
TSharedRef<SWidget> DetailRow(FText Name, TAttribute<FText> Value, FLinearColor Color)
{
    return SNew(SHorizontalBox)
        .Visibility_Lambda([Value]() { return DrawnIf(!Value.Get().IsEmpty()); })
        + SHorizontalBox::Slot().FillWidth(1.f).Padding(0.f, 0.f, 0.f, 8.f)[Txt(Name, 11.5f, FSlateColor(Body()))]
        + SHorizontalBox::Slot().AutoWidth()[Txt(Value, 11.5f, FSlateColor(Color), true)];
}

FText KindText(const FNexusSkillNode& Node, ENexusSkillTree Tree)
{
    const FText Tier = Node.Tier <= 1 ? LOCTEXT("TierI", "Tier I") : Node.Tier == 2 ? LOCTEXT("TierII", "Tier II") : LOCTEXT("TierIII", "Tier III");
    const EGate Gate = GateOf(Node);
    const FText Gated = Gate == EGate::Level    ? LOCTEXT("GateLevel", "Level-gated")
                        : Gate == EGate::Shards ? LOCTEXT("GateShards", "Currency-gated")
                                                : LOCTEXT("GateHybrid", "Hybrid");
    return FText::Format(LOCTEXT("NodeKind", "{0} · {1} · {2}"), TreeName(Tree), Tier, Gated);
}

FText PrerequisiteNames(const FNexusSkillNode& Node, const TArray<FNexusSkillNode>& Nodes)
{
    TArray<FText> Names;
    for (const FNexusSkillNode& Other : Nodes)
    {
        if (Node.Prerequisites.Contains(Other.NodeId))
        {
            Names.Add(Other.DisplayName);
        }
    }
    return FText::Join(INVTEXT("\n"), Names);
}

/** The right column: the key, then the selected node and its unlock button. */
TSharedRef<SWidget> Sidebar(FSelf Self)
{
    FGetNode Node = [Self]() -> const FNexusSkillNode* { return Self.IsValid() ? Self->GetSelectedNode() : nullptr; };
    auto NodeText = [Node](TFunction<FText(const FNexusSkillNode&)> Make) {
        return TAttribute<FText>::CreateLambda([Node, Make]() { return Node() ? Make(*Node()) : FText::GetEmpty(); });
    };
    const TAttribute<FSlateColor> Accent = TAttribute<FSlateColor>::CreateLambda(
        [Node]() { return FSlateColor(!Node() ? Dim() : Node()->bUnlocked ? Teal() : GateColor(GateOf(*Node()))); });

    const TSharedRef<SWidget> Key =
        SNew(SVerticalBox)
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 12.f)[Txt(LOCTEXT("NodeKey", "NODE KEY"), 10.5f, FSlateColor(Body()), true)]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 9.f)[KeyRow(Teal(), false, LOCTEXT("KeyUnlocked", "Unlocked"))]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 9.f)[KeyRow(Cyan(), false, LOCTEXT("KeyLevel", "Level and Skill Points"))]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 9.f)[KeyRow(Gold(), false, LOCTEXT("KeyShards", "Bought with Shards"))]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 9.f)[KeyRow(Violet(), false, LOCTEXT("KeyHybrid", "Skill Points and Shards"))]
        + SVerticalBox::Slot().AutoHeight()[KeyRow(Dim(), true, LOCTEXT("KeyLocked", "Not available yet"))];

    const TSharedRef<SWidget> Title =
        SNew(SHorizontalBox)
        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
        [
            Outlined(FSlateColor(Hairline()), FSlateColor(FLinearColor::Transparent), 10.f, FMargin(10.f), NodeIcon(Self, Node, 20.f, Accent))
        ]
        + SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center).Padding(12.f, 0.f, 0.f, 0.f)
        [
            SNew(SVerticalBox)
            + SVerticalBox::Slot().AutoHeight()
            [
                Txt(NodeText([](const FNexusSkillNode& N) { return N.DisplayName; }), 15.f, FSlateColor(Ink()), true, true)
            ]
            + SVerticalBox::Slot().AutoHeight().Padding(0.f, 3.f, 0.f, 0.f)
            [
                Txt(NodeText([Self](const FNexusSkillNode& N) { return KindText(N, Self->ActiveTree); }), 10.5f, FSlateColor(Body()), false, true)
            ]
        ];

    const TSharedRef<SWidget> Unlock = Button(
        NodeText([Self](const FNexusSkillNode& N) {
            const FText Reason = Self->GetLockReason(N.NodeId, Self->GetPlayerLevel());
            return N.bUnlocked ? LOCTEXT("Unlocked", "Unlocked") : Reason.IsEmpty() ? LOCTEXT("Unlock", "Unlock") : Reason;
        }),
        Cyan(), FOnClicked::CreateLambda([Self, Node]() {
            if (Self.IsValid() && Node())
            {
                const FName Id = Node()->NodeId;
                Self->RequestUnlockNode(Id, Self->GetPlayerLevel());
            }
            return FReply::Handled();
        }),
        TAttribute<bool>::CreateLambda([Self, Node]() { return IsBuyable(Self.Get(), Node()); }), false, 9);

    const TSharedRef<SWidget> Detail =
        SNew(SVerticalBox)
        + SVerticalBox::Slot().AutoHeight()[Title]
        + SVerticalBox::Slot().AutoHeight()
        [
            SNew(SBox).Visibility_Lambda([Node]() { return DrawnIf(Node() && !Node()->Description.IsEmpty()); }).Padding(FMargin(0.f, 14.f, 0.f, 0.f))
            [
                Txt(NodeText([](const FNexusSkillNode& N) { return N.Description; }), 11.5f, FSlateColor(Muted()), false, true)
            ]
        ]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 16.f)[Rule()]
        + SVerticalBox::Slot().AutoHeight()[DetailRow(LOCTEXT("RowCost", "Cost"), NodeText([](const FNexusSkillNode& N) { return CostText(N); }), Ink())]
        + SVerticalBox::Slot().AutoHeight()
        [
            DetailRow(LOCTEXT("RowLevel", "Requires level"), NodeText([Self](const FNexusSkillNode& N) {
                return N.MinLevel < 0 ? FText::GetEmpty() : FText::Format(LOCTEXT("RowLevelV", "{0} (you are {1})"), N.MinLevel, Self->GetPlayerLevel());
            }), Ink())
        ]
        + SVerticalBox::Slot().AutoHeight()
        [
            DetailRow(LOCTEXT("RowNeeds", "Needs"), NodeText([Self](const FNexusSkillNode& N) { return PrerequisiteNames(N, Self->ActiveNodes()); }), Ink())
        ]
        + SVerticalBox::Slot().AutoHeight()
        [
            DetailRow(LOCTEXT("RowBalance", "Your Shards"), NodeText([Self](const FNexusSkillNode& N) {
                return N.ShardCost < 0 ? FText::GetEmpty() : FText::AsNumber(Self->ShardsAvailable);
            }), Hex(TEXT("fde68a")))
        ]
        + SVerticalBox::Slot().AutoHeight()
        [
            DetailRow(LOCTEXT("RowShort", "Short by"), NodeText([Self](const FNexusSkillNode& N) {
                return N.bUnlocked || N.ShardCost <= Self->ShardsAvailable ? FText::GetEmpty() : FText::AsNumber(N.ShardCost - Self->ShardsAvailable);
            }), Hex(TEXT("ef8a8a")))
        ]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 8.f, 0.f, 0.f)[Unlock];

    return SNew(SVerticalBox)
        + SVerticalBox::Slot().AutoHeight()[Panel(Key, FSlateColor(Hairline()), FMargin(16.f))]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 16.f, 0.f, 0.f)
        [
            SNew(SBox).Visibility_Lambda([Node]() { return ShownIf(Node() != nullptr); })[Panel(Detail, FSlateColor(Hairline()), FMargin(16.f))]
        ];
}

/** The strip along the top: who, their level and XP, the title, and what they can spend. */
TSharedRef<SWidget> TopBar(FSelf Self)
{
    const TSharedRef<SWidget> Who =
        SNew(SHorizontalBox)
        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
        [
            SNew(SBox).WidthOverride(40.f).HeightOverride(40.f)
            [
                SNew(SBorder).BorderImage(Rounded(20.f)).BorderBackgroundColor(Hex(TEXT("1d3a44"))).HAlign(HAlign_Center).VAlign(VAlign_Center).Padding(0.f)
                [
                    Txt(InfoText(Self, [](const FPlayerInfo& I) { return FText::FromString(I.Name.ToString().Left(1).ToUpper()); }), 16.f, FSlateColor(Hex(TEXT("a5f3fc"))), true)
                ]
            ]
        ]
        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(12.f, 0.f, 0.f, 0.f)
        [
            SNew(SVerticalBox)
            + SVerticalBox::Slot().AutoHeight()
            [
                SNew(SHorizontalBox)
                + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
                [
                    Txt(InfoText(Self, [](const FPlayerInfo& I) { return I.Name; }), 14.f, FSlateColor(Ink()), true)
                ]
                + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(8.f, 0.f, 0.f, 0.f)
                [
                    Chip(InfoText(Self, [](const FPlayerInfo& I) { return FText::Format(LOCTEXT("Lv", "LV {0}"), I.Level); }), FSlateColor(Gold()))
                ]
            ]
            + SVerticalBox::Slot().AutoHeight().Padding(0.f, 4.f, 0.f, 0.f)
            [
                SNew(SHorizontalBox)
                + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[SNew(SBar).Width(150.f).Height(5.f).Color(Gold()).Fraction(InfoProgress(Self))]
                + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(8.f, 0.f, 0.f, 0.f)
                [
                    Txt(InfoText(Self, [](const FPlayerInfo& I) { return FText::Format(LOCTEXT("XPOf", "{0} / {1} XP"), I.XP, I.XPForNext); }), 10.f, FSlateColor(Body()))
                ]
            ]
        ];

    // Gives the selected node's Skill Points back (Shards are not refunded).
    const TSharedRef<SWidget> Respec = Button(
        LOCTEXT("Respec", "Respec node"), Cyan(), FOnClicked::CreateLambda([Self]() {
            if (const FNexusSkillNode* Node = Self.IsValid() ? Self->GetSelectedNode() : nullptr)
            {
                const FName Id = Node->NodeId;
                Self->RequestRespecNode(Id);
            }
            return FReply::Handled();
        }),
        TAttribute<bool>::CreateLambda([Self]() {
            const FNexusSkillNode* Node = Self.IsValid() ? Self->GetSelectedNode() : nullptr;
            return Node && Self->CanRespecNode(Node->NodeId);
        }),
        true, 9);

    const TSharedRef<SWidget> Spend =
        SNew(SHorizontalBox)
        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
        [
            IconPill(TEXT("sparkle"), InfoText(Self, [](const FPlayerInfo& I) { return FText::Format(LOCTEXT("CostPoints", "{0} SP"), I.SkillPoints); }), Violet(), Hex(TEXT("c4b5fd")))
        ]
        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(10.f, 0.f, 0.f, 0.f)
        [
            IconPill(TEXT("diamond"), InfoText(Self, [](const FPlayerInfo& I) { return FText::Format(LOCTEXT("CostShards", "{0} Shards"), I.Shards); }), Gold(), Hex(TEXT("fde68a")))
        ]
        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(10.f, 0.f, 0.f, 0.f)[Respec];

    return SNew(SOverlay)
        + SOverlay::Slot()
        [
            SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).BorderBackgroundColor(Hex(TEXT("0c0f15"), 0.9f))
        ]
        + SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Center).Padding(24.f, 0.f)[Who]
        + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)[Txt(LOCTEXT("SkillTreeTitle", "SKILL TREE"), 18.f, FSlateColor(Ink()), true)]
        + SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Center).Padding(24.f, 0.f)[Spend]
        + SOverlay::Slot().VAlign(VAlign_Bottom)[Rule()];
}

/** The middle: tier names, connectors and nodes, or a note for a tree without any. */
TSharedRef<SWidget> TreeCanvas(FSelf Self)
{
    TSharedRef<SCanvas> Canvas = SNew(SCanvas);
    for (int32 I = 0; I < MaxNodes; ++I) // a fixed cap of nodes per tree, same fixed-slot trick as the party panel
    {
        Canvas->AddSlot()
            .Position(TAttribute<FVector2D>::CreateLambda([Self, I]() {
                if (!Self.IsValid() || !Self->ActiveNodes().IsValidIndex(I))
                {
                    return FVector2D::ZeroVector;
                }
                const FNexusSkillNode& Node = Self->ActiveNodes()[I];
                return NodeCentre(Node) - FVector2D(NodeWidth * 0.5, RingSize(Node) * 0.5 + 5.0);
            }))
            .Size(FVector2D(NodeWidth, NodeHeight))
            [
                NodeButton(Self, I)
            ];
    }

    auto HasNodes = [Self]() { return Self.IsValid() && !Self->ActiveNodes().IsEmpty(); };
    TSharedRef<SOverlay> Tree =
        SNew(SOverlay)
        + SOverlay::Slot()[SNew(SNexusSkillConnectors, Self)]
        + SOverlay::Slot()[Canvas]
        + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
        [
            SNew(SVerticalBox)
            .Visibility_Lambda([HasNodes]() { return DrawnIf(!HasNodes()); })
            + SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
            [
                Txt(TAttribute<FText>::CreateLambda([Self]() {
                        return Self.IsValid() ? FText::Format(LOCTEXT("EmptyTree", "No {0} skills yet"), TreeName(Self->ActiveTree)) : FText::GetEmpty();
                    }), 15.f, FSlateColor(Muted()), true)
            ]
            + SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0.f, 6.f, 0.f, 0.f)
            [
                Txt(LOCTEXT("EmptyTreeBody", "Skill Points you earn are kept until this tree has skills to spend them on."), 11.5f, FSlateColor(Dim()))
            ]
        ];
    const FText TierNames[] = {LOCTEXT("TierCapsI", "TIER I"), LOCTEXT("TierCapsII", "TIER II"), LOCTEXT("TierCapsIII", "TIER III · CAPSTONE")};
    for (int32 I = 0; I < UE_ARRAY_COUNT(TierNames); ++I)
    {
        Tree->AddSlot().HAlign(HAlign_Left).VAlign(VAlign_Top).Padding(20.f, TierOneY - I * TierStep - 72.f, 0.f, 0.f)
        [
            SNew(SBox).Visibility_Lambda([HasNodes]() { return DrawnIf(HasNodes()); })[Txt(TierNames[I], 10.5f, FSlateColor(Hex(TEXT("4a5465"))), true)]
        ];
    }
    return Tree;
}

TSharedRef<SWidget> TreeRail(FSelf Self)
{
    auto Entry = [Self](ENexusSkillTree Which, const TCHAR* IconName) {
        return SNew(SBox).Padding(FMargin(12.f, 0.f, 12.f, 12.f))[TreeButton(Self, Which, IconName)];
    };
    return SNew(SVerticalBox)
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 24.f, 0.f, 0.f)[Entry(ENexusSkillTree::Combat, TEXT("combat"))]
        + SVerticalBox::Slot().AutoHeight()[Entry(ENexusSkillTree::Traversal, TEXT("traversal"))]
        + SVerticalBox::Slot().AutoHeight()[Entry(ENexusSkillTree::CraftingEngineering, TEXT("crafting"))]
        + SVerticalBox::Slot().AutoHeight()[Entry(ENexusSkillTree::TradeInfluence, TEXT("trade"))]
        + SVerticalBox::Slot().FillHeight(1.f)[SNew(SSpacer)]
        + SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0.f, 0.f, 0.f, 20.f)
        [
            Txt(LOCTEXT("SkillsClose", "K or Esc\nto close"), 10.f, FSlateColor(Dim()))
        ];
}
} // namespace

UNexusSkillTreeComponent::UNexusSkillTreeComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.TickGroup = TG_PostUpdateWork;

    // The Combat tree from the Skill Tree board. Nothing starts unlocked; the other trees have no design yet.
    auto Add = [this](const TCHAR* Id, FText Name, int32 Tier, float Column, int32 MinLevel, int32 Points, int64 Shards,
                      const TArray<FName>& Needs) -> FNexusSkillNode& {
        FNexusSkillNode& Node = CombatNodes.AddDefaulted_GetRef();
        Node.NodeId = Id;
        Node.DisplayName = Name;
        Node.Tier = Tier;
        Node.Column = Column;
        Node.MinLevel = MinLevel;
        Node.SkillPointCost = Points;
        Node.ShardCost = Shards;
        Node.Prerequisites = Needs;
        return Node;
    };
    Add(TEXT("BladeMastery"), LOCTEXT("BladeMastery", "Blade Mastery"), 1, 1.3f, 5, 1, -1, {});
    Add(TEXT("IronSkin"), LOCTEXT("IronSkin", "Iron Skin"), 1, 2.7f, 5, 1, -1, {});
    Add(TEXT("Quickdraw"), LOCTEXT("Quickdraw", "Quickdraw"), 1, 4.1f, -1, 0, 150, {});
    Add(TEXT("Riposte"), LOCTEXT("Riposte", "Riposte"), 2, 0.9f, 10, 1, -1, {TEXT("BladeMastery")});
    Add(TEXT("ExecutionersEdge"), LOCTEXT("ExecutionersEdge", "Executioner's Edge"), 2, 1.9f, 12, 2, -1, {TEXT("BladeMastery")});
    Add(TEXT("Juggernaut"), LOCTEXT("Juggernaut", "Juggernaut"), 2, 3.f, -1, 0, 400, {TEXT("IronSkin")}).Description =
        LOCTEXT("JuggernautBody", "Passive Trait — +15% knockback & stagger resistance while at full stamina.");
    Add(TEXT("TwinStrike"), LOCTEXT("TwinStrike", "Twin Strike"), 2, 4.1f, 14, 2, 250, {TEXT("Quickdraw")});
    Add(TEXT("WarlordsResolve"), LOCTEXT("WarlordsResolve", "Warlord's Resolve"), 3, 2.57f, 20, 3, 800,
        {TEXT("ExecutionersEdge"), TEXT("TwinStrike")}).bCapstone = true;
}

bool UNexusSkillTreeComponent::IsLocalPlayerPawn() const
{
    const APawn* Pawn = Cast<APawn>(GetOwner());
    return Pawn && Pawn->IsLocallyControlled() && Pawn->IsPlayerControlled();
}

void UNexusSkillTreeComponent::OpenPanel() { bOpen = true; }
void UNexusSkillTreeComponent::ClosePanel() { bOpen = false; }
void UNexusSkillTreeComponent::TogglePanel() { bOpen = !bOpen; }

TArray<FNexusSkillNode>& UNexusSkillTreeComponent::ActiveNodes()
{
    switch (ActiveTree)
    {
    case ENexusSkillTree::Traversal:
        return TraversalNodes;
    case ENexusSkillTree::CraftingEngineering:
        return CraftingEngineeringNodes;
    case ENexusSkillTree::TradeInfluence:
        return TradeInfluenceNodes;
    default:
        return CombatNodes;
    }
}

const TArray<FNexusSkillNode>& UNexusSkillTreeComponent::ActiveNodes() const
{
    return const_cast<UNexusSkillTreeComponent*>(this)->ActiveNodes();
}

const FNexusSkillNode* UNexusSkillTreeComponent::FindNode(FName NodeId) const
{
    return ActiveNodes().FindByPredicate([&](const FNexusSkillNode& N) { return N.NodeId == NodeId; });
}

FNexusSkillNode* UNexusSkillTreeComponent::FindNodeMutable(FName NodeId)
{
    return ActiveNodes().FindByPredicate([&](const FNexusSkillNode& N) { return N.NodeId == NodeId; });
}

int32 UNexusSkillTreeComponent::GetPlayerLevel() const
{
    const UNexusLevelXPComponent* Levels = GetOwner() ? GetOwner()->FindComponentByClass<UNexusLevelXPComponent>() : nullptr;
    return Levels ? Levels->Level : 1;
}

void UNexusSkillTreeComponent::SetTree(ENexusSkillTree Tree)
{
    ActiveTree = Tree;
    SelectedNode = NAME_None;
}

const FNexusSkillNode* UNexusSkillTreeComponent::GetSelectedNode() const
{
    if (const FNexusSkillNode* Node = FindNode(SelectedNode))
    {
        return Node;
    }
    return ActiveNodes().IsEmpty() ? nullptr : &ActiveNodes()[0];
}

void UNexusSkillTreeComponent::SyncShards()
{
    if (const UNexusHUDComponent* HUD = GetOwner() ? GetOwner()->FindComponentByClass<UNexusHUDComponent>() : nullptr)
    {
        ShardsAvailable = HUD->ShardsBalance;
    }
}

bool UNexusSkillTreeComponent::ArePrerequisitesMet(FName NodeId) const
{
    const FNexusSkillNode* Node = FindNode(NodeId);
    if (!Node)
    {
        return false;
    }
    for (const FName& PrereqId : Node->Prerequisites)
    {
        const FNexusSkillNode* Prereq = FindNode(PrereqId);
        if (!Prereq || !Prereq->bUnlocked)
        {
            return false;
        }
    }
    return true;
}

bool UNexusSkillTreeComponent::IsNodeAffordable(FName NodeId, int32 PlayerLevel) const
{
    const FNexusSkillNode* Node = FindNode(NodeId);
    return Node && !Node->bUnlocked && GetLockReason(NodeId, PlayerLevel).IsEmpty();
}

FText UNexusSkillTreeComponent::GetLockReason(FName NodeId, int32 PlayerLevel) const
{
    const FNexusSkillNode* Node = FindNode(NodeId);
    if (!Node || Node->bUnlocked)
    {
        return FText::GetEmpty();
    }
    if (Node->MinLevel >= 0 && PlayerLevel < Node->MinLevel)
    {
        return FText::Format(LOCTEXT("LockLevel", "Requires Level {0} · {1} SP"), Node->MinLevel, Node->SkillPointCost);
    }
    if (Node->ShardCost >= 0 && Node->ShardCost > ShardsAvailable)
    {
        return FText::Format(LOCTEXT("LockShards", "Need {0} Shards · have {1}"), Node->ShardCost, ShardsAvailable);
    }
    if (Node->SkillPointCost > GetSkillPointsAvailable())
    {
        return FText::Format(LOCTEXT("LockPoints", "Need {0} SP · have {1}"), Node->SkillPointCost, GetSkillPointsAvailable());
    }
    for (const FName& PrereqId : Node->Prerequisites)
    {
        const FNexusSkillNode* Prereq = FindNode(PrereqId);
        if (!Prereq || !Prereq->bUnlocked)
        {
            return FText::Format(LOCTEXT("LockPrereq", "Needs {0}"), Prereq ? Prereq->DisplayName : FText::FromName(PrereqId));
        }
    }
    return FText::GetEmpty();
}

void UNexusSkillTreeComponent::RequestUnlockNode(FName NodeId, int32 PlayerLevel)
{
    // Responsive-UI pass only (§4): mirrors request_unlock_node's own checks so the node lights up instantly,
    // but the real unlock still has to round-trip through nexus_progression once that's client-wired.
    SyncShards();
    if (!IsNodeAffordable(NodeId, PlayerLevel))
    {
        return;
    }
    FNexusSkillNode* Node = FindNodeMutable(NodeId);
    check(Node);
    Node->bUnlocked = true;
    SkillPointsSpent += Node->SkillPointCost;
    if (Node->ShardCost >= 0)
    {
        ShardsAvailable -= Node->ShardCost;
        if (UNexusHUDComponent* HUD = GetOwner() ? GetOwner()->FindComponentByClass<UNexusHUDComponent>() : nullptr)
        {
            HUD->ShardsBalance = ShardsAvailable;
        }
    }
}

bool UNexusSkillTreeComponent::CanRespecNode(FName NodeId) const
{
    const FNexusSkillNode* Node = FindNode(NodeId);
    // Blocked while any other unlocked node still depends on this one (§5's "block" choice over cascading).
    return Node && Node->bUnlocked &&
           !ActiveNodes().ContainsByPredicate([NodeId](const FNexusSkillNode& Other) { return Other.bUnlocked && Other.Prerequisites.Contains(NodeId); });
}

void UNexusSkillTreeComponent::RequestRespecNode(FName NodeId)
{
    if (!CanRespecNode(NodeId))
    {
        return;
    }
    FNexusSkillNode* Mutable = FindNodeMutable(NodeId);
    check(Mutable);
    Mutable->bUnlocked = false;
    SkillPointsSpent -= Mutable->SkillPointCost; // Shards already spent are NOT refunded — that cost was the sink (§5).
}

void UNexusSkillTreeComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
    Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
    SyncShards();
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
    Widget = SNew(SBox)
        .Visibility_Lambda([Self]() { return ShownIf(Self.IsValid() && Self->IsOpen() && Self->IsLocalPlayerPawn()); })
        [
            Screen(SNew(SBoardBackground).Glow(Cyan()),
                SNew(SVerticalBox)
                + SVerticalBox::Slot().AutoHeight()[SNew(SBox).HeightOverride(TopBarHeight)[TopBar(Self)]]
                + SVerticalBox::Slot().FillHeight(1.f)
                [
                    SNew(SHorizontalBox)
                    + SHorizontalBox::Slot().AutoWidth()
                    [
                        SNew(SBox).WidthOverride(RailWidth)
                        [
                            SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).BorderBackgroundColor(Hex(TEXT("0c0f15"), 0.6f)).Padding(0.f)
                            [
                                TreeRail(Self)
                            ]
                        ]
                    ]
                    + SHorizontalBox::Slot().FillWidth(1.f).HAlign(HAlign_Center)
                    [
                        SNew(SBox).WidthOverride(TreeWidth)[TreeCanvas(Self)]
                    ]
                    + SHorizontalBox::Slot().AutoWidth()
                    [
                        SNew(SBox).WidthOverride(SidebarWidth).Padding(FMargin(0.f, 24.f, 24.f, 24.f))[Sidebar(Self)]
                    ]
                ])
        ];

    WidgetPlayer = PC->GetLocalPlayer();
    Viewport->AddViewportWidgetForPlayer(PC->GetLocalPlayer(), Widget.ToSharedRef(), 10);
}

void UNexusSkillTreeComponent::EndPlay(const EEndPlayReason::Type Reason)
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
