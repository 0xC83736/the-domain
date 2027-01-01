#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "NexusQuestLogComponent.generated.h"

class SWidget;
class ULocalPlayer;

/** One objective within a quest — a simple counter, e.g. "Ore Collected 3 / 10" (quest-experience-leveling-system.md §3/§4). */
USTRUCT(BlueprintType)
struct NEXUSCORE_API FNexusQuestObjective
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Quest")
    FText Description;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Quest")
    int32 Progress = 0;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Quest")
    int32 Target = 1;
};

/** One entry in the quest journal. */
USTRUCT(BlueprintType)
struct NEXUSCORE_API FNexusQuestEntry
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Quest")
    FText Title;

    /** Who offers it — a named NPC or a generic board (quest doc's QuestGiverRef), shown under the title. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Quest")
    FText GiverName;

    /** Where it takes place, e.g. "Regolith"; shown as a tag on the row. Empty for a quest any realm offers. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Quest")
    FText RealmName;

    /** The journal page's paragraph. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Quest", meta = (MultiLine = true))
    FText Description;

    /** How often it can be done (QuestDef's RepeatRule), e.g. "Daily"; empty for a one-off. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Quest")
    FText RepeatLabel;

    /** What turning it in pays (QuestDef's RewardBundle); zero hides that reward. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Quest")
    int32 RewardXP = 0;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Quest")
    int64 RewardShards = 0;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Quest")
    TArray<FNexusQuestObjective> Objectives;

    /** Server pre-filtered: available to accept (prerequisites/level/Standing/realm-scope already checked server-side). */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Quest")
    bool bAvailable = false;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Quest")
    bool bAccepted = false;

    /** All objectives met; ready to (or already did) turn in. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Quest")
    bool bComplete = false;

    /** party_shareable on QuestDef (party-guild-social-system.md §4) — shown as a small party icon/label. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Quest")
    bool bPartyShareable = false;
};

/** Which tab of the journal is showing. */
UENUM(BlueprintType)
enum class ENexusQuestLogTab : uint8
{
    Available,
    Active,
    Completed,
};

/**
 * UNexusQuestLogComponent
 *
 * The quest journal, laid out like the Quest Journal board: a tabbed list
 * (Active / Available / Completed) of FNexusQuestEntry rows on the left, the
 * selected quest's story, objectives, rewards and Accept / Turn In button in
 * the middle, and the player's level on the right. The selected active quest
 * also drives the HUD's objective tracker (UNexusHUDComponent::ObjectiveText).
 * With no quests it says so rather than showing sample ones.
 *
 * Local UI state only — nexus_quests pushes the player's available
 * quest list, objective counters and a completed bitset, server
 * pre-filtered (the client never evaluates a prerequisite/level/
 * Standing gate itself); RequestAcceptQuest/RequestTurnIn are the seam
 * for request_accept_quest/request_turn_in once that wiring lands.
 * report_objective_progress is deliberately not client-callable at
 * all (quest-experience-leveling-system.md §3), so there is no
 * "set progress" entry point here on purpose.
 */
UCLASS(ClassGroup = (Nexus), meta = (BlueprintSpawnableComponent))
class NEXUSCORE_API UNexusQuestLogComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    UNexusQuestLogComponent();

    static constexpr int32 MaxRows = 20;
    static constexpr int32 MaxObjectivesPerQuest = 4;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Quest")
    TArray<FNexusQuestEntry> Quests;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Quest")
    ENexusQuestLogTab ActiveTab = ENexusQuestLogTab::Active;

    UFUNCTION(BlueprintCallable, Category = "Quest")
    void SetTab(ENexusQuestLogTab Tab) { ActiveTab = Tab; }

    UFUNCTION(BlueprintCallable, Category = "Quest")
    void SelectQuest(int32 QuestIndex) { SelectedQuest = QuestIndex; }

    /** The quest the journal's page shows: the one picked, else the tab's first; INDEX_NONE when the tab is empty. */
    UFUNCTION(BlueprintPure, Category = "Quest")
    int32 GetSelectedQuest() const;

    UFUNCTION(BlueprintPure, Category = "Quest")
    int32 CountInTab(ENexusQuestLogTab Tab) const;

    UFUNCTION(BlueprintCallable, Category = "Quest")
    void OpenJournal();

    UFUNCTION(BlueprintCallable, Category = "Quest")
    void CloseJournal();

    UFUNCTION(BlueprintCallable, Category = "Quest")
    void ToggleJournal();

    UFUNCTION(BlueprintPure, Category = "Quest")
    bool IsOpen() const { return bOpen; }

    UFUNCTION(BlueprintCallable, Category = "Quest")
    void RequestAcceptQuest(int32 QuestIndex);

    /** Only enabled client-side once every objective is at Target; mirrors request_turn_in's own server-side check. */
    UFUNCTION(BlueprintCallable, Category = "Quest")
    void RequestTurnIn(int32 QuestIndex);

    UFUNCTION(BlueprintPure, Category = "Quest")
    bool IsQuestTurnable(int32 QuestIndex) const;

    /** "Ore Collected 3/10 · Return to Depot 0/1" — joined the way GetHintsText joins hints. */
    UFUNCTION(BlueprintPure, Category = "Quest")
    FText GetObjectivesSummary(int32 QuestIndex) const;

    virtual void TickComponent(float DeltaTime, ELevelTick TickType,
                               FActorComponentTickFunction* ThisTickFunction) override;

protected:
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
    bool IsLocalPlayerPawn() const;

    /** Names the tracked quest on the HUD's objective line. */
    void UpdateTracker();

    bool bOpen = false;
    int32 SelectedQuest = INDEX_NONE;
    /** Whether the HUD's objective line is this journal's, to clear it when the quest ends. */
    bool bTracking = false;

    TSharedPtr<SWidget> Widget;
    TWeakObjectPtr<ULocalPlayer> WidgetPlayer;
};
