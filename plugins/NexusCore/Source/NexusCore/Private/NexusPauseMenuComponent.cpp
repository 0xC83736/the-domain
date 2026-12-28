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
#include "EnhancedInputSubsystems.h"
#include "InputAction.h"
#include "InputMappingContext.h"
#include "NexusAvatarComponent.h"
#include "NexusGatewaySubsystem.h"
#include "NexusNetSubsystem.h"
#include "NexusRealmManifest.h"
#include "NexusZoneRegistry.h"
#include "Sound/SoundClass.h"
#include "Sound/SoundMix.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Input/SSlider.h"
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
            if (UNexusPauseMenuComponent* M = Menu.Get(); M && !M->ShowMainPage())
            {
                M->Close();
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

TSharedRef<SWidget> FieldLabel(const FText& Text)
{
    return SNew(STextBlock).Text(Text).Font(FCoreStyle::GetDefaultFontStyle("Regular", 11))
        .ColorAndOpacity(FLinearColor(0.6f, 0.7f, 0.8f));
}

TSharedRef<SEditableTextBox> Field(const FText& Initial, bool bPassword = false)
{
    return SNew(SEditableTextBox).Text(Initial).IsPassword(bPassword)
        .Font(FCoreStyle::GetDefaultFontStyle("Regular", 13));
}

/** A button that reads "Rebind"; clicking it switches to "Press a key..." and reports the next key or mouse button pressed. */
class SNexusKeyCapture : public SCompoundWidget
{
public:
    SLATE_BEGIN_ARGS(SNexusKeyCapture) {}
    SLATE_ARGUMENT(TFunction<void(FKey)>, OnKeyCaptured)
    SLATE_END_ARGS()

    void Construct(const FArguments& Args)
    {
        OnKeyCaptured = Args._OnKeyCaptured;
        ChildSlot
        [
            SAssignNew(ButtonWidget, SButton)
            .ButtonColorAndOpacity(ButtonColor)
            .ContentPadding(FMargin(8.f, 3.f))
            .OnClicked_Lambda([this]() {
                bListening = true;
                return FReply::Handled().SetUserFocus(AsShared(), EFocusCause::SetDirectly);
            })
            [
                SNew(STextBlock)
                .Text_Lambda([this]() { return bListening ? NSLOCTEXT("NexusPauseMenu", "PressKey", "Press a key...") : NSLOCTEXT("NexusPauseMenu", "Rebind", "Rebind"); })
                .Font(FCoreStyle::GetDefaultFontStyle("Regular", 11))
                .ColorAndOpacity(FLinearColor::White)
            ]
        ];
    }

    virtual bool SupportsKeyboardFocus() const override { return true; }

    virtual FReply OnKeyDown(const FGeometry& Geometry, const FKeyEvent& KeyEvent) override
    {
        if (bListening)
        {
            const FKey Key = KeyEvent.GetKey();
            bListening = false;
            if (Key != EKeys::Escape && OnKeyCaptured)
            {
                OnKeyCaptured(Key);
            }
            return FReply::Handled();
        }
        return SCompoundWidget::OnKeyDown(Geometry, KeyEvent);
    }

    virtual FReply OnMouseButtonDown(const FGeometry& Geometry, const FPointerEvent& MouseEvent) override
    {
        if (bListening)
        {
            const FKey Key = MouseEvent.GetEffectingButton();
            bListening = false;
            if (OnKeyCaptured)
            {
                OnKeyCaptured(Key);
            }
            return FReply::Handled();
        }
        return SCompoundWidget::OnMouseButtonDown(Geometry, MouseEvent);
    }

private:
    TSharedPtr<SButton> ButtonWidget;
    TFunction<void(FKey)> OnKeyCaptured;
    bool bListening = false;
};

TSharedRef<SWidget> VolumeSlider(const FText& Label, TAttribute<float> Value, TFunction<void(float)> OnChanged)
{
    const TSharedRef<SVerticalBox> Box = SNew(SVerticalBox);
    Box->AddSlot().AutoHeight().Padding(0.f, 10.f, 0.f, 3.f)[FieldLabel(Label)];
    Box->AddSlot().AutoHeight()
    [
        SNew(SSlider)
        .Value(Value)
        .OnValueChanged_Lambda([OnChanged](float V) { OnChanged(V); })
    ];
    return Box;
}

TSharedRef<SWidget> ToggleRow(const FText& Label, TAttribute<ECheckBoxState> Checked, TFunction<void(bool)> OnChanged)
{
    return SNew(SHorizontalBox)
        + SHorizontalBox::Slot().AutoWidth()
        [
            SNew(SCheckBox)
            .IsChecked(Checked)
            .OnCheckStateChanged_Lambda([OnChanged](ECheckBoxState State) { OnChanged(State == ECheckBoxState::Checked); })
        ]
        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(8.f, 0.f, 0.f, 0.f)
        [
            SNew(STextBlock).Text(Label).Font(FCoreStyle::GetDefaultFontStyle("Regular", 13)).ColorAndOpacity(FLinearColor::White)
        ];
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
    bShowingAccount = false;
    bShowingAudio = false;
    bShowingDisplay = false;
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
    bShowingAccount = false;
    bShowingAudio = false;
    bShowingDisplay = false;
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
    if (IsOpen() && (bShowingControls != bShow || bShowingAccount || bShowingAudio || bShowingDisplay))
    {
        bShowingControls = bShow;
        bShowingAccount = false;
        bShowingAudio = false;
        bShowingDisplay = false;
        RebuildPage();
    }
}

void UNexusPauseMenuComponent::ShowAccount(bool bShow)
{
    if (IsOpen() && (bShowingAccount != bShow || bShowingControls || bShowingAudio || bShowingDisplay))
    {
        bShowingAccount = bShow;
        bShowingControls = false;
        bShowingAudio = false;
        bShowingDisplay = false;
        RebuildPage();
    }
}

void UNexusPauseMenuComponent::ShowAudio(bool bShow)
{
    if (IsOpen() && (bShowingAudio != bShow || bShowingControls || bShowingAccount || bShowingDisplay))
    {
        bShowingAudio = bShow;
        bShowingControls = false;
        bShowingAccount = false;
        bShowingDisplay = false;
        RebuildPage();
    }
}

void UNexusPauseMenuComponent::ShowDisplaySettings(bool bShow)
{
    if (IsOpen() && (bShowingDisplay != bShow || bShowingControls || bShowingAccount || bShowingAudio))
    {
        bShowingDisplay = bShow;
        bShowingControls = false;
        bShowingAccount = false;
        bShowingAudio = false;
        RebuildPage();
    }
}

bool UNexusPauseMenuComponent::ShowMainPage()
{
    if (!IsOpen() || (!bShowingControls && !bShowingAccount && !bShowingAudio && !bShowingDisplay))
    {
        return false;
    }
    bShowingControls = false;
    bShowingAccount = false;
    bShowingAudio = false;
    bShowingDisplay = false;
    RebuildPage();
    return true;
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

    if (bShowingAccount)
    {
        Box->AddSlot().AutoHeight()[MakeAccountPage(Focus)];
    }
    else if (bShowingControls)
    {
        Box->AddSlot().AutoHeight()[MakeControlsPage(Focus)];
    }
    else if (bShowingAudio)
    {
        Box->AddSlot().AutoHeight()[MakeAudioPage(Focus)];
    }
    else if (bShowingDisplay)
    {
        Box->AddSlot().AutoHeight()[MakeDisplayPage(Focus)];
    }
    else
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
        Add(MenuButton(LOCTEXT("Account", "Account"), [Self]() { if (Self.IsValid()) Self->ShowAccount(true); }));
        Add(MenuButton(LOCTEXT("Controls", "Controls"), [Self]() { if (Self.IsValid()) Self->ShowControls(true); }));
        Add(MenuButton(LOCTEXT("Audio", "Audio"), [Self]() { if (Self.IsValid()) Self->ShowAudio(true); }));
        Add(MenuButton(LOCTEXT("Display", "Display"), [Self]() { if (Self.IsValid()) Self->ShowDisplaySettings(true); }));
        if (CanReturnHome())
        {
            Add(MenuButton(FText::Format(LOCTEXT("ReturnHome", "Return to {0}"), GetHomeName()),
                           [Self]() { if (Self.IsValid()) Self->ReturnHome(); }));
        }
        Add(MenuButton(LOCTEXT("Quit", "Quit Game"), [Self]() { if (Self.IsValid()) Self->QuitGame(); }));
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

TSharedRef<SWidget> UNexusPauseMenuComponent::MakeAccountPage(TSharedPtr<SWidget>& OutFocus)
{
    TWeakObjectPtr<UNexusPauseMenuComponent> Self(this);
    const UGameInstance* GI = GetWorld() ? GetWorld()->GetGameInstance() : nullptr;
    TWeakObjectPtr<UNexusGatewaySubsystem> Gate(GI ? GI->GetSubsystem<UNexusGatewaySubsystem>() : nullptr);
    TWeakObjectPtr<UNexusNetSubsystem> Net(GI ? GI->GetSubsystem<UNexusNetSubsystem>() : nullptr);
    auto StateIs = [Gate](ENexusAccountState State) { return Gate.IsValid() && Gate->GetAccountState() == State; };

    const TSharedRef<SEditableTextBox> UrlBox =
        Field(FText::FromString(Gate.IsValid() ? Gate->GetGatewayUrl() : FString()));
    const TSharedRef<SEditableTextBox> NameBox = Field(FText::GetEmpty());
    const TSharedRef<SEditableTextBox> PasswordBox = Field(FText::GetEmpty(), /*bPassword=*/true);
    // Sign in (or make the account first), then forget the password.
    auto Submit = [Gate, UrlBox, NameBox, PasswordBox](bool bNewAccount) {
        if (!Gate.IsValid())
        {
            return;
        }
        Gate->SetGatewayUrl(UrlBox->GetText().ToString());
        const FString Name = NameBox->GetText().ToString().TrimStartAndEnd();
        const FString Password = PasswordBox->GetText().ToString();
        if (bNewAccount)
        {
            Gate->SignUp(Name, Password);
        }
        else
        {
            Gate->SignIn(Name, Password);
        }
        PasswordBox->SetText(FText::GetEmpty());
    };

    const TSharedRef<SButton> SignInButton = MenuButton(LOCTEXT("SignIn", "Sign In"), [Submit]() { Submit(false); }, true);
    const TSharedRef<SButton> SignUpButton = MenuButton(LOCTEXT("SignUp", "Create Account"), [Submit]() { Submit(true); });
    const TAttribute<bool> Idle = TAttribute<bool>::CreateLambda([StateIs]() { return !StateIs(ENexusAccountState::SigningIn); });
    SignInButton->SetEnabled(Idle);
    SignUpButton->SetEnabled(Idle);
    const TSharedRef<SButton> SignOutButton = MenuButton(LOCTEXT("SignOut", "Sign Out"), [Gate]() {
        if (Gate.IsValid())
        {
            Gate->SignOut();
        }
    });
    const TSharedRef<SButton> BackButton = MenuButton(LOCTEXT("Back", "Back"), [Self]() {
        if (Self.IsValid())
        {
            Self->ShowMainPage();
        }
    });

    const TAttribute<EVisibility> WhenSignedIn = TAttribute<EVisibility>::CreateLambda([StateIs]() {
        return StateIs(ENexusAccountState::SignedIn) ? EVisibility::Visible : EVisibility::Collapsed;
    });
    const TAttribute<EVisibility> WhenNotSignedIn = TAttribute<EVisibility>::CreateLambda([StateIs]() {
        return StateIs(ENexusAccountState::SignedIn) ? EVisibility::Collapsed : EVisibility::Visible;
    });

    const TSharedRef<SVerticalBox> Box = SNew(SVerticalBox);
    Box->AddSlot().AutoHeight()[Title(LOCTEXT("AccountTitle", "Account"))];
    Box->AddSlot().AutoHeight().Padding(0.f, 4.f, 0.f, 0.f)
    [
        SNew(STextBlock).Font(FCoreStyle::GetDefaultFontStyle("Bold", 13)).ColorAndOpacity(FLinearColor::White)
            .AutoWrapText(true)
            .Text_Lambda([Gate]() {
                if (!Gate.IsValid())
                {
                    return FText::GetEmpty();
                }
                switch (Gate->GetAccountState())
                {
                case ENexusAccountState::SignedIn:
                    return FText::Format(LOCTEXT("SignedInAs", "Signed in as {0}"),
                                         FText::FromString(Gate->GetAccountName()));
                case ENexusAccountState::SigningIn:
                    return LOCTEXT("SigningIn", "Signing in...");
                default:
                    return LOCTEXT("NotSignedIn", "Not signed in: playing offline");
                }
            })
    ];
    Box->AddSlot().AutoHeight().Padding(0.f, 2.f, 0.f, 0.f)
    [
        SNew(STextBlock).Visibility(WhenSignedIn).Font(FCoreStyle::GetDefaultFontStyle("Regular", 12))
            .ColorAndOpacity(FLinearColor(0.6f, 0.7f, 0.8f)).AutoWrapText(true)
            .Text_Lambda([Gate, Net]() {
                if (Gate.IsValid() && Gate->IsJoining())
                {
                    return LOCTEXT("GettingTicket", "Asking the gateway for a ticket...");
                }
                const ENexusNetState State = Net.IsValid() ? Net->GetState() : ENexusNetState::Offline;
                const FText Realm = FText::FromName(Gate.IsValid() ? Gate->GetTicketRealm() : NAME_None);
                if (State == ENexusNetState::Connected)
                {
                    return FText::Format(LOCTEXT("OnServer", "On the {0} server"), FText::FromString(Net->GetRealm()));
                }
                if (State == ENexusNetState::Connecting)
                {
                    return FText::Format(LOCTEXT("Joining", "Joining the {0} server..."), Realm);
                }
                return LOCTEXT("NoServer", "Not on a realm server");
            })
    ];
    Box->AddSlot().AutoHeight().Padding(0.f, 6.f, 0.f, 0.f)
    [
        SNew(STextBlock).Font(FCoreStyle::GetDefaultFontStyle("Regular", 12))
            .ColorAndOpacity(FLinearColor(1.f, 0.45f, 0.4f)).AutoWrapText(true)
            .Visibility_Lambda([Gate]() {
                return Gate.IsValid() && !Gate->GetLastError().IsEmpty() ? EVisibility::Visible : EVisibility::Collapsed;
            })
            .Text_Lambda([Gate]() { return FText::FromString(Gate.IsValid() ? Gate->GetLastError() : FString()); })
    ];

    const TSharedRef<SVerticalBox> Form = SNew(SVerticalBox).Visibility(WhenNotSignedIn);
    auto AddField = [&Form](const FText& Label, const TSharedRef<SWidget>& Widget) {
        Form->AddSlot().AutoHeight().Padding(0.f, 10.f, 0.f, 3.f)[FieldLabel(Label)];
        Form->AddSlot().AutoHeight()[Widget];
    };
    AddField(LOCTEXT("NameLabel", "Name"), NameBox);
    AddField(LOCTEXT("PasswordLabel", "Password"), PasswordBox);
    AddField(LOCTEXT("GatewayLabel", "Gateway"), UrlBox);
    Form->AddSlot().AutoHeight().Padding(0.f, 14.f, 0.f, 0.f)[SignInButton];
    Form->AddSlot().AutoHeight().Padding(0.f, 8.f, 0.f, 0.f)[SignUpButton];
    Box->AddSlot().AutoHeight()[Form];

    Box->AddSlot().AutoHeight().Padding(0.f, 14.f, 0.f, 0.f)
    [
        SNew(SBox).Visibility(WhenSignedIn)[SignOutButton]
    ];
    Box->AddSlot().AutoHeight().Padding(0.f, 8.f, 0.f, 0.f)[BackButton];

    OutFocus = StateIs(ENexusAccountState::SignedIn) ? StaticCastSharedRef<SWidget>(BackButton)
                                                     : StaticCastSharedRef<SWidget>(NameBox);
    return Box;
}

TSharedRef<SWidget> UNexusPauseMenuComponent::MakeControlsPage(TSharedPtr<SWidget>& OutFocus)
{
    TWeakObjectPtr<UNexusPauseMenuComponent> Self(this);
    const TSharedRef<SVerticalBox> Box = SNew(SVerticalBox);
    Box->AddSlot().AutoHeight()[Title(LOCTEXT("ControlsTitle", "Controls"))];

    TSharedRef<SScrollBox> List = SNew(SScrollBox);
    if (Controls)
    {
        // Own dedup pass over the raw mappings (one unique UInputAction* per row) so each row carries a real
        // Action pointer to rebind — GetControlRows()/FNexusInputLabels::Rows() stays untouched for callers
        // (tests included) that just want display text.
        TArray<const UInputAction*> SeenActions;
        for (const FEnhancedActionKeyMapping& Mapping : Controls->GetMappings())
        {
            const UInputAction* ActionConst = Mapping.Action;
            if (!ActionConst || SeenActions.Contains(ActionConst))
            {
                continue;
            }
            SeenActions.Add(ActionConst);
            UInputAction* Action = const_cast<UInputAction*>(ActionConst);
            List->AddSlot().Padding(0.f, 5.f)
            [
                SNew(SHorizontalBox)
                + SHorizontalBox::Slot().FillWidth(0.34f)
                [
                    SNew(STextBlock).Text(FNexusInputLabels::ActionName(Action)).Font(FCoreStyle::GetDefaultFontStyle("Bold", 12))
                        .ColorAndOpacity(FLinearColor::White)
                ]
                + SHorizontalBox::Slot().FillWidth(0.4f)
                [
                    SNew(SVerticalBox)
                    + SVerticalBox::Slot().AutoHeight()
                    [
                        SNew(STextBlock).Text(FNexusInputLabels::KeyFor(Controls, Action)).AutoWrapText(true)
                            .Font(FCoreStyle::GetDefaultFontStyle("Regular", 11)).ColorAndOpacity(FLinearColor(0.7f, 0.8f, 0.9f))
                    ]
                    + SVerticalBox::Slot().AutoHeight()
                    [
                        SNew(STextBlock).AutoWrapText(true).Font(FCoreStyle::GetDefaultFontStyle("Regular", 10))
                            .ColorAndOpacity(FLinearColor(0.13f, 0.83f, 0.93f, 0.9f))
                            .Visibility_Lambda([Self, Action]() {
                                return Self.IsValid() && !Self->GetOverrideKeyLabel(Action).IsEmpty() ? EVisibility::Visible : EVisibility::Collapsed;
                            })
                            .Text_Lambda([Self, Action]() {
                                return Self.IsValid() ? FText::Format(LOCTEXT("AlsoKey", "+ {0}"), Self->GetOverrideKeyLabel(Action)) : FText::GetEmpty();
                            })
                    ]
                ]
                + SHorizontalBox::Slot().FillWidth(0.26f).HAlign(HAlign_Right).VAlign(VAlign_Center)
                [
                    SNew(SHorizontalBox)
                    + SHorizontalBox::Slot().AutoWidth()
                    [
                        SNew(SNexusKeyCapture).OnKeyCaptured([Self, Action](FKey NewKey) {
                            if (Self.IsValid())
                            {
                                Self->SetKeyOverride(Action, NewKey);
                            }
                        })
                    ]
                    + SHorizontalBox::Slot().AutoWidth().Padding(4.f, 0.f, 0.f, 0.f)
                    [
                        SNew(SButton)
                        .ButtonColorAndOpacity(ButtonColor)
                        .ContentPadding(FMargin(6.f, 3.f))
                        .Visibility_Lambda([Self, Action]() {
                            return Self.IsValid() && !Self->GetOverrideKeyLabel(Action).IsEmpty() ? EVisibility::Visible : EVisibility::Collapsed;
                        })
                        .OnClicked_Lambda([Self, Action]() {
                            if (Self.IsValid())
                            {
                                Self->ResetKeyOverride(Action);
                            }
                            return FReply::Handled();
                        })
                        [
                            SNew(STextBlock).Text(LOCTEXT("ResetKey", "x")).Font(FCoreStyle::GetDefaultFontStyle("Bold", 11)).ColorAndOpacity(FLinearColor::White)
                        ]
                    ]
                ]
            ];
        }
    }
    Box->AddSlot().MaxHeight(380.f).Padding(0.f, 12.f, 0.f, 0.f)[List];
    Box->AddSlot().AutoHeight().Padding(0.f, 10.f, 0.f, 0.f)
    [
        SNew(STextBlock).AutoWrapText(true).Font(FCoreStyle::GetDefaultFontStyle("Regular", 10))
            .ColorAndOpacity(FLinearColor(0.55f, 0.6f, 0.68f))
            .Text(LOCTEXT("RebindNote", "Rebinding adds a second key for now; the default key keeps working too."))
    ];
    Box->AddSlot().AutoHeight().Padding(0.f, 10.f, 0.f, 0.f)
    [
        SAssignNew(OutFocus, SButton)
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
    return Box;
}

TSharedRef<SWidget> UNexusPauseMenuComponent::MakeAudioPage(TSharedPtr<SWidget>& OutFocus)
{
    TWeakObjectPtr<UNexusPauseMenuComponent> Self(this);
    const TSharedRef<SVerticalBox> Box = SNew(SVerticalBox);
    Box->AddSlot().AutoHeight()[Title(LOCTEXT("AudioTitle", "Audio"))];

    auto AddSlider = [&Box, Self](const FText& Label, TFunction<float(UNexusPauseMenuComponent*)> Get, TFunction<void(UNexusPauseMenuComponent*, float)> Set) {
        Box->AddSlot().AutoHeight()
        [
            VolumeSlider(Label, TAttribute<float>::CreateLambda([Self, Get]() { return Self.IsValid() ? Get(Self.Get()) : 1.f; }),
                        [Self, Set](float V) { if (Self.IsValid()) Set(Self.Get(), V); })
        ];
    };
    AddSlider(LOCTEXT("Master", "Master"), [](UNexusPauseMenuComponent* M) { return M->MasterVolume; },
             [](UNexusPauseMenuComponent* M, float V) { M->SetMasterVolume(V); });
    AddSlider(LOCTEXT("Music", "Music"), [](UNexusPauseMenuComponent* M) { return M->MusicVolume; },
             [](UNexusPauseMenuComponent* M, float V) { M->SetMusicVolume(V); });
    AddSlider(LOCTEXT("SFX", "SFX"), [](UNexusPauseMenuComponent* M) { return M->SfxVolume; },
             [](UNexusPauseMenuComponent* M, float V) { M->SetSfxVolume(V); });
    AddSlider(LOCTEXT("Voice", "Voice"), [](UNexusPauseMenuComponent* M) { return M->VoiceVolume; },
             [](UNexusPauseMenuComponent* M, float V) { M->SetVoiceVolume(V); });

    Box->AddSlot().AutoHeight().Padding(0.f, 14.f, 0.f, 0.f)
    [
        SAssignNew(OutFocus, SButton)
            .ButtonColorAndOpacity(Accent)
            .ContentPadding(FMargin(14.f, 9.f))
            .HAlign(HAlign_Center)
            .OnClicked_Lambda([Self]() {
                if (Self.IsValid())
                {
                    Self->ShowAudio(false);
                }
                return FReply::Handled();
            })
            [
                SNew(STextBlock).Text(LOCTEXT("Back", "Back")).Font(FCoreStyle::GetDefaultFontStyle("Bold", 14))
                    .ColorAndOpacity(FLinearColor::White)
            ]
    ];
    return Box;
}

TSharedRef<SWidget> UNexusPauseMenuComponent::MakeDisplayPage(TSharedPtr<SWidget>& OutFocus)
{
    TWeakObjectPtr<UNexusPauseMenuComponent> Self(this);
    const TSharedRef<SVerticalBox> Box = SNew(SVerticalBox);
    Box->AddSlot().AutoHeight()[Title(LOCTEXT("DisplayTitle", "Display"))];

    Box->AddSlot().AutoHeight().Padding(0.f, 10.f, 0.f, 3.f)[FieldLabel(LOCTEXT("HudScale", "HUD Scale"))];
    Box->AddSlot().AutoHeight()
    [
        SNew(SSlider)
        .MinValue(0.75f).MaxValue(1.5f)
        .Value_Lambda([Self]() { return Self.IsValid() ? (Self->HudScale - 0.75f) / 0.75f : (1.f - 0.75f) / 0.75f; })
        .OnValueChanged_Lambda([Self](float V) { if (Self.IsValid()) Self->HudScale = 0.75f + V * 0.75f; })
    ];
    Box->AddSlot().AutoHeight().Padding(0.f, 2.f, 0.f, 0.f)
    [
        SNew(STextBlock).Font(FCoreStyle::GetDefaultFontStyle("Regular", 10)).ColorAndOpacity(FLinearColor(0.6f, 0.7f, 0.8f))
            .Text_Lambda([Self]() { return Self.IsValid() ? FText::Format(LOCTEXT("HudScalePct", "{0}%"), FMath::RoundToInt(Self->HudScale * 100.f)) : FText::GetEmpty(); })
    ];

    Box->AddSlot().AutoHeight().Padding(0.f, 14.f, 0.f, 0.f)
    [
        ToggleRow(LOCTEXT("Colorblind", "Colorblind-safe palette"),
                 TAttribute<ECheckBoxState>::CreateLambda([Self]() { return Self.IsValid() && Self->bColorblindPalette ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; }),
                 [Self](bool bOn) { if (Self.IsValid()) Self->bColorblindPalette = bOn; })
    ];
    Box->AddSlot().AutoHeight().Padding(0.f, 8.f, 0.f, 0.f)
    [
        ToggleRow(LOCTEXT("ReduceMotion", "Reduce motion"),
                 TAttribute<ECheckBoxState>::CreateLambda([Self]() { return Self.IsValid() && Self->bReduceMotion ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; }),
                 [Self](bool bOn) { if (Self.IsValid()) Self->bReduceMotion = bOn; })
    ];

    Box->AddSlot().AutoHeight().Padding(0.f, 14.f, 0.f, 0.f)
    [
        SAssignNew(OutFocus, SButton)
            .ButtonColorAndOpacity(Accent)
            .ContentPadding(FMargin(14.f, 9.f))
            .HAlign(HAlign_Center)
            .OnClicked_Lambda([Self]() {
                if (Self.IsValid())
                {
                    Self->ShowDisplaySettings(false);
                }
                return FReply::Handled();
            })
            [
                SNew(STextBlock).Text(LOCTEXT("Back", "Back")).Font(FCoreStyle::GetDefaultFontStyle("Bold", 14))
                    .ColorAndOpacity(FLinearColor::White)
            ]
    ];
    return Box;
}

void UNexusPauseMenuComponent::EnsureOverrideContext()
{
    if (OverrideContext)
    {
        return;
    }
    OverrideContext = NewObject<UInputMappingContext>(this, TEXT("NexusKeyOverrides"));
    const APlayerController* PC = GetPC();
    if (const ULocalPlayer* LP = PC ? PC->GetLocalPlayer() : nullptr)
    {
        if (UEnhancedInputLocalPlayerSubsystem* Subsystem = LP->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>())
        {
            // High priority so, were a true single-key replace ever added later, this context would be the one
            // consulted first; for now it only adds alternate keys (see the class comment's "Rebinding note").
            Subsystem->AddMappingContext(OverrideContext, 1000);
        }
    }
}

void UNexusPauseMenuComponent::SetKeyOverride(UInputAction* Action, FKey NewKey)
{
    if (!Action)
    {
        return;
    }
    EnsureOverrideContext();
    ResetKeyOverride(Action); // one override per action — drop any previous key for it first
    FNexusKeyOverride Override;
    Override.Action = Action;
    Override.Key = NewKey;
    KeyOverrides.Add(Override);
    if (OverrideContext)
    {
        OverrideContext->MapKey(Action, NewKey);
    }
}

void UNexusPauseMenuComponent::ResetKeyOverride(UInputAction* Action)
{
    // One override per action is enforced in SetKeyOverride, so there's at most one key here to unmap by its
    // exact (Action, Key) pair — the always-present inverse of MapKey, rather than a maybe-missing "unmap all" call.
    for (int32 I = KeyOverrides.Num() - 1; I >= 0; --I)
    {
        if (KeyOverrides[I].Action == Action)
        {
            if (OverrideContext)
            {
                OverrideContext->UnmapKey(Action, KeyOverrides[I].Key);
            }
            KeyOverrides.RemoveAt(I);
        }
    }
}

FText UNexusPauseMenuComponent::GetOverrideKeyLabel(const UInputAction* Action) const
{
    for (const FNexusKeyOverride& Override : KeyOverrides)
    {
        if (Override.Action == Action)
        {
            return FNexusInputLabels::KeyName(Override.Key);
        }
    }
    return FText::GetEmpty();
}

void UNexusPauseMenuComponent::ApplyAudioVolumes()
{
    const UWorld* World = GetWorld();
    if (!World || !AudioMix)
    {
        return;
    }
    auto Apply = [World, this](USoundClass* Class, float Volume) {
        if (Class)
        {
            UGameplayStatics::SetSoundMixClassOverride(this, AudioMix, Class, Volume, 1.f, 0.f, true);
        }
    };
    Apply(MasterSoundClass, MasterVolume);
    Apply(MusicSoundClass, MusicVolume);
    Apply(SfxSoundClass, SfxVolume);
    Apply(VoiceSoundClass, VoiceVolume);
    UGameplayStatics::PushSoundMixModifier(this, AudioMix);
}

void UNexusPauseMenuComponent::SetMasterVolume(float Volume) { MasterVolume = FMath::Clamp(Volume, 0.f, 1.f); ApplyAudioVolumes(); }
void UNexusPauseMenuComponent::SetMusicVolume(float Volume) { MusicVolume = FMath::Clamp(Volume, 0.f, 1.f); ApplyAudioVolumes(); }
void UNexusPauseMenuComponent::SetSfxVolume(float Volume) { SfxVolume = FMath::Clamp(Volume, 0.f, 1.f); ApplyAudioVolumes(); }
void UNexusPauseMenuComponent::SetVoiceVolume(float Volume) { VoiceVolume = FMath::Clamp(Volume, 0.f, 1.f); ApplyAudioVolumes(); }

void UNexusPauseMenuComponent::EndPlay(const EEndPlayReason::Type Reason)
{
    Close();
    Super::EndPlay(Reason);
}

#undef LOCTEXT_NAMESPACE
