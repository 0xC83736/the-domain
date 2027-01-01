#include "NexusInventoryComponent.h"

#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "GameFramework/Character.h"
#include "NexusItemDefinition.h"
#include "NexusItemStoreSubsystem.h"
#include "NexusStorageContainer.h"
#include "NexusUIWidgets.h"
#include "NexusWeaponComponent.h"
#include "NexusWorldItem.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SUniformGridPanel.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "NexusHUD"

namespace
{
using namespace NexusUI;

FLinearColor RarityColor(ENexusItemRarity Rarity)
{
    switch (Rarity)
    {
    case ENexusItemRarity::Uncommon:
        return Green();
    case ENexusItemRarity::Rare:
        return Hex(TEXT("38bdf8"));
    case ENexusItemRarity::Epic:
        return Violet();
    case ENexusItemRarity::Legendary:
        return Gold();
    case ENexusItemRarity::Relic:
        return Pink();
    default:
        return Muted();
    }
}

using ESelSource = UNexusInventoryComponent::ESelSource;
using FGetSlot = TFunction<const FNexusInventorySlot*()>;

/** Slot edge, in board pixels. */
constexpr float SlotEdge = 70.f;

/** The symbol for what an item is; none for a slot with no definition behind it. */
const TCHAR* KindIcon(const UNexusItemDefinition* Item)
{
    if (!Item)
    {
        return TEXT("diamond");
    }
    if (Item->Weapon.Style != ENexusWeaponStyle::None)
    {
        return Item->Weapon.Style == ENexusWeaponStyle::Melee ? TEXT("blade") : TEXT("pistol");
    }
    switch (Item->Kind)
    {
    case ENexusItemKind::Weapon:
        return TEXT("blade");
    case ENexusItemKind::Ammo:
        return TEXT("round");
    case ENexusItemKind::Material:
        return TEXT("crafting");
    case ENexusItemKind::Consumable:
        return TEXT("sparkle");
    default:
        return TEXT("diamond");
    }
}

TSharedRef<SWidget> ItemIcon(TFunction<const UNexusItemDefinition*()> Item, float Size, TAttribute<FSlateColor> Color)
{
    return SNew(SImage).Image_Lambda([Item, Size]() { return IconBrush(KindIcon(Item()), Size); }).ColorAndOpacity(Color);
}

/** One slot: a rounded cell edged in its item's rarity, with the item's symbol, name and count. The bank page is read
 *  live rather than captured, so turning the page doesn't leave the click handler pointing at the old one. */
TSharedRef<SWidget> SlotWidget(TWeakObjectPtr<UNexusInventoryComponent> Self, ESelSource Source, int32 Index, FGetSlot Get)
{
    auto LivePage = [Self, Source]() { return Source == ESelSource::Bank && Self.IsValid() ? Self->CurrentBankPage : 0; };
    auto Filled = [Get]() -> const FNexusInventorySlot* {
        const FNexusInventorySlot* Slot = Get();
        return Slot && Slot->bOccupied ? Slot : nullptr;
    };
    auto IsSelected = [Self, Source, Index, LivePage]() {
        return Self.IsValid() && Self->SelSource == Source && Self->SelIndex == Index && (Source != ESelSource::Bank || Self->SelBankPage == LivePage());
    };
    const TSharedRef<SButton> Btn =
        SNew(SButton)
        .IsFocusable(false) // Space/Enter (Jump) must not re-press the last-clicked button
        .ToolTipText_Lambda([Filled]() {
            // The full name and count, for names too long for the slot.
            const FNexusInventorySlot* Slot = Filled();
            return !Slot                  ? FText::GetEmpty()
                   : Slot->StackCount > 1 ? FText::Format(LOCTEXT("SlotTipStack", "{0}  x{1}"), Slot->ItemName, Slot->StackCount)
                                          : Slot->ItemName;
        })
        .ButtonStyle(FCoreStyle::Get(), "NoBorder")
        .ContentPadding(0.f)
        .HAlign(HAlign_Fill)
        .VAlign(VAlign_Fill)
        .OnClicked_Lambda([Self, Source, Index, LivePage]() {
            if (Self.IsValid())
            {
                Self->HandleSlotClicked(Source, LivePage(), Index);
            }
            return FReply::Handled();
        });
    TWeakPtr<SButton> Weak = Btn;
    Btn->SetContent(Outlined(
        TAttribute<FSlateColor>::CreateLambda([Filled, IsSelected, Weak]() {
            const FNexusInventorySlot* Slot = Filled();
            const TSharedPtr<SButton> B = Weak.Pin();
            const bool bHovered = B.IsValid() && B->IsHovered();
            return FSlateColor(IsSelected() ? Ink()
                               : Slot       ? RarityColor(Slot->Rarity).CopyWithNewOpacity(bHovered ? 1.f : 0.6f)
                                            : FLinearColor(1.f, 1.f, 1.f, bHovered ? 0.2f : 0.06f));
        }),
        TAttribute<FSlateColor>::CreateLambda([Filled]() {
            const FNexusInventorySlot* Slot = Filled();
            return FSlateColor(Slot ? RarityColor(Slot->Rarity).CopyWithNewOpacity(0.07f) : Hex(TEXT("090b10"), 0.5f));
        }),
        8.f, FMargin(3.f),
        SNew(SOverlay)
        + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Top).Padding(0.f, 9.f, 0.f, 0.f)
        [
            SNew(SBox).Visibility_Lambda([Filled]() { return DrawnIf(Filled() != nullptr); })
            [
                ItemIcon([Filled]() -> const UNexusItemDefinition* { return Filled() ? Filled()->Item : nullptr; }, 22.f,
                         TAttribute<FSlateColor>::CreateLambda([Filled]() { return FSlateColor(Filled() ? RarityColor(Filled()->Rarity) : Dim()); }))
            ]
        ]
        + SOverlay::Slot().HAlign(HAlign_Fill).VAlign(VAlign_Bottom).Padding(1.f, 0.f, 1.f, 4.f)
        [
            SNew(STextBlock)
            .Text_Lambda([Filled]() { return Filled() ? Filled()->ItemName : FText::GetEmpty(); })
            .Font(Px(9.f))
            .ColorAndOpacity(FSlateColor(Hex(TEXT("c3cad4"))))
            .Justification(ETextJustify::Center)
            .AutoWrapText(true)
        ]
        + SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Top).Padding(0.f, 1.f, 3.f, 0.f)
        [
            Txt(TAttribute<FText>::CreateLambda([Filled]() { return Filled() && Filled()->StackCount > 1 ? FText::AsNumber(Filled()->StackCount) : FText::GetEmpty(); }),
                10.f, FSlateColor(Ink()), true)
        ]));
    return SNew(SBox).WidthOverride(SlotEdge).HeightOverride(SlotEdge)[Btn];
}

