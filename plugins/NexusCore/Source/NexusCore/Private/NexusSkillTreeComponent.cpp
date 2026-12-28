#include "NexusSkillTreeComponent.h"

#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Rendering/DrawElements.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SCanvas.h"
#include "Widgets/SLeafWidget.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "NexusHUD"

namespace
{
const FLinearColor HudText(0.9f, 0.94f, 1.f, 0.9f);
const FLinearColor HudShadow(0.f, 0.f, 0.f, 0.7f);
constexpr float CellW = 112.f;
constexpr float CellH = 92.f;
constexpr FVector2D NodeSize(92.f, 56.f);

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

FVector2D NodeTopLeft(int32 Tier, int32 Column)
{
    return FVector2D(24.f + Column * CellW, 20.f + Tier * CellH);
}

/** Draws a line from each node's top edge to every one of its prerequisites' bottom edge. Pure background decoration — the
 *  actual nodes are real SButtons layered on top at the same NodeTopLeft positions, so clicks work normally. */
class SNexusSkillConnectors : public SLeafWidget
{
public:
    SLATE_BEGIN_ARGS(SNexusSkillConnectors) {}
    SLATE_ATTRIBUTE(TArray<FNexusSkillNode>, Nodes)
    SLATE_ARGUMENT(FVector2D, CanvasSize)
    SLATE_END_ARGS()

    void Construct(const FArguments& Args)
    {
        Nodes = Args._Nodes;
        CanvasSize = Args._CanvasSize;
    }

    virtual FVector2D ComputeDesiredSize(float) const override { return CanvasSize; }

    virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& Geometry, const FSlateRect& Culling,
                          FSlateWindowElementList& Out, int32 Layer, const FWidgetStyle& Style,
                          bool bParentEnabled) const override
    {
        const TArray<FNexusSkillNode> NodeList = Nodes.Get();
        for (const FNexusSkillNode& Node : NodeList)
        {
            const FVector2D NodeTop = NodeTopLeft(Node.Tier, Node.Column) + FVector2D(NodeSize.X * 0.5f, 0.f);
            for (const FName& PrereqId : Node.Prerequisites)
            {
                const FNexusSkillNode* Prereq = NodeList.FindByPredicate([&](const FNexusSkillNode& N) { return N.NodeId == PrereqId; });
                if (!Prereq)
                {
                    continue;
                }
                const FVector2D PrereqBottom = NodeTopLeft(Prereq->Tier, Prereq->Column) + FVector2D(NodeSize.X * 0.5f, NodeSize.Y);
                const TArray<FVector2D> Points = {PrereqBottom, NodeTop};
                const FLinearColor Color = (Prereq->bUnlocked && Node.bUnlocked) ? FLinearColor(0.13f, 0.83f, 0.93f, 0.7f)
                                                                                 : FLinearColor(1.f, 1.f, 1.f, 0.18f);
                FSlateDrawElement::MakeLines(Out, Layer, Geometry.ToPaintGeometry(), Points, ESlateDrawEffect::None, Color, true, 2.f);
            }
        }
        return Layer;
    }

private:
    TAttribute<TArray<FNexusSkillNode>> Nodes;
    FVector2D CanvasSize;
};
} // namespace

UNexusSkillTreeComponent::UNexusSkillTreeComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.TickGroup = TG_PostUpdateWork;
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
    if (!Node || Node->bUnlocked || !ArePrerequisitesMet(NodeId))
    {
        return false;
    }
    if (Node->MinLevel >= 0 && PlayerLevel < Node->MinLevel)
    {
        return false;
    }
    if (Node->SkillPointCost > GetSkillPointsAvailable())
    {
        return false;
    }
    if (Node->ShardCost >= 0 && Node->ShardCost > ShardsAvailable)
    {
        return false;
    }
    return true;
}

void UNexusSkillTreeComponent::RequestUnlockNode(FName NodeId, int32 PlayerLevel)
{
    // Responsive-UI pass only (§4): mirrors request_unlock_node's own checks so the node lights up instantly,
    // but the real unlock still has to round-trip through nexus_progression once that's client-wired.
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
    }
}

void UNexusSkillTreeComponent::RequestRespecNode(FName NodeId)
{
    const FNexusSkillNode* Node = FindNode(NodeId);
    if (!Node || !Node->bUnlocked)
    {
        return;
    }
    // Blocked while any other unlocked node still depends on this one (§5's "block" choice over cascading).
    for (const FNexusSkillNode& Other : ActiveNodes())
    {
        if (Other.bUnlocked && Other.Prerequisites.Contains(NodeId))
        {
            return;
        }
    }
    FNexusSkillNode* Mutable = FindNodeMutable(NodeId);
    check(Mutable);
    Mutable->bUnlocked = false;
    SkillPointsSpent -= Mutable->SkillPointCost; // Shards already spent are NOT refunded — that cost was the sink (§5).
}

void UNexusSkillTreeComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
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

    TWeakObjectPtr<UNexusSkillTreeComponent> Self(this);
    const FVector2D CanvasSize(24.f + 6 * CellW, 20.f + 6 * CellH); // up to 6 columns/tiers fit on screen without scrolling

    TSharedRef<SCanvas> Canvas = SNew(SCanvas);
    for (int32 I = 0; I < 64; ++I) // a generous fixed cap of nodes per tree, same fixed-slot trick as the party panel
    {
        Canvas->AddSlot()
            .Position_Lambda([Self, I]() {
                const TArray<FNexusSkillNode>& Nodes = Self.IsValid() ? Self->ActiveNodes() : TArray<FNexusSkillNode>();
                return Nodes.IsValidIndex(I) ? FVector2D(NodeTopLeft(Nodes[I].Tier, Nodes[I].Column)) : FVector2D::ZeroVector;
            })
            .Size(FVector2D(NodeSize))
            [
                SNew(SButton)
                .Visibility_Lambda([Self, I]() {
                    return Self.IsValid() && Self->ActiveNodes().IsValidIndex(I) ? EVisibility::Visible : EVisibility::Collapsed;
                })
                .IsEnabled_Lambda([Self, I]() {
                    if (!Self.IsValid() || !Self->ActiveNodes().IsValidIndex(I))
                    {
                        return false;
                    }
                    const FNexusSkillNode& Node = Self->ActiveNodes()[I];
                    return !Node.bUnlocked && Self->ArePrerequisitesMet(Node.NodeId);
                })
                .ButtonStyle(FCoreStyle::Get(), "NoBorder")
                .OnClicked_Lambda([Self, I]() {
                    if (Self.IsValid() && Self->ActiveNodes().IsValidIndex(I))
                    {
                        // PlayerLevel isn't this component's own data; 999 here means "no level gate blocks the click" —
                        // a real caller (Blueprint, once progression is wired) should pass the player's actual level.
                        Self->RequestUnlockNode(Self->ActiveNodes()[I].NodeId, 999);
                    }
                    return FReply::Handled();
                })
                [
                    SNew(SBorder)
                    .BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
                    .BorderBackgroundColor_Lambda([Self, I]() {
                        if (!Self.IsValid() || !Self->ActiveNodes().IsValidIndex(I))
                        {
                            return FLinearColor::Transparent;
                        }
                        const FNexusSkillNode& Node = Self->ActiveNodes()[I];
                        if (Node.bUnlocked)
                        {
                            return FLinearColor(0.13f, 0.83f, 0.93f, 0.55f);
                        }
                        return Self->ArePrerequisitesMet(Node.NodeId) ? FLinearColor(1.f, 1.f, 1.f, 0.22f) : FLinearColor(1.f, 1.f, 1.f, 0.06f);
                    })
                    .Padding(1.5f)
                    [
                        SNew(SBorder)
                        .BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
                        .BorderBackgroundColor(FLinearColor(0.03f, 0.04f, 0.06f, 0.9f))
                        .Padding(FMargin(6.f, 4.f))
                        [
                            SNew(SVerticalBox)
                            + SVerticalBox::Slot().AutoHeight()
                            [
                                SNew(STextBlock)
                                .Text_Lambda([Self, I]() {
                                    return Self.IsValid() && Self->ActiveNodes().IsValidIndex(I) ? Self->ActiveNodes()[I].DisplayName : FText::GetEmpty();
                                })
                                .Font(FCoreStyle::GetDefaultFontStyle("Bold", 10))
                                .ColorAndOpacity(HudText)
                                .AutoWrapText(true)
                                .Justification(ETextJustify::Center)
                            ]
                            + SVerticalBox::Slot().AutoHeight().Padding(0.f, 2.f, 0.f, 0.f)
                            [
                                SNew(STextBlock)
                                .Text_Lambda([Self, I]() {
                                    if (!Self.IsValid() || !Self->ActiveNodes().IsValidIndex(I))
                                    {
                                        return FText::GetEmpty();
                                    }
                                    const FNexusSkillNode& Node = Self->ActiveNodes()[I];
                                    if (Node.bUnlocked)
                                    {
                                        return LOCTEXT("Unlocked", "Unlocked");
                                    }
                                    return Node.ShardCost >= 0
                                               ? FText::Format(LOCTEXT("CostBoth", "{0} pt  ·  {1} Shards"), Node.SkillPointCost, Node.ShardCost)
                                               : FText::Format(LOCTEXT("CostPoints", "{0} pt"), Node.SkillPointCost);
                                })
                                .Font(FCoreStyle::GetDefaultFontStyle("Regular", 9))
                                .ColorAndOpacity(HudText.CopyWithNewOpacity(0.7f))
                                .Justification(ETextJustify::Center)
                            ]
                        ]
                    ]
                ]
            ];
    }

    Widget = SNew(SOverlay)
        .Visibility_Lambda([Self]() {
            return Self.IsValid() && Self->IsOpen() && Self->IsLocalPlayerPawn() ? EVisibility::Visible : EVisibility::Collapsed;
        })
        + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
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
                        HudLabel([]() { return LOCTEXT("SkillTreeTitle", "SKILLS"); }, 16)
                    ]
                    + SHorizontalBox::Slot().AutoWidth().Padding(16.f, 0.f, 0.f, 0.f)
                    [
                        HudLabel(
                            [Self]() {
                                return Self.IsValid() ? FText::Format(LOCTEXT("PointsAvailable", "{0} points  ·  {1} Shards"),
                                                                      Self->GetSkillPointsAvailable(), Self->ShardsAvailable)
                                                      : FText::GetEmpty();
                            },
                            12)
                    ]
                ]
                + SVerticalBox::Slot().AutoHeight()
                [
                    SNew(SBox).WidthOverride(CanvasSize.X).HeightOverride(CanvasSize.Y)
                    [
                        SNew(SOverlay)
                        + SOverlay::Slot()
                        [
                            SNew(SNexusSkillConnectors)
                            .CanvasSize(CanvasSize)
                            .Nodes_Lambda([Self]() { return Self.IsValid() ? Self->ActiveNodes() : TArray<FNexusSkillNode>(); })
                        ]
                        + SOverlay::Slot()
                        [
                            Canvas
                        ]
                    ]
                ]
            ]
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
