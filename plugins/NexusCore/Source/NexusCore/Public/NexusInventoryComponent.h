#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "NexusInventoryComponent.generated.h"

class SWidget;
class ULocalPlayer;

/** Mirrors economy-system.md's RarityComponent tiers; renders as a slot-border colour/glow (inventory-loot-bank-system.md §8.1). */
UENUM(BlueprintType)
enum class ENexusItemRarity : uint8
{
    Common,
    Uncommon,
    Rare,
    Epic,
    Legendary,
};

/** One slot of a 6x5 bag or bank page grid (inventory-loot-bank-system.md §8.1, §9). */
USTRUCT(BlueprintType)
struct NEXUSCORE_API FNexusInventorySlot
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inventory")
    bool bOccupied = false;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inventory")
    FText ItemName;

    /** 1 for anything non-stackable (weapons/armor/relics always are, per §2.1). */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inventory")
    int32 StackCount = 1;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inventory")
    ENexusItemRarity Rarity = ENexusItemRarity::Common;
};

/** One bank page — the same 30-slot shape as the bag, so bag/bank/chest can share one grid widget (§9). */
USTRUCT(BlueprintType)
struct NEXUSCORE_API FNexusBankPage
{
    GENERATED_BODY()

    /** A locked page renders as a visibly locked tab, tappable to see its unlock cost (§9). */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inventory")
    bool bUnlocked = true;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inventory")
    TArray<FNexusInventorySlot> Slots;
};

/**
 * UNexusInventoryComponent
 *
 * The bag + bank window. A fixed 6x5 (30-slot) bag grid and paged bank
 * (each page the same 30-slot shape, §9), with click-to-select /
 * click-to-destination moves between any two slots — bag-bag, bank-bank
 * within a page, or bag-bank (a deposit/withdraw). That flow gives full
 * controller parity for free (§8.5); drag-and-drop, category-tab
 * filtering (§8.4) and the stat-comparison overlay (§8.3) are left for
 * a later pass. Hidden entirely while closed.
 *
 * Local UI state only — nexus_inventory's bag/bank containers are live
 * server-side (PR #69) and DepositToBank/WithdrawFromBank are encoded
 * (PR #76), but nothing here calls through the network yet;
 * RequestDeposit/RequestWithdraw are the seam a real push will replace.
 * The client never computes stack legality or capacity, per §4.2/§8 —
 * it only renders the last pushed snapshot and sends intents, so this
 * component's local moves are a stand-in for that snapshot/intent
 * round-trip, not a rules engine of its own.
 */
UCLASS(ClassGroup = (Nexus), meta = (BlueprintSpawnableComponent))
class NEXUSCORE_API UNexusInventoryComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    UNexusInventoryComponent();

    static constexpr int32 SlotsPerPage = 30; // a 6x5 grid (§8.1/§9)
    static constexpr int32 GridColumns = 6;

    /** The 30-slot bag grid. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inventory")
    TArray<FNexusInventorySlot> BagSlots;

    /** Bank pages; a player starts with some small number unlocked (2, giving a 60-slot starting bank, §9). */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inventory")
    TArray<FNexusBankPage> BankPages;

    /** Which bank page is shown — a pure client-side view change, never a server call (§9). */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inventory")
    int32 CurrentBankPage = 0;

    UFUNCTION(BlueprintCallable, Category = "Inventory")
    void OpenInventory();

    UFUNCTION(BlueprintCallable, Category = "Inventory")
    void CloseInventory();

    UFUNCTION(BlueprintCallable, Category = "Inventory")
    void ToggleInventory();

    UFUNCTION(BlueprintPure, Category = "Inventory")
    bool IsOpen() const { return bOpen; }

    /** Finds the first empty bank slot (unlocked pages only) and moves BagSlots[BagSlotIndex] into it. */
    UFUNCTION(BlueprintCallable, Category = "Inventory")
    void RequestDeposit(int32 BagSlotIndex);

    /** Finds the first empty bag slot and moves BankPages[BankPage].Slots[BankSlotIndex] into it. */
    UFUNCTION(BlueprintCallable, Category = "Inventory")
    void RequestWithdraw(int32 BankPage, int32 BankSlotIndex);

    UFUNCTION(BlueprintPure, Category = "Inventory")
    FLinearColor GetRarityColor(ENexusItemRarity Rarity) const;

    UFUNCTION(BlueprintPure, Category = "Inventory")
    bool IsHUDVisible() const { return bOpen && IsLocalPlayerPawn(); }

    /** The click-to-select / click-to-destination move flow's pending selection (§8.5's controller-parity pattern). */
    enum class ESelSource : uint8
    {
        None,
        Bag,
        Bank
    };

    /** A slot in the grid was clicked: select it, or if something is already selected, move it here. Plain C++ API for the panel's own widget code, not Blueprint. */
    void HandleSlotClicked(ESelSource Source, int32 Page, int32 Index);

    ESelSource SelSource = ESelSource::None;
    int32 SelIndex = INDEX_NONE;
    int32 SelBankPage = INDEX_NONE;

    virtual void TickComponent(float DeltaTime, ELevelTick TickType,
                               FActorComponentTickFunction* ThisTickFunction) override;

protected:
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
    bool IsLocalPlayerPawn() const;
    /** True if there is a free slot in an unlocked bank page, filling OutPage/OutSlot. */
    bool FindFreeBankSlot(int32& OutPage, int32& OutSlot) const;
    int32 FindFreeBagSlot() const;
    void SwapSlots(TArray<FNexusInventorySlot>& A, int32 IndexA, TArray<FNexusInventorySlot>& B, int32 IndexB);

    bool bOpen = false;

    TSharedPtr<SWidget> Widget;
    TWeakObjectPtr<ULocalPlayer> WidgetPlayer;
};
