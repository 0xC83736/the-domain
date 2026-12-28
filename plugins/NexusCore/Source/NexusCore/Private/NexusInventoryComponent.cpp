#include "NexusInventoryComponent.h"

#include "Engine/GameViewportClient.h"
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
const FLinearColor HudText(0.9f, 0.94f, 1.f, 0.9f);
const FLinearColor HudShadow(0.f, 0.f, 0.f, 0.7f);

FLinearColor RarityColor(ENexusItemRarity Rarity)
{
    switch (Rarity)
    {
    case ENexusItemRarity::Uncommon:
        return FLinearColor(0.3f, 0.85f, 0.35f, 1.f);
    case ENexusItemRarity::Rare:
        return FLinearColor(0.3f, 0.55f, 0.95f, 1.f);
    case ENexusItemRarity::Epic:
        return FLinearColor(0.68f, 0.4f, 0.95f, 1.f);
    case ENexusItemRarity::Legendary:
        return FLinearColor(0.96f, 0.76f, 0.26f, 1.f);
    default:
        return FLinearColor(0.65f, 0.65f, 0.68f, 1.f);
    }
}

using ESelSource = UNexusInventoryComponent::ESelSource;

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

/** One slot button: a rarity-bordered box showing the stack count; empty slots are a plain dark cell. For a
 *  bank slot, the page is read live from Self->CurrentBankPage rather than captured, so switching the viewed
 *  page doesn't leave the selection check or click handler pointing at a stale page number. */
TSharedRef<SWidget> SlotWidget(TWeakObjectPtr<UNexusInventoryComponent> Self, ESelSource Source, int32 Index,
                               TFunction<const FNexusInventorySlot*()> Get)
{
    auto LivePage = [Self, Source]() { return Source == ESelSource::Bank && Self.IsValid() ? Self->CurrentBankPage : 0; };
    return SNew(SBox).WidthOverride(48.f).HeightOverride(48.f).Padding(2.f)
    [
        SNew(SButton)
        .ButtonStyle(FCoreStyle::Get(), "NoBorder")
        .ContentPadding(0.f)
        .OnClicked_Lambda([Self, Source, Index, LivePage]() {
            if (Self.IsValid())
            {
                Self->HandleSlotClicked(Source, LivePage(), Index);
            }
            return FReply::Handled();
        })
        [
            SNew(SBorder)
            .BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
            .BorderBackgroundColor_Lambda([Self, Source, Index, Get, LivePage]() {
                const FNexusInventorySlot* Slot = Get();
                const bool bIsSelected = Self.IsValid() && Self->SelSource == Source && Self->SelIndex == Index &&
                                         (Source != ESelSource::Bank || Self->SelBankPage == LivePage());
                if (bIsSelected)
                {
                    return FLinearColor(1.f, 1.f, 1.f, 0.9f);
                }
                return (Slot && Slot->bOccupied) ? RarityColor(Slot->Rarity).CopyWithNewOpacity(0.85f)
                                                 : FLinearColor(1.f, 1.f, 1.f, 0.12f);
            })
            .Padding(1.5f)
            [
                SNew(SBorder)
                .BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
                .BorderBackgroundColor(FLinearColor(0.03f, 0.04f, 0.06f, 0.88f))
                [
                    SNew(SOverlay)
                    + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center).Padding(2.f)
                    [
                        SNew(STextBlock)
                        .Text_Lambda([Get]() {
                            const FNexusInventorySlot* Slot = Get();
                            return Slot && Slot->bOccupied ? Slot->ItemName : FText::GetEmpty();
                        })
                        .Font(FCoreStyle::GetDefaultFontStyle("Regular", 8))
                        .ColorAndOpacity(HudText)
                        .Justification(ETextJustify::Center)
                        .AutoWrapText(true)
                    ]
                    + SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Bottom).Padding(3.f)
                    [
                        SNew(STextBlock)
                        .Text_Lambda([Get]() {
                            const FNexusInventorySlot* Slot = Get();
                            return Slot && Slot->bOccupied && Slot->StackCount > 1 ? FText::AsNumber(Slot->StackCount) : FText::GetEmpty();
                        })
                        .Font(FCoreStyle::GetDefaultFontStyle("Bold", 9))
                        .ColorAndOpacity(HudText)
                    ]
                ]
            ]
        ]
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
    SelSource = ESelSource::None;
    SelIndex = INDEX_NONE;
    SelBankPage = INDEX_NONE;
}

void UNexusInventoryComponent::ToggleInventory()
{
    bOpen ? CloseInventory() : OpenInventory();
}