/** "Damage ............ 32"; gone while Value has nothing to say. */
TSharedRef<SWidget> StatRow(const FText& Name, TAttribute<FText> Value)
{
    return SNew(SBox).Visibility_Lambda([Value]() { return DrawnIf(!Value.Get().IsEmpty()); }).Padding(FMargin(0.f, 0.f, 0.f, 9.f))
    [
        SNew(SHorizontalBox)
        + SHorizontalBox::Slot().FillWidth(1.f)[Txt(Name, 12.5f, FSlateColor(Body()))]
        + SHorizontalBox::Slot().AutoWidth()[Txt(Value, 12.5f, FSlateColor(Hex(TEXT("dce3eb"))), true)]
    ];
}
} // namespace

UNexusInventoryComponent::UNexusInventoryComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.TickGroup = TG_PostUpdateWork;
    BagSlots.SetNum(SlotsPerPage);

    FNexusBankPage PageA;
    PageA.Slots.SetNum(SlotsPerPage);
    FNexusBankPage PageB = PageA;
    BankPages = {PageA, PageB}; // 2 unlocked pages (60 slots) to start, §9
}

bool UNexusInventoryComponent::IsLocalPlayerPawn() const
{
    const APawn* Pawn = Cast<APawn>(GetOwner());
    return Pawn && Pawn->IsLocallyControlled() && Pawn->IsPlayerControlled();
}

void UNexusInventoryComponent::OpenInventory()
{
    bOpen = true;
}

void UNexusInventoryComponent::CloseInventory()
{
    bOpen = false;
    OpenStorageActor.Reset();
    ClearSelection();
}

void UNexusInventoryComponent::ToggleInventory()
{
    bOpen ? CloseInventory() : OpenInventory();
}

void UNexusInventoryComponent::OpenStorage(ANexusStorageContainer* Container)
{
    ClearSelection();
    OpenStorageActor = Container;
    bOpen = true;
}

void UNexusInventoryComponent::ClearSelection()
{
    SelSource = ESelSource::None;
    SelIndex = INDEX_NONE;
    SelBankPage = INDEX_NONE;
}

FLinearColor UNexusInventoryComponent::GetRarityColor(ENexusItemRarity Rarity) const
{
    return RarityColor(Rarity);
}

FLinearColor UNexusInventoryComponent::RarityColorOf(ENexusItemRarity Rarity)
{
    return RarityColor(Rarity);
}

FText UNexusInventoryComponent::RarityName(ENexusItemRarity Rarity)
{
    switch (Rarity)
    {
    case ENexusItemRarity::Uncommon:
        return LOCTEXT("RarityUncommon", "Uncommon");
    case ENexusItemRarity::Rare:
        return LOCTEXT("RarityRare", "Rare");
    case ENexusItemRarity::Epic:
        return LOCTEXT("RarityEpic", "Epic");
    case ENexusItemRarity::Legendary:
        return LOCTEXT("RarityLegendary", "Legendary");
    case ENexusItemRarity::Relic:
        return LOCTEXT("RarityRelic", "Relic");
    default:
        return LOCTEXT("RarityCommon", "Common");
    }
}

int32 UNexusInventoryComponent::FindFreeBagSlot() const
{
    for (int32 I = 0; I < BagSlots.Num(); ++I)
    {
        if (!BagSlots[I].bOccupied)
        {
            return I;
        }
    }
    return INDEX_NONE;
}

bool UNexusInventoryComponent::FindFreeBankSlot(int32& OutPage, int32& OutSlot) const
{
    for (int32 P = 0; P < BankPages.Num(); ++P)
    {
        if (!BankPages[P].bUnlocked)
        {
            continue;
        }
        for (int32 S = 0; S < BankPages[P].Slots.Num(); ++S)
        {
            if (!BankPages[P].Slots[S].bOccupied)
            {
                OutPage = P;
                OutSlot = S;
                return true;
            }
        }
    }
    return false;
}

void UNexusInventoryComponent::SwapSlots(TArray<FNexusInventorySlot>& A, int32 IndexA, TArray<FNexusInventorySlot>& B, int32 IndexB)
{
    if (A.IsValidIndex(IndexA) && B.IsValidIndex(IndexB))
    {
        Swap(A[IndexA], B[IndexB]);
    }
}

void UNexusInventoryComponent::RequestDeposit(int32 BagSlotIndex)
{
    if (!BagSlots.IsValidIndex(BagSlotIndex) || !BagSlots[BagSlotIndex].bOccupied)
    {
        return;
    }
    int32 Page, Slot;
    if (FindFreeBankSlot(Page, Slot))
    {
        SwapSlots(BagSlots, BagSlotIndex, BankPages[Page].Slots, Slot);
    }
}

