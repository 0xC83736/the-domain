#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "NexusLevelXPComponent.generated.h"

class SWidget;
class ULocalPlayer;

/**
 * UNexusLevelXPComponent
 *
 * The Level & XP HUD element. Put it on the player's pawn alongside
 * UNexusHUDComponent; only a locally controlled player shows it. It draws:
 *  - a persistent level ring and XP sliver docked right of the health bar;
 *  - an XP-gain toast stack when GrantXP is called;
 *  - a level-up celebration banner when a level threshold is crossed;
 *  - a milestone bonus-point callout (GrantMilestoneBonusPoint).
 *
 * Local UI state only — nexus_progression isn't wired to the UE5 client
 * yet (see the Master Build Reference's "critical-path unlock" list).
 * GrantXP/GrantMilestoneBonusPoint are the seam a real network push
 * will call through once that wiring lands; nothing here computes
 * legality or rates, matching the project's server-authoritative,
 * client-thin rule.
 */
UCLASS(ClassGroup = (Nexus), meta = (BlueprintSpawnableComponent))
class NEXUSCORE_API UNexusLevelXPComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    UNexusLevelXPComponent();

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LevelXP")
    int32 Level = 1;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LevelXP")
    int32 CurrentXP = 0;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "LevelXP")
    int32 XPForNextLevel = 1000;

    /** How long an XP-gain toast and the level-up celebration each stay on screen, in seconds. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "LevelXP")
    float ToastSeconds = 2.5f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "LevelXP")
    float LevelUpCelebrationSeconds = 3.f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "LevelXP")
    float MilestoneCelebrationSeconds = 3.f;

    /** At most this many toasts stack at once; older ones are pushed off. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "LevelXP")
    int32 MaxToasts = 3;

    /**
     * Adds Amount XP and queues a toast naming Source (e.g. "Quest Complete").
     * If the grant crosses one or more level thresholds, loops SetLevel-style
     * bookkeeping so a big grant can span several levels, and queues the
     * level-up celebration for the last level reached. Each level adds a
     * Skill Point to the pawn's UNexusSkillTreeComponent.
     */
    UFUNCTION(BlueprintCallable, Category = "LevelXP")
    void GrantXP(int32 Amount, const FText& Source);

    /** Adds a milestone's bonus skill point — its own callout, distinct from an ordinary level-up. */
    UFUNCTION(BlueprintCallable, Category = "LevelXP")
    void GrantMilestoneBonusPoint(const FText& Reason);

    UFUNCTION(BlueprintPure, Category = "LevelXP")
    float GetProgress01() const;

    UFUNCTION(BlueprintPure, Category = "LevelXP")
    bool IsHUDVisible() const;

    virtual void TickComponent(float DeltaTime, ELevelTick TickType,
                               FActorComponentTickFunction* ThisTickFunction) override;

protected:
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
    bool IsLocalPlayerPawn() const;
    void AddSkillPoints(int32 Points);

    struct FNexusXPToast
    {
        FText Text;
        FText Source;
        float Remaining = 0.f;
    };
    TArray<FNexusXPToast> Toasts;

    float LevelUpRemaining = 0.f;
    FText LevelUpText;
    float MilestoneRemaining = 0.f;
    FText MilestoneText;

    TSharedPtr<SWidget> Widget;
    TWeakObjectPtr<ULocalPlayer> WidgetPlayer;
};