FLinearColor UNexusInventoryComponent::GetRarityColor(ENexusItemRarity Rarity) const
{
    return RarityColor(Rarity);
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

void UNexusInventoryComponent::HandleSlotClicked(ESelSource Source, int32 Page, int32 Index)
{
    if (SelSource == ESelSource::None)
    {
        // Only pick up a selection from an occupied slot; clicking an empty one with nothing selected does nothing.
        const bool bOccupied = Source == ESelSource::Bag ? (BagSlots.IsValidIndex(Index) && BagSlots[Index].bOccupied)
                                                         : (BankPages.IsValidIndex(Page) && BankPages[Page].Slots.IsValidIndex(Index) &&
                                                            BankPages[Page].Slots[Index].bOccupied);
        if (bOccupied)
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
        TArray<FNexusInventorySlot>* FromArray = SelSource == ESelSource::Bag ? &BagSlots : (BankPages.IsValidIndex(SelBankPage) ? &BankPages[SelBankPage].Slots : nullptr);
        TArray<FNexusInventorySlot>* ToArray = Source == ESelSource::Bag ? &BagSlots : (BankPages.IsValidIndex(Page) ? &BankPages[Page].Slots : nullptr);
        if (FromArray && ToArray)
        {
            SwapSlots(*FromArray, SelIndex, *ToArray, Index);
        }
    }
    SelSource = ESelSource::None;
    SelIndex = INDEX_NONE;
    SelBankPage = INDEX_NONE;
}

void UNexusInventoryComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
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

    TWeakObjectPtr<UNexusInventoryComponent> Self(this);
    auto BagGrid = SNew(SUniformGridPanel).SlotPadding(0.f);
    for (int32 I = 0; I < SlotsPerPage; ++I)
    {
        BagGrid->AddSlot(I % GridColumns, I / GridColumns)
        [
            SlotWidget(Self, ESelSource::Bag, I, [Self, I]() -> const FNexusInventorySlot* {
                return Self.IsValid() && Self->BagSlots.IsValidIndex(I) ? &Self->BagSlots[I] : nullptr;
            })
        ];
    }

    auto BankGrid = SNew(SUniformGridPanel).SlotPadding(0.f);
    for (int32 I = 0; I < SlotsPerPage; ++I)
    {
        BankGrid->AddSlot(I % GridColumns, I / GridColumns)
        [
            SlotWidget(Self, ESelSource::Bank, I, [Self, I]() -> const FNexusInventorySlot* {
                if (!Self.IsValid() || !Self->BankPages.IsValidIndex(Self->CurrentBankPage))
                {
                    return nullptr;
                }
                const FNexusBankPage& Page = Self->BankPages[Self->CurrentBankPage];
                return Page.Slots.IsValidIndex(I) ? &Page.Slots[I] : nullptr;
            })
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
            .Padding(20.f)
            [
                SNew(SHorizontalBox)
                + SHorizontalBox::Slot().AutoWidth()
                [
                    SNew(SVerticalBox)
                    + SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 8.f)
                    [
                        HudLabel([]() { return LOCTEXT("Bag", "BAG"); }, 14)
                    ]
                    + SVerticalBox::Slot().AutoHeight()
                    [
                        BagGrid
                    ]
                ]
                + SHorizontalBox::Slot().AutoWidth().Padding(28.f, 0.f, 0.f, 0.f)
                [
                    SNew(SVerticalBox)
                    + SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 8.f)
                    [
                        SNew(SHorizontalBox)
                        + SHorizontalBox::Slot().AutoWidth()
                        [
                            HudLabel([]() { return LOCTEXT("Bank", "BANK"); }, 14)
                        ]
                        + SHorizontalBox::Slot().AutoWidth().Padding(10.f, 0.f, 0.f, 0.f)
                        [
                            HudLabel(
                                [Self]() {
                                    return Self.IsValid() ? FText::Format(LOCTEXT("BankPage", "Page {0} / {1}"),
                                                                           Self->CurrentBankPage + 1, Self->BankPages.Num())
                                                          : FText::GetEmpty();
                                },
                                11)
                        ]
                    ]
                    + SVerticalBox::Slot().AutoHeight()
                    [
                        BankGrid
                    ]
                ]
                + SHorizontalBox::Slot().AutoWidth().Padding(20.f, 0.f, 0.f, 0.f).VAlign(VAlign_Top)
                [
                    HudLabel(
                        []() {
                            return LOCTEXT("Help", "Click a slot to select it,\nthen click another to move it.\nEsc to close.");
                        },
                        10)
                ]
            ]
        ];

    WidgetPlayer = PC->GetLocalPlayer();
    Viewport->AddViewportWidgetForPlayer(PC->GetLocalPlayer(), Widget.ToSharedRef(), 10);
}

void UNexusInventoryComponent::EndPlay(const EEndPlayReason::Type Reason)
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
