#include "NexusConfirmDialogComponent.h"

#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "NexusUIStyle.h"
#include "Widgets/SOverlay.h"

#define LOCTEXT_NAMESPACE "NexusConfirm"

using namespace NexusUI;

namespace
{
FLinearColor AccentFor(ENexusConfirmStyle Style)
{
    switch (Style)
    {
    case ENexusConfirmStyle::Purchase:
        return Gold();
    case ENexusConfirmStyle::Danger:
        return Red();
    case ENexusConfirmStyle::Relic:
        return Hex(TEXT("c4b5fd"));
    default:
        return Cyan();
    }
}
} // namespace

UNexusConfirmDialogComponent::UNexusConfirmDialogComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.TickGroup = TG_PostUpdateWork;
}

bool UNexusConfirmDialogComponent::IsLocalPlayerPawn() const
{
    const APawn* Pawn = Cast<APawn>(GetOwner());
    return Pawn && Pawn->IsLocallyControlled() && Pawn->IsPlayerControlled();
}

void UNexusConfirmDialogComponent::Show(const FNexusConfirmRequest& Request, TFunction<void()> OnConfirm, TFunction<void()> OnCancel)
{
    if (bOpen)
    {
        Finish(false); // a new question replaces the old one, which counts as a cancel
    }
    Current = Request;
    PendingConfirm = MoveTemp(OnConfirm);
    PendingCancel = MoveTemp(OnCancel);
    bOpen = true;
}

void UNexusConfirmDialogComponent::ShowConfirm(const FNexusConfirmRequest& Request)
{
    Show(Request, nullptr, nullptr);
}

void UNexusConfirmDialogComponent::Confirm()
{
    if (bOpen)
    {
        Finish(true);
    }
}

void UNexusConfirmDialogComponent::Cancel()
{
    if (bOpen)
    {
        Finish(false);
    }
}

void UNexusConfirmDialogComponent::Finish(bool bConfirmed)
{
    bOpen = false;
    // Move the callbacks out first: either may open another dialog.
    TFunction<void()> Then = bConfirmed ? MoveTemp(PendingConfirm) : MoveTemp(PendingCancel);
    PendingConfirm = nullptr;
    PendingCancel = nullptr;
    if (Then)
    {
        Then();
    }
    OnResult.Broadcast(bConfirmed);
}

void UNexusConfirmDialogComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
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

    TWeakObjectPtr<UNexusConfirmDialogComponent> Self(this);
    auto Req = [Self]() -> const FNexusConfirmRequest* { return Self.IsValid() ? &Self->GetRequest() : nullptr; };
    auto Accent = [Req]() { return AccentFor(Req() ? Req()->Style : ENexusConfirmStyle::Neutral); };
    auto Shown = [](bool b) { return b ? EVisibility::Visible : EVisibility::Collapsed; };

    // The Relic dialog's prismatic edge (the board's pink -> sky -> gold border), drawn as three stacked tints.
    auto Edge = [Req, Accent]() {
        if (Req() && Req()->Style == ENexusConfirmStyle::Relic)
        {
            const double T = FPlatformTime::Seconds() * 0.25;
            const float Phase = static_cast<float>(T - FMath::FloorToDouble(T));
            const FLinearColor A = Pink(), B = Hex(TEXT("7dd3fc")), C = Gold();
            const float P3 = Phase * 3.f;
            const FLinearColor Col = P3 < 1.f ? FMath::Lerp(A, B, P3) : P3 < 2.f ? FMath::Lerp(B, C, P3 - 1.f) : FMath::Lerp(C, A, P3 - 2.f);
            return FSlateColor(Col);
        }
        return FSlateColor(Accent().CopyWithNewOpacity(0.45f));
    };

    const TSharedRef<SWidget> ItemCard =
        SNew(SBox)
        .Visibility_Lambda([Req, Shown]() { return Shown(Req() && !Req()->ItemName.IsEmpty()); })
        .Padding(FMargin(0.f, 16.f, 0.f, 0.f))
        [
            Outlined(
                TAttribute<FSlateColor>::CreateLambda([Req]() {
                    return FSlateColor(UNexusInventoryComponent::RarityColorOf(Req() ? Req()->ItemRarity : ENexusItemRarity::Common).CopyWithNewOpacity(0.3f));
                }),
                TAttribute<FSlateColor>::CreateLambda([Req]() {
                    return FSlateColor(UNexusInventoryComponent::RarityColorOf(Req() ? Req()->ItemRarity : ENexusItemRarity::Common).CopyWithNewOpacity(0.07f));
                }),
                10.f, FMargin(14.f),
                SNew(SVerticalBox)
                + SVerticalBox::Slot().AutoHeight()
                [
                    Label(TAttribute<FText>::CreateLambda([Req]() { return Req() ? Req()->ItemName : FText::GetEmpty(); }), 13,
                          TAttribute<FSlateColor>::CreateLambda([Req]() {
                              return FSlateColor(UNexusInventoryComponent::RarityColorOf(Req() ? Req()->ItemRarity : ENexusItemRarity::Common));
                          }),
                          true)
                ]
                + SVerticalBox::Slot().AutoHeight().Padding(0.f, 3.f, 0.f, 0.f)
                [
                    Label(TAttribute<FText>::CreateLambda([Req]() {
                              if (!Req())
                              {
                                  return FText::GetEmpty();
                              }
                              const FText Tier = UNexusInventoryComponent::RarityName(Req()->ItemRarity);
                              return Req()->ItemSubtitle.IsEmpty() ? Tier : FText::Format(LOCTEXT("TierSub", "{0} · {1}"), Tier, Req()->ItemSubtitle);
                          }),
                          10)
                ])
        ];

    const TSharedRef<SWidget> CostRow =
        SNew(SBox)
        .Visibility_Lambda([Req, Shown]() { return Shown(Req() && !Req()->CostValue.IsEmpty()); })
        .Padding(FMargin(0.f, 16.f, 0.f, 0.f))
        [
            Outlined(TAttribute<FSlateColor>::CreateLambda([Accent]() { return FSlateColor(Accent().CopyWithNewOpacity(0.25f)); }),
                     TAttribute<FSlateColor>::CreateLambda([Accent]() { return FSlateColor(Accent().CopyWithNewOpacity(0.08f)); }),
                     10.f, FMargin(14.f),
                     SNew(SHorizontalBox)
                     + SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
                     [
                         Label(TAttribute<FText>::CreateLambda([Req]() { return Req() ? Req()->CostLabel : FText::GetEmpty(); }), 11)
                     ]
                     + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
                     [
                         Label(TAttribute<FText>::CreateLambda([Req]() { return Req() ? Req()->CostValue : FText::GetEmpty(); }), 14,
                               TAttribute<FSlateColor>::CreateLambda([Accent]() { return FSlateColor(Accent()); }), true)
                     ])
        ];

    const TSharedRef<SWidget> Card =
        SNew(SBox)
        .WidthOverride(620.f)
        [
            SNew(SBorder)
            .BorderImage(Rounded(14.f))
            .BorderBackgroundColor_Lambda(Edge)
            .Padding(2.f)
            [
                SNew(SBorder)
                .BorderImage(Rounded(12.f))
                .BorderBackgroundColor(Hex(TEXT("0b0c10")))
                .Padding(26.f)
                [
                    SNew(SVerticalBox)
                    + SVerticalBox::Slot().AutoHeight()
                    [
                        Label(TAttribute<FText>::CreateLambda([Req]() { return Req() ? Req()->Title : FText::GetEmpty(); }), 16,
                              TAttribute<FSlateColor>::CreateLambda([Req]() {
                                  return FSlateColor(Req() && Req()->Style == ENexusConfirmStyle::Relic ? Hex(TEXT("fde68a")) : Ink());
                              }),
                              true)
                    ]
                    + SVerticalBox::Slot().AutoHeight().Padding(0.f, 12.f, 0.f, 0.f)
                    [
                        Label(TAttribute<FText>::CreateLambda([Req]() { return Req() ? Req()->Body : FText::GetEmpty(); }), 11,
                              FSlateColor(Hex(TEXT("aab3c0"))), false, true)
                    ]
                    + SVerticalBox::Slot().AutoHeight()[ItemCard]
                    + SVerticalBox::Slot().AutoHeight()[CostRow]
                    + SVerticalBox::Slot().AutoHeight().Padding(0.f, 12.f, 0.f, 0.f)
                    [
                        SNew(SBox)
                        .Visibility_Lambda([Req, Shown]() { return Shown(Req() && !Req()->Footnote.IsEmpty()); })
                        [
                            Label(TAttribute<FText>::CreateLambda([Req]() { return Req() ? Req()->Footnote : FText::GetEmpty(); }), 10,
                                  FSlateColor(Hex(TEXT("7a8494"))), false, true)
                        ]
                    ]
                    + SVerticalBox::Slot().AutoHeight().Padding(0.f, 24.f, 0.f, 0.f)
                    [
                        SNew(SHorizontalBox)
                        + SHorizontalBox::Slot().FillWidth(1.f).Padding(0.f, 0.f, 6.f, 0.f)
                        [
                            Button(TAttribute<FText>::CreateLambda([Req]() {
                                       return Req() && !Req()->CancelLabel.IsEmpty() ? Req()->CancelLabel : LOCTEXT("Cancel", "Cancel");
                                   }),
                                   Muted(), FOnClicked::CreateLambda([Self]() {
                                       if (Self.IsValid())
                                       {
                                           Self->Cancel();
                                       }
                                       return FReply::Handled();
                                   }),
                                   true, true, 12)
                        ]
                        + SHorizontalBox::Slot().FillWidth(1.f).Padding(6.f, 0.f, 0.f, 0.f)
                        [
                            // Rebuilt colour per style: Button takes a fixed accent, so swap between four.
                            SNew(SOverlay)
                            + SOverlay::Slot()
                            [
                                SNew(SBox).Visibility_Lambda([Req, Shown]() { return Shown(Req() && Req()->Style == ENexusConfirmStyle::Neutral); })
                                [
                                    Button(TAttribute<FText>::CreateLambda([Req]() {
                                               return Req() && !Req()->ConfirmLabel.IsEmpty() ? Req()->ConfirmLabel : LOCTEXT("Confirm", "Confirm");
                                           }),
                                           Cyan(), FOnClicked::CreateLambda([Self]() {
                                               if (Self.IsValid())
                                               {
                                                   Self->Confirm();
                                               }
                                               return FReply::Handled();
                                           }),
                                           true, false, 12)
                                ]
                            ]
                            + SOverlay::Slot()
                            [
                                SNew(SBox).Visibility_Lambda([Req, Shown]() { return Shown(Req() && Req()->Style == ENexusConfirmStyle::Purchase); })
                                [
                                    Button(TAttribute<FText>::CreateLambda([Req]() {
                                               return Req() && !Req()->ConfirmLabel.IsEmpty() ? Req()->ConfirmLabel : LOCTEXT("ConfirmBuy", "Confirm Purchase");
                                           }),
                                           Gold(), FOnClicked::CreateLambda([Self]() {
                                               if (Self.IsValid())
                                               {
                                                   Self->Confirm();
                                               }
                                               return FReply::Handled();
                                           }),
                                           true, false, 12)
                                ]
                            ]
                            + SOverlay::Slot()
                            [
                                SNew(SBox).Visibility_Lambda([Req, Shown]() { return Shown(Req() && Req()->Style == ENexusConfirmStyle::Danger); })
                                [
                                    Button(TAttribute<FText>::CreateLambda([Req]() {
                                               return Req() && !Req()->ConfirmLabel.IsEmpty() ? Req()->ConfirmLabel : LOCTEXT("ConfirmDanger", "Confirm");
                                           }),
                                           Red(), FOnClicked::CreateLambda([Self]() {
                                               if (Self.IsValid())
                                               {
                                                   Self->Confirm();
                                               }
                                               return FReply::Handled();
                                           }),
                                           true, false, 12)
                                ]
                            ]
                            + SOverlay::Slot()
                            [
                                SNew(SBox).Visibility_Lambda([Req, Shown]() { return Shown(Req() && Req()->Style == ENexusConfirmStyle::Relic); })
                                [
                                    Button(TAttribute<FText>::CreateLambda([Req]() {
                                               return Req() && !Req()->ConfirmLabel.IsEmpty() ? Req()->ConfirmLabel : LOCTEXT("ConfirmBind", "Bind to Account");
                                           }),
                                           Hex(TEXT("c4b5fd")), FOnClicked::CreateLambda([Self]() {
                                               if (Self.IsValid())
                                               {
                                                   Self->Confirm();
                                               }
                                               return FReply::Handled();
                                           }),
                                           true, false, 12)
                                ]
                            ]
                        ]
                    ]
                ]
            ]
        ];

    Widget = SNew(SOverlay)
        .Visibility_Lambda([Self]() {
            return Self.IsValid() && Self->IsOpen() && Self->IsLocalPlayerPawn() ? EVisibility::Visible : EVisibility::Collapsed;
        })
        // The dimmed screen swallows clicks, so nothing behind the dialog can be pressed while it is up.
        + SOverlay::Slot()
        [
            SNew(SBorder)
            .BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
            .BorderBackgroundColor(FLinearColor(0.f, 0.f, 0.f, 0.6f))
            .OnMouseButtonDown_Lambda([](const FGeometry&, const FPointerEvent&) { return FReply::Handled(); })
        ]
        + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
        [
            Card
        ];

    WidgetPlayer = PC->GetLocalPlayer();
    Viewport->AddViewportWidgetForPlayer(PC->GetLocalPlayer(), Widget.ToSharedRef(), 40);
}

void UNexusConfirmDialogComponent::EndPlay(const EEndPlayReason::Type Reason)
{
    UGameViewportClient* Viewport = GetWorld() ? GetWorld()->GetGameViewport() : nullptr;
    if (Widget.IsValid() && Viewport && WidgetPlayer.IsValid())
    {
        Viewport->RemoveViewportWidgetForPlayer(WidgetPlayer.Get(), Widget.ToSharedRef());
    }
    Widget.Reset();
    WidgetPlayer.Reset();
    PendingConfirm = nullptr;
    PendingCancel = nullptr;
    Super::EndPlay(Reason);
}

#undef LOCTEXT_NAMESPACE
