#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "NexusPartyPanelComponent.generated.h"

class SWidget;
class ULocalPlayer;

/** The party's loot rule, shown as a short label under the member list. */
UENUM(BlueprintType)
enum class ENexusLootRule : uint8
{
    FreeForAll,
    RoundRobin,
    LeaderDecides,
};

/** One row of the party panel. */
USTRUCT(BlueprintType)
struct NEXUSCORE_API FNexusPartyMember
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Party")
    FText DisplayName;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Party", meta = (ClampMin = "0", ClampMax = "1"))
    float Health01 = 1.f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Party")
    bool bLeader = false;

    /** This client's own player — always listed first, with its row picked out from the rest. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Party")
    bool bLocalPlayer = false;
};

/**
 * UNexusPartyPanelComponent
 *
 * The compact in-world party-frame overlay, top-left (below the location
 * readout): up to six members with HP bars, a leader star, and a
 * loot-rule label. Hidden while Members is empty — solo play shows no
 * frame at all, matching the Party/Guild/Social board.
 *
 * Local UI state only — nexus_social's party half has no UE5 client
 * wiring yet; SetMembers/LootRule are the seam a real party-state push
 * will call through. The panel is drawn as six fixed rows (the design's
 * max party size) so the widget tree never needs rebuilding as members
 * join or leave; each row just collapses when Members runs short of it.
 */
UCLASS(ClassGroup = (Nexus), meta = (BlueprintSpawnableComponent))
class NEXUSCORE_API UNexusPartyPanelComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    UNexusPartyPanelComponent();

    /** At most six are drawn; further entries are ignored. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Party")
    TArray<FNexusPartyMember> Members;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Party")
    ENexusLootRule LootRule = ENexusLootRule::RoundRobin;

    UFUNCTION(BlueprintCallable, Category = "Party")
    void SetMembers(const TArray<FNexusPartyMember>& InMembers) { Members = InMembers; }

    UFUNCTION(BlueprintPure, Category = "Party")
    FText GetLootRuleText() const;

    UFUNCTION(BlueprintPure, Category = "Party")
    bool IsHUDVisible() const;

    virtual void TickComponent(float DeltaTime, ELevelTick TickType,
                               FActorComponentTickFunction* ThisTickFunction) override;

protected:
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
    bool IsLocalPlayerPawn() const;

    TSharedPtr<SWidget> Widget;
    TWeakObjectPtr<ULocalPlayer> WidgetPlayer;
};
