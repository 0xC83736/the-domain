#include "NexusPauseMenuComponent.h"

#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Engine/GameInstance.h"
#include "NexusAvatarComponent.h"
#include "NexusNetSubsystem.h"
#include "NexusRealmManifest.h"
#include "NexusZoneRegistry.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SCompoundWidget.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "NexusPauseMenu"

namespace
{
const FLinearColor Accent(0.0f, 0.75f, 0.85f);
const FLinearColor ButtonColor(0.16f, 0.18f, 0.22f);

/** Full-screen dimmer with a centred panel; the component fills the panel with a page. */
class SNexusPauseMenu : public SCompoundWidget
{
public:
    SLATE_BEGIN_ARGS(SNexusPauseMenu) {}
    SLATE_ARGUMENT(TWeakObjectPtr<UNexusPauseMenuComponent>, Menu)
    SLATE_END_ARGS()

    void Construct(const FArguments& Args)
    {
        Menu = Args._Menu;
        ChildSlot
        [
            SNew(SBorder)
                .BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
                .BorderBackgroundColor(FLinearColor(0.f, 0.f, 0.f, 0.55f))
                .HAlign(HAlign_Center)
                .VAlign(VAlign_Center)
            [
                SNew(SBox).WidthOverride(400.f)
                [
                    SNew(SBorder)
                        .BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
                        .BorderBackgroundColor(FLinearColor(0.02f, 0.025f, 0.035f, 0.92f))
                        .Padding(FMargin(26.f, 22.f))
                    [
                        SAssignNew(Page, SBox)
                    ]
                ]
            ]
        ];
    }

    void SetPage(const TSharedRef<SWidget>& Content, const TSharedPtr<SWidget>& Focus)
    {
        Page->SetContent(Content);
        FocusTarget = Focus;
    }

    TSharedRef<SWidget> GetFocusTarget() { return FocusTarget.IsValid() ? FocusTarget.ToSharedRef() : AsShared(); }

    virtual bool SupportsKeyboardFocus() const override { return true; }

    virtual FReply OnKeyDown(const FGeometry& Geometry, const FKeyEvent& KeyEvent) override
    {
        const FKey Key = KeyEvent.GetKey();
        if (Key == EKeys::Escape || Key == EKeys::Gamepad_Special_Right || Key == EKeys::Gamepad_FaceButton_Right)
        {
            if (UNexusPauseMenuComponent* M = Menu.Get())
            {
                if (M->IsShowingControls())
                {
                    M->ShowControls(false);
                }
                else
                {
                    M->Close();
                }
            }
            return FReply::Handled();
        }
        return SCompoundWidget::OnKeyDown(Geometry, KeyEvent);
    }

private:
    TWeakObjectPtr<UNexusPauseMenuComponent> Menu;
    TSharedPtr<SBox> Page;
    TSharedPtr<SWidget> FocusTarget;
};

TSharedRef<SButton> MenuButton(const FText& Label, TFunction<void()> OnClick, bool bPrimary = false)
{
    return SNew(SButton)
        .ButtonColorAndOpacity(bPrimary ? Accent : ButtonColor)
        .ContentPadding(FMargin(14.f, 9.f))
        .HAlign(HAlign_Center)
        .OnClicked_Lambda([OnClick]() {
            OnClick();
            return FReply::Handled();
        })
        [
            SNew(STextBlock).Text(Label).Font(FCoreStyle::GetDefaultFontStyle(bPrimary ? "Bold" : "Regular", 14))
                .ColorAndOpacity(FLinearColor::White)
        ];
}

TSharedRef<SWidget> Title(const FText& Text)
{
    return SNew(STextBlock).Text(Text).Font(FCoreStyle::GetDefaultFontStyle("Bold", 24)).ColorAndOpacity(FLinearColor::White);
}
} // namespace

bool UNexusPauseMenuComponent::IsLocalPlayerPawn() const
{
    const APawn* Pawn = Cast<APawn>(GetOwner());
    return Pawn && Pawn->IsLocallyControlled() && Pawn->IsPlayerControlled();
}

APlayerController* UNexusPauseMenuComponent::GetPC() const
{
    const APawn* Pawn = Cast<APawn>(GetOwner());
    return Pawn ? Cast<APlayerController>(Pawn->GetController()) : nullptr;
}

FText UNexusPauseMenuComponent::GetHomeName() const
{
    const UNexusRealmManifest* Home = UNexusRealmManifest::FindByRealmId(HomeRealm);
    return Home && !Home->DisplayName.IsEmpty() ? Home->DisplayName : FText::FromName(HomeRealm);
}