void UNexusInventoryComponent::RequestWithdraw(int32 BankPage, int32 BankSlotIndex)
{
    if (!BankPages.IsValidIndex(BankPage) || !BankPages[BankPage].Slots.IsValidIndex(BankSlotIndex) ||
        !BankPages[BankPage].Slots[BankSlotIndex].bOccupied)
    {
        return;
    }
    const int32 FreeBag = FindFreeBagSlot();
    if (FreeBag != INDEX_NONE)
    {
        SwapSlots(BankPages[BankPage].Slots, BankSlotIndex, BagSlots, FreeBag);
    }
}

TArray<FNexusInventorySlot>* UNexusInventoryComponent::SlotsOf(ESelSource Source, int32 Page)
{
    switch (Source)
    {
    case ESelSource::Bag:
        return &BagSlots;
    case ESelSource::Bank:
        return BankPages.IsValidIndex(Page) ? &BankPages[Page].Slots : nullptr;
    case ESelSource::Storage:
        return OpenStorageActor.IsValid() ? OpenStorageActor->GetSlots() : nullptr;
    default:
        return nullptr;
    }
}

TArray<FNexusInventorySlot>* UNexusInventoryComponent::GetSideSlots()
{
    return OpenStorageActor.IsValid() ? SlotsOf(ESelSource::Storage, 0) : SlotsOf(ESelSource::Bank, CurrentBankPage);
}

const FNexusInventorySlot* UNexusInventoryComponent::GetSelectedSlot() const
{
    TArray<FNexusInventorySlot>* Slots = const_cast<UNexusInventoryComponent*>(this)->SlotsOf(SelSource, SelBankPage);
    return Slots && Slots->IsValidIndex(SelIndex) && (*Slots)[SelIndex].bOccupied ? &(*Slots)[SelIndex] : nullptr;
}

void UNexusInventoryComponent::MoveSlot(TArray<FNexusInventorySlot>& A, int32 IndexA, TArray<FNexusInventorySlot>& B, int32 IndexB)
{
    if (!A.IsValidIndex(IndexA) || !B.IsValidIndex(IndexB))
    {
        return;
    }
    FNexusInventorySlot& From = A[IndexA];
    FNexusInventorySlot& To = B[IndexB];
    if (From.bOccupied && To.bOccupied && From.Item && From.Item == To.Item && From.Item->StackLimit() > 1 &&
        To.StackCount < From.Item->StackLimit())
    {
        // Same stackable item: top the destination up and leave the rest behind.
        const int32 Moved = FMath::Min(From.StackCount, From.Item->StackLimit() - To.StackCount);
        To.StackCount += Moved;
        From.StackCount -= Moved;
        if (From.StackCount <= 0)
        {
            From = FNexusInventorySlot();
        }
        return;
    }
    Swap(From, To);
}

void UNexusInventoryComponent::HandleSlotClicked(ESelSource Source, int32 Page, int32 Index)
{
    if (SelSource == ESelSource::None)
    {
        // Only pick up a selection from an occupied slot; clicking an empty one with nothing selected does nothing.
        TArray<FNexusInventorySlot>* Slots = SlotsOf(Source, Page);
        if (Slots && Slots->IsValidIndex(Index) && (*Slots)[Index].bOccupied)
        {
            SelSource = Source;
            SelIndex = Index;
            SelBankPage = Page;
        }
        return;
    }

    // A selection is pending: clicking the same slot again just deselects it; any other slot performs the move.
    const bool bSameSlot = SelSource == Source && SelIndex == Index && (Source != ESelSource::Bank || SelBankPage == Page);
    if (!bSameSlot)
    {
        TArray<FNexusInventorySlot>* FromArray = SlotsOf(SelSource, SelBankPage);
        TArray<FNexusInventorySlot>* ToArray = SlotsOf(Source, Page);
        if (FromArray && ToArray)
        {
            MoveSlot(*FromArray, SelIndex, *ToArray, Index);
        }
    }
    ClearSelection();
}

void UNexusInventoryComponent::QuickMoveSelected()
{
    TArray<FNexusInventorySlot>* From = SlotsOf(SelSource, SelBankPage);
    TArray<FNexusInventorySlot>* To = SelSource == ESelSource::Bag ? GetSideSlots() : &BagSlots;
    if (!From || !To || !From->IsValidIndex(SelIndex) || !(*From)[SelIndex].bOccupied)
    {
        ClearSelection();
        return;
    }
    FNexusInventorySlot& Slot = (*From)[SelIndex];
    if (Slot.Item)
    {
        const int32 Left = UNexusItemStoreSubsystem::AddToSlots(*To, Slot.Item, Slot.StackCount, Slot.LoadedRounds);
        if (Left > 0)
        {
            Slot.StackCount = Left;
            PushNotice(LOCTEXT("NoRoom", "No room for all of it"), NexusUI::Red());
        }
        else
        {
            Slot = FNexusInventorySlot();
        }
    }
    else
    {
        // Display-only slot (no definition): move it whole into the first empty slot.
        const int32 Free = To->IndexOfByPredicate([](const FNexusInventorySlot& S) { return !S.bOccupied; });
        if (Free != INDEX_NONE)
        {
            Swap(Slot, (*To)[Free]);
        }
    }
    ClearSelection();
}

int32 UNexusInventoryComponent::AddItem(UNexusItemDefinition* Item, int32 Count, int32 LoadedRounds)
{
    if (!Item || Count <= 0)
    {
        return Count;
    }
    const int32 Left = UNexusItemStoreSubsystem::AddToSlots(BagSlots, Item, Count, LoadedRounds);
    const int32 Taken = Count - Left;
    if (Taken > 0)
    {
        PushNotice(FText::Format(LOCTEXT("Picked", "+{0}  {1}"), Taken, Item->DisplayName), RarityColor(Item->Rarity));
    }
    if (Left > 0)
    {
        PushNotice(LOCTEXT("BagFull", "Bag full"), NexusUI::Red());
    }
    return Left;
}

