#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "NexusSkillTreeComponent.generated.h"

class SWidget;
class ULocalPlayer;

/** The four universal (not realm-specific) trees, skills-progression-system.md §3. */
UENUM(BlueprintType)
enum class ENexusSkillTree : uint8
{
    Combat,
    Traversal,
    CraftingEngineering,
    TradeInfluence,
};

/** One SkillNodeDef (§2): tier is visual depth/gating layer, prerequisites a DAG edge list by NodeId. */
USTRUCT(BlueprintType)
struct NEXUSCORE_API FNexusSkillNode
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "SkillTree")
    FName NodeId;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "SkillTree")
    FText DisplayName;

    /** Row in the tree layout. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "SkillTree")
    int32 Tier = 0;

    /** Column within its tier, for layout only. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "SkillTree")
    int32 Column = 0;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "SkillTree")
    TArray<FName> Prerequisites;

    /** -1: no level gate (None in the doc's Option<u32>). */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "SkillTree")
    int32 MinLevel = -1;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "SkillTree")
    int32 SkillPointCost = 1;

    /** -1: not purchasable with currency (None in the doc's Option<u64>). */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "SkillTree")
    int64 ShardCost = -1;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "SkillTree")
    bool bUnlocked = false;
};

/**
 * UNexusSkillTreeComponent
 *
 * The skill tree panel: four trees (Combat / Traversal / Crafting &
 * Engineering / Trade & Influence), each a DAG of FNexusSkillNode laid
 * out by Tier/Column with connector lines drawn between a node and its
 * prerequisites, greyed/affordable/unlocked exactly as
 * skills-progression-system.md §4 describes: "UE5 computes *visual*
 * lock state client-side from the pushed data purely for responsive
 * UI, but the actual unlock always round-trips through the real
 * check." RequestUnlockNode here is that responsive-UI pass only — a
 * local stand-in for request_unlock_node until nexus_progression is
 * client-wired, after which the same client-side check still runs for
 * instant feedback but the server call is what actually commits it.
 *
 * Respec (§5) refunds skill points only, never Shards already spent,
 * and is blocked here while an unlocked node still depends on the one
 * being respecced — the doc leaves the cascade-vs-block choice open;
 * this picks "block" as the simpler, always-safe option.
 */
UCLASS(ClassGroup = (Nexus), meta = (BlueprintSpawnableComponent))
class NEXUSCORE_API UNexusSkillTreeComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    UNexusSkillTreeComponent();

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "SkillTree")
    ENexusSkillTree ActiveTree = ENexusSkillTree::Combat;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "SkillTree")
    TArray<FNexusSkillNode> CombatNodes;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "SkillTree")
    TArray<FNexusSkillNode> TraversalNodes;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "SkillTree")
    TArray<FNexusSkillNode> CraftingEngineeringNodes;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "SkillTree")
    TArray<FNexusSkillNode> TradeInfluenceNodes;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "SkillTree")
    int32 SkillPointsTotal = 0;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "SkillTree")
    int32 SkillPointsSpent = 0;

    /** A local mirror of the wallet (HUD's ShardsBalance) so a currency-gated node's visual affordability can account for it. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "SkillTree")
    int64 ShardsAvailable = 0;

    UFUNCTION(BlueprintCallable, Category = "SkillTree")
    void OpenPanel();

    UFUNCTION(BlueprintCallable, Category = "SkillTree")
    void ClosePanel();

    UFUNCTION(BlueprintCallable, Category = "SkillTree")
    void TogglePanel();

    UFUNCTION(BlueprintPure, Category = "SkillTree")
    bool IsOpen() const { return bOpen; }

    UFUNCTION(BlueprintPure, Category = "SkillTree")
    int32 GetSkillPointsAvailable() const { return SkillPointsTotal - SkillPointsSpent; }

    /** The array for ActiveTree — the one both the layout and every lookup below reads. */
    TArray<FNexusSkillNode>& ActiveNodes();
    const TArray<FNexusSkillNode>& ActiveNodes() const;

    UFUNCTION(BlueprintPure, Category = "SkillTree")
    bool ArePrerequisitesMet(FName NodeId) const;

    /** Prereqs met, level met (caller passes the player's level, since progression isn't this component's data), points and Shards available. */
    UFUNCTION(BlueprintPure, Category = "SkillTree")
    bool IsNodeAffordable(FName NodeId, int32 PlayerLevel) const;

    UFUNCTION(BlueprintCallable, Category = "SkillTree")
    void RequestUnlockNode(FName NodeId, int32 PlayerLevel);

    /** Blocked while any other unlocked node still lists NodeId as a prerequisite (§5's "block" choice). */
    UFUNCTION(BlueprintCallable, Category = "SkillTree")
    void RequestRespecNode(FName NodeId);

    virtual void TickComponent(float DeltaTime, ELevelTick TickType,
                               FActorComponentTickFunction* ThisTickFunction) override;

protected:
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
    bool IsLocalPlayerPawn() const;
    const FNexusSkillNode* FindNode(FName NodeId) const;
    FNexusSkillNode* FindNodeMutable(FName NodeId);

    bool bOpen = false;

    TSharedPtr<SWidget> Widget;
    TWeakObjectPtr<ULocalPlayer> WidgetPlayer;
};