bool UNexusPauseMenuComponent::CanReturnHome() const
{
    const UNexusZoneRegistry* Registry = UNexusZoneRegistry::Get(this);
    const UNexusRealmManifest* Here = Registry ? Registry->GetRealm() : nullptr;
    const UNexusRealmManifest* Home = UNexusRealmManifest::FindByRealmId(HomeRealm);
    return Home && !Home->Map.IsNull() && (!Here || Here->RealmId != HomeRealm);
}

void UNexusPauseMenuComponent::Toggle()
{
    if (IsOpen())
    {
        Close();
    }
    else
    {
        Open();
    }
}

void UNexusPauseMenuComponent::Open()
{
    const UNexusAvatarComponent* Avatar = GetOwner()->FindComponentByClass<UNexusAvatarComponent>();
    APlayerController* PC = GetPC();
    if (IsOpen() || !IsLocalPlayerPawn() || !PC || !PC->GetLocalPlayer() || (Avatar && Avatar->IsEditorOpen()))
    {
        return;
    }
    bShowingControls = false;
    MenuWidget = SNew(SNexusPauseMenu).Menu(this);
    WidgetPlayer = PC->GetLocalPlayer();
    if (UGameViewportClient* Viewport = GetWorld()->GetGameViewport())
    {
        Viewport->AddViewportWidgetForPlayer(PC->GetLocalPlayer(), MenuWidget.ToSharedRef(), 30);
    }
    RebuildPage();
    PC->SetShowMouseCursor(true);
    bPausedWorld = WouldPauseWorld();
    if (bPausedWorld)
    {
        PC->SetPause(true);
    }
    else
    {
        PC->SetIgnoreMoveInput(true);
        PC->SetIgnoreLookInput(true);
    }
}

bool UNexusPauseMenuComponent::WouldPauseWorld() const
{
    const UGameInstance* GI = GetWorld() ? GetWorld()->GetGameInstance() : nullptr;
    const UNexusNetSubsystem* Net = GI ? GI->GetSubsystem<UNexusNetSubsystem>() : nullptr;
    return !Net || Net->GetState() == ENexusNetState::Offline;
}

void UNexusPauseMenuComponent::Close()
{
    if (!IsOpen())
    {
        return;
    }
    UGameViewportClient* Viewport = GetWorld() ? GetWorld()->GetGameViewport() : nullptr;
    if (Viewport && WidgetPlayer.IsValid())
    {
        Viewport->RemoveViewportWidgetForPlayer(WidgetPlayer.Get(), MenuWidget.ToSharedRef());
    }
    MenuWidget.Reset();
    WidgetPlayer.Reset();
    bShowingControls = false;
    if (APlayerController* PC = GetPC())
    {
        if (bPausedWorld)
        {
            PC->SetPause(false);
        }
        else
        {
            PC->SetIgnoreMoveInput(false);
            PC->SetIgnoreLookInput(false);
        }
        PC->SetInputMode(FInputModeGameOnly());
        PC->SetShowMouseCursor(false);
    }
}

void UNexusPauseMenuComponent::ShowControls(bool bShow)
{
    if (IsOpen() && bShowingControls != bShow)
    {
        bShowingControls = bShow;
        RebuildPage();
    }
}

void UNexusPauseMenuComponent::OpenAvatar()
{
    Close();
    if (UNexusAvatarComponent* Avatar = GetOwner()->FindComponentByClass<UNexusAvatarComponent>())
    {
        Avatar->OpenEditor();
    }
}

void UNexusPauseMenuComponent::ReturnHome()
{
    const UNexusRealmManifest* Home = UNexusRealmManifest::FindByRealmId(HomeRealm);
    if (!CanReturnHome() || !Home)
    {
        return;
    }
    const FString Map = Home->Map.GetLongPackageName();
    Close();
    UGameplayStatics::OpenLevel(this, FName(*Map));
}

void UNexusPauseMenuComponent::QuitGame()
{
    APlayerController* PC = GetPC();
    Close();
    UKismetSystemLibrary::QuitGame(this, PC, EQuitPreference::Quit, false);
}