int32 UNexusInventoryComponent::CountInBag(const UNexusItemDefinition* Item) const
{
    int32 Total = 0;
    for (const FNexusInventorySlot& Slot : BagSlots)
    {
        Total += Item && Slot.bOccupied && Slot.Item == Item ? Slot.StackCount : 0;
    }
    return Total;
}

int32 UNexusInventoryComponent::TakeFromBag(const UNexusItemDefinition* Item, int32 Count)
{
    int32 Taken = 0;
    while (Item && Taken < Count)
    {
        int32 Smallest = INDEX_NONE;
        for (int32 I = 0; I < BagSlots.Num(); ++I)
        {
            if (BagSlots[I].bOccupied && BagSlots[I].Item == Item &&
                (Smallest == INDEX_NONE || BagSlots[I].StackCount < BagSlots[Smallest].StackCount))
            {
                Smallest = I;
            }
        }
        if (Smallest == INDEX_NONE)
        {
            break;
        }
        FNexusInventorySlot& Slot = BagSlots[Smallest];
        const int32 Now = FMath::Min(Count - Taken, Slot.StackCount);
        Taken += Now;
        Slot.StackCount -= Now;
        if (Slot.StackCount <= 0)
        {
            Slot = FNexusInventorySlot();
            if (SelSource == ESelSource::Bag && SelIndex == Smallest)
            {
                ClearSelection();
            }
        }
    }
    return Taken;
}

bool UNexusInventoryComponent::StoreInBag(FNexusInventorySlot& Slot)
{
    const int32 Free = FindFreeBagSlot();
    if (Free == INDEX_NONE)
    {
        return false;
    }
    Swap(BagSlots[Free], Slot);
    return true;
}

bool UNexusInventoryComponent::DropInFront(UNexusItemDefinition* Item, int32 Count, int32 LoadedRounds)
{
    const APawn* Pawn = Cast<APawn>(GetOwner());
    if (!Pawn || !Item)
    {
        return false;
    }
    // A little ahead of the player at waist height, tossed forward so it lands in view.
    const FRotator Yaw(0.f, Pawn->GetActorRotation().Yaw, 0.f);
    const FVector Forward = Yaw.Vector();
    const FVector Where = Pawn->GetActorLocation() + Forward * 70.f + FVector(0.f, 0.f, 10.f);
    const FVector Velocity = Forward * 180.f + FVector(0.f, 0.f, 120.f) + Pawn->GetVelocity() * 0.5f;
    if (!ANexusWorldItem::SpawnDropped(GetWorld(), Item, Count, FTransform(Yaw, Where), Velocity, LoadedRounds))
    {
        return false;
    }
    PushNotice(FText::Format(LOCTEXT("Dropped", "Dropped {0}  {1}"), Count, Item->DisplayName), NexusUI::Muted());
    return true;
}

bool UNexusInventoryComponent::DropFromBag(int32 BagSlotIndex, int32 Count)
{
    if (!BagSlots.IsValidIndex(BagSlotIndex) || !BagSlots[BagSlotIndex].bOccupied || !BagSlots[BagSlotIndex].Item)
    {
        return false;
    }
    FNexusInventorySlot& Slot = BagSlots[BagSlotIndex];
    const int32 Dropping = Count <= 0 ? Slot.StackCount : FMath::Min(Count, Slot.StackCount);
    if (!DropInFront(Slot.Item, Dropping, Slot.LoadedRounds))
    {
        return false;
    }
    Slot.StackCount -= Dropping;
    if (Slot.StackCount <= 0)
    {
        Slot = FNexusInventorySlot();
        if (SelSource == ESelSource::Bag && SelIndex == BagSlotIndex)
        {
            ClearSelection();
        }
    }
    return true;
}

void UNexusInventoryComponent::PushNotice(const FText& Text, const FLinearColor& Colour)
{
    if (!IsLocalPlayerPawn())
    {
        return;
    }
    Notices.Add({Text, Colour, FPlatformTime::Seconds()});
    if (Notices.Num() > 5)
    {
        Notices.RemoveAt(0);
    }
}

void UNexusInventoryComponent::BeginPlay()
{
    Super::BeginPlay();
    LoadFromStore();
}

void UNexusInventoryComponent::LoadFromStore()
{
    // A pawn can begin play before it is possessed (respawn), so TickComponent retries until it is.
    if (bLoadedFromStore || !IsLocalPlayerPawn())
    {
        return;
    }
    bLoadedFromStore = true;
    if (UNexusItemStoreSubsystem* Store = UNexusItemStoreSubsystem::Get(this))
    {
        if (Store->bHasPlayerInventory)
        {
            BagSlots = Store->Bag;
            BankPages = Store->Bank;
        }
        Store->RestoreDroppedItems(GetWorld());
    }
}

void UNexusInventoryComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
    Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
    LoadFromStore();

    const double Now = FPlatformTime::Seconds();
    Notices.RemoveAll([Now](const FNotice& N) { return Now - N.Time > 6.0; });

    // Walking away from an open container closes it.
    if (OpenStorageActor.IsValid() && GetOwner() &&
        FVector::Dist(OpenStorageActor->GetActorLocation(), GetOwner()->GetActorLocation()) > 450.f)
    {
        CloseInventory();
    }
    else if (bOpen && !OpenStorageActor.IsValid() && SelSource == ESelSource::Storage)
    {
        ClearSelection();
    }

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

    TWeakObjectPtr<UNexusInventoryComponent> Self(this);
    auto MakeGrid = [Self](ESelSource Source) {
        auto Grid = SNew(SUniformGridPanel).SlotPadding(FMargin(2.f));
        for (int32 I = 0; I < SlotsPerPage; ++I)
        {
            Grid->AddSlot(I % GridColumns, I / GridColumns)
            [
                SlotWidget(Self, Source, I, [Self, Source, I]() -> const FNexusInventorySlot* {
                    if (!Self.IsValid())
                    {
                        return nullptr;
                    }
                    TArray<FNexusInventorySlot>* Slots = Self->SlotsOf(Source, Source == ESelSource::Bank ? Self->CurrentBankPage : 0);
                    return Slots && Slots->IsValidIndex(I) ? &(*Slots)[I] : nullptr;
                })
            ];
        }
        return Grid;
    };
    auto Storage = [Self]() { return Self.IsValid() ? Self->GetOpenStorage() : nullptr; };
    auto Used = [](const TArray<FNexusInventorySlot>* Slots) {
        return Slots ? Slots->FilterByPredicate([](const FNexusInventorySlot& S) { return S.bOccupied; }).Num() : 0;
    };
    auto PageButton = [Self, Storage](const FText& Label, int32 Step) {
        return SNew(SBox).Visibility_Lambda([Storage]() { return ShownIf(!Storage()); })
        [
            Button(Label, Cyan(), FOnClicked::CreateLambda([Self, Step]() {
                if (Self.IsValid() && Self->BankPages.Num() > 0)
                {
                    Self->CurrentBankPage = (Self->CurrentBankPage + Step + Self->BankPages.Num()) % Self->BankPages.Num();
                }
                return FReply::Handled();
            }), true, true, 9)
        ];
    };
    // A framed grid under its name, how full it is, and Extra at the right.
    auto Section = [](TAttribute<FText> Name, TAttribute<FText> Count, TSharedRef<SWidget> Extra, TSharedRef<SWidget> Grid) {
        return Panel(SNew(SVerticalBox)
                     + SVerticalBox::Slot().AutoHeight().Padding(2.f, 0.f, 2.f, 12.f)
                     [
                         SNew(SBox).HeightOverride(34.f)
                         [
                             SNew(SHorizontalBox)
                             + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[Txt(Name, 15.f, FSlateColor(Ink()), true)]
                             + SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center).Padding(10.f, 2.f, 0.f, 0.f)[Txt(Count, 11.5f, FSlateColor(Dim()))]
                             + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[Extra]
                         ]
                     ]
                     + SVerticalBox::Slot().AutoHeight()[Grid],
                     FSlateColor(Hairline()), FMargin(16.f, 12.f, 16.f, 16.f));
    };

    const TSharedRef<SWidget> Bag = Section(
        LOCTEXT("Bag", "Bag"),
        TAttribute<FText>::CreateLambda([Self, Used]() {
            return Self.IsValid() ? FText::Format(LOCTEXT("BagUsed", "{0} / {1}"), Used(&Self->BagSlots), Self->BagSlots.Num()) : FText::GetEmpty();
        }),
        SNew(SBox), MakeGrid(ESelSource::Bag));

    const TSharedRef<SWidget> Side = Section(
        TAttribute<FText>::CreateLambda([Storage]() { return Storage() ? Storage()->GetTitle() : LOCTEXT("Bank", "Bank"); }),
        TAttribute<FText>::CreateLambda([Self, Storage, Used]() {
            if (!Self.IsValid())
            {
                return FText::GetEmpty();
            }
            TArray<FNexusInventorySlot>* Slots = Self->GetSideSlots();
            const int32 Total = Slots ? Slots->Num() : 0;
            return Storage() ? FText::Format(LOCTEXT("StorageUsed", "{0} / {1}"), Used(Slots), Total)
                             : FText::Format(LOCTEXT("BankPage", "{0} / {1}  ·  Page {2} of {3}"), Used(Slots), Total, Self->CurrentBankPage + 1, Self->BankPages.Num());
        }),
        SNew(SHorizontalBox)
        + SHorizontalBox::Slot().AutoWidth()[PageButton(LOCTEXT("PrevPage", "<"), -1)]
        + SHorizontalBox::Slot().AutoWidth().Padding(6.f, 0.f, 0.f, 0.f)[PageButton(LOCTEXT("NextPage", ">"), 1)],
        SNew(SOverlay)
        + SOverlay::Slot()[SNew(SBox).Visibility_Lambda([Storage]() { return ShownIf(!Storage()); })[MakeGrid(ESelSource::Bank)]]
        + SOverlay::Slot()[SNew(SBox).Visibility_Lambda([Storage]() { return ShownIf(Storage() != nullptr); })[MakeGrid(ESelSource::Storage)]]);

    const TSharedRef<SWidget> Header =
        SNew(SHorizontalBox)
        + SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
        [
            SNew(SVerticalBox)
            + SVerticalBox::Slot().AutoHeight()[Txt(LOCTEXT("InventoryCaps", "INVENTORY"), 11.f, FSlateColor(Dim()), true)]
            + SVerticalBox::Slot().AutoHeight().Padding(0.f, 2.f, 0.f, 0.f)
            [
                Txt(TAttribute<FText>::CreateLambda([Storage]() {
                        return Storage() ? FText::Format(LOCTEXT("BagAndStorage", "Bag & {0}"), Storage()->GetTitle()) : LOCTEXT("BagAndBank", "Bag & Bank");
                    }), 22.f, FSlateColor(Ink()), true)
            ]
        ]
        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
        [
            IconPill(TEXT("diamond"), InfoText(Self, [](const FPlayerInfo& I) { return FText::Format(LOCTEXT("WalletPill", "{0} Shards"), FText::AsNumber(I.Shards)); }), Gold(), Hex(TEXT("fde68a")))
        ];

    Widget = SNew(SOverlay)
        .Visibility_Lambda([Self]() { return ShownIf(Self.IsValid() && Self->IsOpen() && Self->IsLocalPlayerPawn()); })
        + SOverlay::Slot()
        [
            Screen(SNew(SBoardBackground).Glow(Gold()),
                SNew(SBox).HAlign(HAlign_Center).VAlign(VAlign_Center)
                [
                    SNew(SVerticalBox)
                    + SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 20.f)[Header]
                    + SVerticalBox::Slot().AutoHeight()
                    [
                        SNew(SHorizontalBox)
                        + SHorizontalBox::Slot().AutoWidth()
                        [
                            SNew(SVerticalBox)
                            + SVerticalBox::Slot().AutoHeight()
                            [
                                SNew(SHorizontalBox)
                                + SHorizontalBox::Slot().AutoWidth()[Bag]
                                + SHorizontalBox::Slot().AutoWidth().Padding(18.f, 0.f, 0.f, 0.f)[Side]
                            ]
                            + SVerticalBox::Slot().AutoHeight().Padding(0.f, 18.f, 0.f, 0.f)[BuildEquippedPanel()]
                        ]
                        + SHorizontalBox::Slot().AutoWidth().Padding(18.f, 0.f, 0.f, 0.f)
                        [
                            SNew(SBox).WidthOverride(330.f)[BuildItemCard()]
                        ]
                    ]
                    + SVerticalBox::Slot().AutoHeight().Padding(0.f, 16.f, 0.f, 0.f)
                    [
                        Txt(LOCTEXT("Help", "Click an item to select it, then click another slot to move it there · B or Esc to close"), 11.f, FSlateColor(Faint()))
                    ]
                ])
        ];

    WidgetPlayer = PC->GetLocalPlayer();
    Viewport->AddViewportWidgetForPlayer(PC->GetLocalPlayer(), Widget.ToSharedRef(), 10);
    BuildNoticeFeed(Viewport, PC->GetLocalPlayer());
}

