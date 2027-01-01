#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "NexusInventoryComponent.generated.h"

class ANexusStorageContainer;
class SWidget;
class ULocalPlayer;
class UNexusItemDefinition;

/** Mirrors economy-system.md's RarityComponent tiers; renders as a slot-border colour/glow (inventory-loot-bank-system.md §8.1). */
UENUM(BlueprintType)
enum class ENexusItemRarity : uint8
{
    Common,
    Uncommon,
    Rare,
    Epic,
    Legendary,
    /** Hand-authored, fixed kit, account-bound on pickup — never rolled (nexus_equipment's ItemRarityTier::Relic). */
    Relic,
};

/** One slot of a 6x5 bag or bank page grid (inventory-loot-bank-system.md §8.1, §9). */
USTRUCT(BlueprintType)
struct NEXUSCORE_API FNexusInventorySlot
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inventory")
    bool bOccupied = false;

    /** What is in the slot. May be null for display-only slots (preview data); such a slot can't be dropped. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inventory")
    TObjectPtr<UNexusItemDefinition> Item;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inventory")
    FText ItemName;

    /** 1 for anything non-stackable (weapons/armor/relics always are, per §2.1). */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inventory")
    int32 StackCount = 1;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inventory")
    ENexusItemRarity Rarity = ENexusItemRarity::Common;

    /** Rounds in this weapon's magazine; it stays with the weapon wherever it goes (bag, bank, floor). 0 for everything else. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inventory")
    int32 LoadedRounds = 0;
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
 * World items: AddItem is the pickup path (ANexusWorldItem), DropFromBag
 * puts a bag stack back on the floor in front of the player, and
 * OpenStorage shows a storage container (ANexusStorageContainer) in the
 * bank's place. The bag and bank are kept in UNexusItemStoreSubsystem
 * between levels, so travelling through a portal keeps them.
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

    /**
     * Puts Count of Item in the bag: onto matching partial stacks first, then
     * empty slots. Returns how many did not fit (0 = all of it), and shows a
     * pickup notice either way. LoadedRounds is what a weapon's magazine holds.
     */
    UFUNCTION(BlueprintCallable, Category = "Inventory")
    int32 AddItem(UNexusItemDefinition* Item, int32 Count = 1, int32 LoadedRounds = 0);

    /** How many of Item the bag holds, over every stack. */
    UFUNCTION(BlueprintPure, Category = "Inventory")
    int32 CountInBag(const UNexusItemDefinition* Item) const;

    /** Takes up to Count of Item out of the bag, smallest stacks first. Returns how many it took. */
    UFUNCTION(BlueprintCallable, Category = "Inventory")
    int32 TakeFromBag(const UNexusItemDefinition* Item, int32 Count);

    /** Puts a weapon slot in the first empty bag slot as it is. False (and Slot untouched) when the bag is full. */
    bool StoreInBag(FNexusInventorySlot& Slot);

    /** Tosses Count of Item onto the floor in front of the player, with a notice. */
    bool DropInFront(UNexusItemDefinition* Item, int32 Count, int32 LoadedRounds);

    /** Drops Count (all, if <= 0) of a bag slot on the floor in front of the player. */
    UFUNCTION(BlueprintCallable, Category = "Inventory")
    bool DropFromBag(int32 BagSlotIndex, int32 Count = 0);

    /** Opens the panel with Container's slots in place of the bank. */
    void OpenStorage(ANexusStorageContainer* Container);

    /** The storage container shown, or null when the bank is. */
    ANexusStorageContainer* GetOpenStorage() const { return OpenStorageActor.Get(); }

    /** The slots of whatever is beside the bag: the open container's, or the current bank page's. */
    TArray<FNexusInventorySlot>* GetSideSlots();

    /** The selected slot, if any. */
    const FNexusInventorySlot* GetSelectedSlot() const;

    /** Sends the selected slot across: bag to the container or bank, or back into the bag. */
    void QuickMoveSelected();

    /** Shows a short line in the item feed (bottom right), e.g. "+1 M1911 Pistol". */
    void PushNotice(const FText& Text, const FLinearColor& Colour);

    UFUNCTION(BlueprintPure, Category = "Inventory")
    FLinearColor GetRarityColor(ENexusItemRarity Rarity) const;

    /** The one rarity palette every panel shares (bag slots, loadout, item inspection, confirm dialogs). */
    static FLinearColor RarityColorOf(ENexusItemRarity Rarity);

    /** "Legendary", "Relic", ... */
    static FText RarityName(ENexusItemRarity Rarity);

    UFUNCTION(BlueprintPure, Category = "Inventory")
    bool IsHUDVisible() const { return bOpen && IsLocalPlayerPawn(); }

    /** The click-to-select / click-to-destination move flow's pending selection (§8.5's controller-parity pattern). */
    enum class ESelSource : uint8
    {
        None,
        Bag,
        Bank,
        Storage
    };

    /** A slot in the grid was clicked: select it, or if something is already selected, move it here. Plain C++ API for the panel's own widget code, not Blueprint. */
    void HandleSlotClicked(ESelSource Source, int32 Page, int32 Index);

    ESelSource SelSource = ESelSource::None;
    int32 SelIndex = INDEX_NONE;
    int32 SelBankPage = INDEX_NONE;

    virtual void TickComponent(float DeltaTime, ELevelTick TickType,
                               FActorComponentTickFunction* ThisTickFunction) override;

    struct FNotice
    {
        FText Text;
        FLinearColor Colour;
        double Time = 0.0;
    };
    TArray<FNotice> Notices;

protected:
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
    bool IsLocalPlayerPawn() const;
    /** True if there is a free slot in an unlocked bank page, filling OutPage/OutSlot. */
    bool FindFreeBankSlot(int32& OutPage, int32& OutSlot) const;
    int32 FindFreeBagSlot() const;
    void SwapSlots(TArray<FNexusInventorySlot>& A, int32 IndexA, TArray<FNexusInventorySlot>& B, int32 IndexB);
    /** Moves A[IndexA] onto B[IndexB]: merges matching stacks as far as they go, otherwise swaps. */
    void MoveSlot(TArray<FNexusInventorySlot>& A, int32 IndexA, TArray<FNexusInventorySlot>& B, int32 IndexB);
    TArray<FNexusInventorySlot>* SlotsOf(ESelSource Source, int32 Page);
    void ClearSelection();
    void BuildNoticeFeed(class UGameViewportClient* Viewport, ULocalPlayer* Player);

    /** The selected item in full, with everything that can be done with it. */
    TSharedRef<SWidget> BuildItemCard();

    /** The card under the grids: the weapon in hand or on the hip, with unequip and drop. */
    TSharedRef<SWidget> BuildEquippedPanel();

    /** Takes the bag and bank from the session store (once, as soon as the owner is the local player). */
    void LoadFromStore();
    bool bLoadedFromStore = false;

    TWeakObjectPtr<ANexusStorageContainer> OpenStorageActor;
    TSharedPtr<SWidget> NoticeWidget;

    bool bOpen = false;

    TSharedPtr<SWidget> Widget;
    TWeakObjectPtr<ULocalPlayer> WidgetPlayer;
};