void UNexusPauseMenuComponent::RebuildPage()
{
    const TSharedPtr<SNexusPauseMenu> Menu = StaticCastSharedPtr<SNexusPauseMenu>(MenuWidget);
    if (!Menu.IsValid())
    {
        return;
    }
    TWeakObjectPtr<UNexusPauseMenuComponent> Self(this);
    TSharedPtr<SWidget> Focus;
    TSharedRef<SVerticalBox> Box = SNew(SVerticalBox);

    if (!bShowingControls)
    {
        const UNexusZoneRegistry* Registry = UNexusZoneRegistry::Get(this);
        const UNexusRealmManifest* Here = Registry ? Registry->GetRealm() : nullptr;
        Box->AddSlot().AutoHeight()[Title(LOCTEXT("Paused", "Paused"))];
        if (Here)
        {
            Box->AddSlot().AutoHeight().Padding(0.f, 2.f, 0.f, 0.f)
            [
                SNew(STextBlock).Text(Here->DisplayName).Font(FCoreStyle::GetDefaultFontStyle("Regular", 12))
                    .ColorAndOpacity(FLinearColor(0.6f, 0.7f, 0.8f))
            ];
        }
        auto Add = [&Box](TSharedRef<SButton> Button) {
            Box->AddSlot().AutoHeight().Padding(0.f, 8.f, 0.f, 0.f)[Button];
            return Button;
        };
        Box->AddSlot().AutoHeight().Padding(0.f, 10.f, 0.f, 0.f)[SNew(SBox).HeightOverride(1.f)];
        Focus = Add(MenuButton(LOCTEXT("Resume", "Resume"), [Self]() { if (Self.IsValid()) Self->Close(); }, true));
        Add(MenuButton(LOCTEXT("Avatar", "Avatar"), [Self]() { if (Self.IsValid()) Self->OpenAvatar(); }));
        Add(MenuButton(LOCTEXT("Controls", "Controls"), [Self]() { if (Self.IsValid()) Self->ShowControls(true); }));
        if (CanReturnHome())
        {
            Add(MenuButton(FText::Format(LOCTEXT("ReturnHome", "Return to {0}"), GetHomeName()),
                           [Self]() { if (Self.IsValid()) Self->ReturnHome(); }));
        }
        Add(MenuButton(LOCTEXT("Quit", "Quit Game"), [Self]() { if (Self.IsValid()) Self->QuitGame(); }));
    }
    else
    {
        Box->AddSlot().AutoHeight()[Title(LOCTEXT("ControlsTitle", "Controls"))];
        TSharedRef<SScrollBox> List = SNew(SScrollBox);
        for (const FNexusControlRow& Row : GetControlRows())
        {
            List->AddSlot().Padding(0.f, 5.f)
            [
                SNew(SHorizontalBox)
                + SHorizontalBox::Slot().FillWidth(0.42f)
                [
                    SNew(STextBlock).Text(Row.Action).Font(FCoreStyle::GetDefaultFontStyle("Bold", 12))
                        .ColorAndOpacity(FLinearColor::White)
                ]
                + SHorizontalBox::Slot().FillWidth(0.58f)
                [
                    SNew(STextBlock).Text(Row.Keys).AutoWrapText(true).Font(FCoreStyle::GetDefaultFontStyle("Regular", 11))
                        .ColorAndOpacity(FLinearColor(0.7f, 0.8f, 0.9f))
                ]
            ];
        }
        Box->AddSlot().MaxHeight(420.f).Padding(0.f, 12.f, 0.f, 0.f)[List];
        Box->AddSlot().AutoHeight().Padding(0.f, 14.f, 0.f, 0.f)
        [
            SAssignNew(Focus, SButton)
                .ButtonColorAndOpacity(Accent)
                .ContentPadding(FMargin(14.f, 9.f))
                .HAlign(HAlign_Center)
                .OnClicked_Lambda([Self]() {
                    if (Self.IsValid())
                    {
                        Self->ShowControls(false);
                    }
                    return FReply::Handled();
                })
                [
                    SNew(STextBlock).Text(LOCTEXT("Back", "Back")).Font(FCoreStyle::GetDefaultFontStyle("Bold", 14))
                        .ColorAndOpacity(FLinearColor::White)
                ]
        ];
    }
    Menu->SetPage(Box, Focus);

    if (APlayerController* PC = GetPC())
    {
        FInputModeUIOnly Mode;
        Mode.SetWidgetToFocus(Menu->GetFocusTarget());
        Mode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
        PC->SetInputMode(Mode);
    }
}

void UNexusPauseMenuComponent::EndPlay(const EEndPlayReason::Type Reason)
{
    Close();
    Super::EndPlay(Reason);
}

#undef LOCTEXT_NAMESPACE