TSharedRef<SWidget> UNexusInventoryComponent::BuildItemCard()
{
    TWeakObjectPtr<UNexusInventoryComponent> Self(this);
    auto Selected = [Self]() { return Self.IsValid() ? Self->GetSelectedSlot() : nullptr; };
    auto Item = [Selected]() -> const UNexusItemDefinition* { return Selected() ? Selected()->Item : nullptr; };
    auto InBag = [Self, Item]() { return Item() && Self->SelSource == ESelSource::Bag; };
    auto Rarity = [Selected]() { return Selected() ? RarityColor(Selected()->Rarity) : Dim(); };
    auto Action = [](TAttribute<bool> Shown, TSharedRef<SWidget> Button) {
        return SNew(SBox).Visibility_Lambda([Shown]() { return ShownIf(Shown.Get()); }).Padding(FMargin(0.f, 8.f, 0.f, 0.f))[Button];
    };
    // Only what the item really has; affixes, item levels and trading don't exist yet.
    auto Stat = [Item](TFunction<FText(const UNexusItemDefinition&)> Make) {
        return TAttribute<FText>::CreateLambda([Item, Make]() { return Item() ? Make(*Item()) : FText::GetEmpty(); });
    };

    const TSharedRef<SWidget> Details =
        SNew(SVerticalBox)
        + SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Left)
        [
            Chip(TAttribute<FText>::CreateLambda([Selected]() { return Selected() ? RarityName(Selected()->Rarity).ToUpper() : FText::GetEmpty(); }),
                 TAttribute<FSlateColor>::CreateLambda([Rarity]() { return FSlateColor(Rarity()); }))
        ]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 16.f, 0.f, 0.f)
        [
            SNew(SHorizontalBox)
            + SHorizontalBox::Slot().AutoWidth()
            [
                SNew(SBox).WidthOverride(64.f).HeightOverride(64.f)
                [
                    SNew(SBorder).BorderImage(Rounded(12.f)).HAlign(HAlign_Center).VAlign(VAlign_Center)
                    .BorderBackgroundColor_Lambda([Rarity]() { return FSlateColor(Rarity().CopyWithNewOpacity(0.12f)); })
                    [
                        ItemIcon(Item, 32.f, TAttribute<FSlateColor>::CreateLambda([Rarity]() { return FSlateColor(Rarity()); }))
                    ]
                ]
            ]
            + SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center).Padding(14.f, 0.f, 0.f, 0.f)
            [
                SNew(SVerticalBox)
                + SVerticalBox::Slot().AutoHeight()
                [
                    Txt(TAttribute<FText>::CreateLambda([Selected]() { return Selected() ? Selected()->ItemName : FText::GetEmpty(); }), 18.f,
                        TAttribute<FSlateColor>::CreateLambda([Rarity]() { return FSlateColor(Rarity()); }), true, true)
                ]
                + SVerticalBox::Slot().AutoHeight().Padding(0.f, 4.f, 0.f, 0.f)
                [
                    Txt(TAttribute<FText>::CreateLambda([Selected, Item]() {
                            const FText Kind = Item() ? UNexusItemDefinition::KindName(Item()->Kind) : FText::GetEmpty();
                            return Selected() && Selected()->StackCount > 1 ? FText::Format(LOCTEXT("SelStack", "{0} · x{1}"), Kind, Selected()->StackCount) : Kind;
                        }), 11.5f, FSlateColor(Body()))
                ]
            ]
        ]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 18.f)[Rule()]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 14.f)
        [
            Txt(Stat([](const UNexusItemDefinition& I) { return I.Description; }), 12.5f, FSlateColor(Hex(TEXT("aab3c0"))), false, true)
        ]
        + SVerticalBox::Slot().AutoHeight()
        [
            StatRow(LOCTEXT("Damage", "Damage"), Stat([](const UNexusItemDefinition& I) { return I.IsEquippable() ? FText::AsNumber(FMath::RoundToInt(I.Weapon.Damage)) : FText::GetEmpty(); }))
        ]
        + SVerticalBox::Slot().AutoHeight()
        [
            StatRow(LOCTEXT("Range", "Range"), Stat([](const UNexusItemDefinition& I) {
                FNumberFormattingOptions OneDigit;
                OneDigit.MaximumFractionalDigits = 1;
                return I.IsEquippable() ? FText::Format(LOCTEXT("Metres", "{0} m"), FText::AsNumber(I.Weapon.Range / 100.f, &OneDigit)) : FText::GetEmpty();
            }))
        ]
        + SVerticalBox::Slot().AutoHeight()
        [
            StatRow(LOCTEXT("Magazine", "Magazine"), TAttribute<FText>::CreateLambda([Selected, Item]() {
                return Item() && Item()->Weapon.MagazineSize > 0 ? FText::Format(LOCTEXT("LoadedOf", "{0} / {1}"), Selected()->LoadedRounds, Item()->Weapon.MagazineSize) : FText::GetEmpty();
            }))
        ]
        + SVerticalBox::Slot().AutoHeight()
        [
            StatRow(LOCTEXT("Takes", "Ammunition"), Stat([](const UNexusItemDefinition& I) { return I.Weapon.AmmoItem ? I.Weapon.AmmoItem->DisplayName : FText::GetEmpty(); }))
        ]
        + SVerticalBox::Slot().AutoHeight()
        [
            StatRow(LOCTEXT("InBag", "Rounds in bag"), Stat([Self](const UNexusItemDefinition& I) {
                return I.Weapon.AmmoItem && Self.IsValid() ? FText::AsNumber(Self->CountInBag(I.Weapon.AmmoItem)) : FText::GetEmpty();
            }))
        ]
        + SVerticalBox::Slot().FillHeight(1.f)
        + SVerticalBox::Slot().AutoHeight()
        [
            Action(TAttribute<bool>::CreateLambda([Self, Item, InBag]() { return InBag() && Item()->IsEquippable() && Self->GetOwner()->FindComponentByClass<UNexusWeaponComponent>(); }),
                   Button(LOCTEXT("Equip", "Equip"), Green(), FOnClicked::CreateLambda([Self]() {
                       UNexusWeaponComponent* Weapon = Self.IsValid() ? Self->GetOwner()->FindComponentByClass<UNexusWeaponComponent>() : nullptr;
                       if (Weapon && Self->SelSource == ESelSource::Bag)
                       {
                           Weapon->EquipFromBag(Self->SelIndex);
                           Self->ClearSelection();
                       }
                       return FReply::Handled();
                   }), true, false, 10))
        ]
        + SVerticalBox::Slot().AutoHeight()
        [
            Action(true, Button(TAttribute<FText>::CreateLambda([Self]() {
                                    return !Self.IsValid() || Self->SelSource != ESelSource::Bag ? LOCTEXT("ToBag", "Move to bag")
                                           : Self->GetOpenStorage()                              ? LOCTEXT("ToStorage", "Move to storage")
                                                                                                 : LOCTEXT("ToBank", "Move to bank");
                                }),
                                Cyan(), FOnClicked::CreateLambda([Self]() {
                                    if (Self.IsValid())
                                    {
                                        Self->QuickMoveSelected();
                                    }
                                    return FReply::Handled();
                                }), true, true, 10))
        ]
        + SVerticalBox::Slot().AutoHeight()
        [
            Action(TAttribute<bool>::CreateLambda([InBag, Selected]() { return InBag() && Selected()->StackCount > 1; }),
                   Button(LOCTEXT("DropOne", "Drop one"), Gold(), FOnClicked::CreateLambda([Self]() {
                       if (Self.IsValid())
                       {
                           Self->DropFromBag(Self->SelIndex, 1);
                       }
                       return FReply::Handled();
                   }), true, true, 10))
        ]
        + SVerticalBox::Slot().AutoHeight()
        [
            Action(TAttribute<bool>::CreateLambda(InBag),
                   Button(TAttribute<FText>::CreateLambda([Selected]() { return Selected() && Selected()->StackCount > 1 ? LOCTEXT("DropAll", "Drop all") : LOCTEXT("Drop", "Drop"); }),
                          Gold(), FOnClicked::CreateLambda([Self]() {
                       if (Self.IsValid())
                       {
                           Self->DropFromBag(Self->SelIndex, 0);
                       }
                       return FReply::Handled();
                   }), true, true, 10))
        ];

    return Panel(SNew(SOverlay)
                 + SOverlay::Slot()[SNew(SBox).Visibility_Lambda([Selected]() { return ShownIf(Selected() != nullptr); })[Details]]
                 + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
                 [
                     SNew(SBox).Visibility_Lambda([Selected]() { return DrawnIf(!Selected()); })
                     [
                         Txt(LOCTEXT("NothingSelected", "Select an item to inspect it"), 12.f, FSlateColor(Faint()))
                     ]
                 ],
                 TAttribute<FSlateColor>::CreateLambda([Selected, Rarity]() { return FSlateColor(Selected() ? Rarity() : Hairline()); }), FMargin(22.f));
}

TSharedRef<SWidget> UNexusInventoryComponent::BuildEquippedPanel()
{
    TWeakObjectPtr<UNexusWeaponComponent> Weapon(GetOwner()->FindComponentByClass<UNexusWeaponComponent>());
    if (!Weapon.IsValid())
    {
        return SNew(SBox);
    }
    auto Item = [Weapon]() -> const UNexusItemDefinition* { return Weapon.IsValid() ? Weapon->GetEquippedItem() : nullptr; };
    auto Colour = [Item]() { return Item() ? RarityColor(Item()->Rarity) : Dim(); };
    return Panel(
        SNew(SHorizontalBox)
        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
        [
            SNew(SBox).WidthOverride(48.f).HeightOverride(48.f)
            [
                SNew(SBorder).BorderImage(Rounded(10.f)).HAlign(HAlign_Center).VAlign(VAlign_Center)
                .BorderBackgroundColor_Lambda([Colour]() { return FSlateColor(Colour().CopyWithNewOpacity(0.12f)); })
                [
                    SNew(SBox).Visibility_Lambda([Item]() { return DrawnIf(Item() != nullptr); })
                    [
                        ItemIcon(Item, 24.f, TAttribute<FSlateColor>::CreateLambda([Colour]() { return FSlateColor(Colour()); }))
                    ]
                ]
            ]
        ]
        + SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center).Padding(14.f, 0.f)
        [
            SNew(SVerticalBox)
            + SVerticalBox::Slot().AutoHeight()[Txt(LOCTEXT("Equipped", "EQUIPPED"), 10.5f, FSlateColor(Dim()), true)]
            + SVerticalBox::Slot().AutoHeight().Padding(0.f, 2.f, 0.f, 0.f)
            [
                Txt(TAttribute<FText>::CreateLambda([Item]() { return Item() ? Item()->DisplayName : LOCTEXT("NoWeapon", "No weapon"); }), 15.f,
                    TAttribute<FSlateColor>::CreateLambda([Colour]() { return FSlateColor(Colour()); }), true)
            ]
        ]
        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 0.f, 20.f, 0.f)
        [
            Txt(TAttribute<FText>::CreateLambda([Weapon, Item]() {
                    return Item() && Item()->Weapon.MagazineSize > 0
                               ? FText::Format(LOCTEXT("EquippedLoaded", "{0} / {1} loaded  ·  {2} in bag"), Weapon->GetLoadedRounds(), Item()->Weapon.MagazineSize, Weapon->GetReserveRounds())
                               : FText::GetEmpty();
                }), 12.f, FSlateColor(Muted()))
        ]
        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
        [
            SNew(SHorizontalBox).Visibility_Lambda([Item]() { return ShownIf(Item() != nullptr); })
            + SHorizontalBox::Slot().AutoWidth()
            [
                Button(LOCTEXT("Unequip", "Unequip"), Cyan(), FOnClicked::CreateLambda([Weapon]() {
                    if (Weapon.IsValid())
                    {
                        Weapon->Unequip();
                    }
                    return FReply::Handled();
                }), true, true, 9)
            ]
            + SHorizontalBox::Slot().AutoWidth().Padding(8.f, 0.f, 0.f, 0.f)
            [
                Button(LOCTEXT("Drop", "Drop"), Gold(), FOnClicked::CreateLambda([Weapon]() {
                    if (Weapon.IsValid())
                    {
                        Weapon->DropEquipped();
                    }
                    return FReply::Handled();
                }), true, true, 9)
            ]
        ],
        FSlateColor(Hairline()), FMargin(18.f, 14.f));
}

void UNexusInventoryComponent::BuildNoticeFeed(UGameViewportClient* Viewport, ULocalPlayer* Player)
{
    TWeakObjectPtr<UNexusInventoryComponent> Self(this);
    auto Rows = SNew(SVerticalBox);
    constexpr int32 MaxRows = 5;
    for (int32 Row = 0; Row < MaxRows; ++Row)
    {
        // Row 0 is the oldest of the last MaxRows notices; newest at the bottom.
        auto Get = [Self, Row]() -> const FNotice* {
            if (!Self.IsValid())
            {
                return nullptr;
            }
            const int32 Index = Self->Notices.Num() - MaxRows + Row;
            return Self->Notices.IsValidIndex(Index) ? &Self->Notices[Index] : nullptr;
        };
        Rows->AddSlot().AutoHeight().HAlign(HAlign_Right).Padding(0.f, 2.f)
        [
            SNew(STextBlock)
            .Visibility_Lambda([Get]() { return Get() ? EVisibility::HitTestInvisible : EVisibility::Collapsed; })
            .Text_Lambda([Get]() { return Get() ? Get()->Text : FText::GetEmpty(); })
            .Font(NexusUI::Font(13, true))
            .ColorAndOpacity_Lambda([Get]() {
                const FNotice* N = Get();
                if (!N)
                {
                    return FSlateColor(FLinearColor::Transparent);
                }
                const float Age = float(FPlatformTime::Seconds() - N->Time);
                return FSlateColor(N->Colour.CopyWithNewOpacity(FMath::Clamp(6.f - Age, 0.f, 1.f)));
            })
            .ShadowOffset(FVector2D(1.f, 1.f))
            .ShadowColorAndOpacity(FLinearColor(0.f, 0.f, 0.f, 0.7f))
        ];
    }
    NoticeWidget = SNew(SOverlay).Visibility(EVisibility::HitTestInvisible)
        + SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Bottom).Padding(0.f, 0.f, 40.f, 140.f)
        [
            Rows
        ];
    Viewport->AddViewportWidgetForPlayer(Player, NoticeWidget.ToSharedRef(), 9);
}

void UNexusInventoryComponent::EndPlay(const EEndPlayReason::Type Reason)
{
    if (bLoadedFromStore)
    {
        if (UNexusItemStoreSubsystem* Store = UNexusItemStoreSubsystem::Get(this))
        {
            Store->Bag = BagSlots;
            Store->Bank = BankPages;
            Store->bHasPlayerInventory = true;
        }
    }
    UGameViewportClient* Viewport = GetWorld() ? GetWorld()->GetGameViewport() : nullptr;
    if (Widget.IsValid() && Viewport && WidgetPlayer.IsValid())
    {
        Viewport->RemoveViewportWidgetForPlayer(WidgetPlayer.Get(), Widget.ToSharedRef());
    }
    if (NoticeWidget.IsValid() && Viewport && WidgetPlayer.IsValid())
    {
        Viewport->RemoveViewportWidgetForPlayer(WidgetPlayer.Get(), NoticeWidget.ToSharedRef());
    }
    NoticeWidget.Reset();
    Widget.Reset();
    WidgetPlayer.Reset();
    Super::EndPlay(Reason);
}

#undef LOCTEXT_NAMESPACE
