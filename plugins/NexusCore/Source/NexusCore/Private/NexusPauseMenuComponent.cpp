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
#include "NexusHUDComponent.h"
#include "NexusNetSubsystem.h"
#include "NexusRealmManifest.h"
#include "NexusUIWidgets.h"
#include "NexusZoneRegistry.h"
#include "Sound/SoundClass.h"
#include "Sound/SoundMix.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Layout/SBackgroundBlur.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SSpacer.h"
#include "Widgets/SCompoundWidget.h"

#define LOCTEXT_NAMESPACE "NexusPauseMenu"

namespace
{
using namespace NexusUI;

/** The dimmed, blurred game behind the menu's card; the component fills the card with a page. */
class SNexusPauseMenu : public SCompoundWidget
{
public:
    SLATE_BEGIN_ARGS(SNexusPauseMenu) {}
    SLATE_ARGUMENT(TWeakObjectPtr<UNexusPauseMenuComponent>, Menu)
    SLATE_END_ARGS()

    void Construct(const FArguments& Args)
    {
        Menu = Args._Menu;
        const TSharedRef<SWidget> Dimmer =
            SNew(SBackgroundBlur).BlurStrength(8.f).Padding(0.f)
            [
                SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).BorderBackgroundColor(Hex(TEXT("050508"), 0.62f))
            ];
        ChildSlot
        [
            Screen(Dimmer,
                SNew(SBox).HAlign(HAlign_Center).VAlign(VAlign_Center)
                [
                    SNew(SBox).WidthOverride(860.f).HeightOverride(600.f)
                    [
                        SNew(SBorder).BorderImage(Rounded(16.f)).BorderBackgroundColor(FLinearColor(1.f, 1.f, 1.f, 0.14f)).Padding(1.f)
                        [
                            SNew(SBorder).BorderImage(Rounded(15.f)).BorderBackgroundColor(Hex(TEXT("0c0d11"), 0.96f)).Padding(0.f)
                            [
                                SAssignNew(Page, SBox)
                            ]
                        ]
                    ]
                ])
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

/** An entry of the left rail: lit with a cyan edge while its page shows. */
TSharedRef<SButton> RailButton(const FText& Label, bool bActive, TFunction<void()> OnClick, bool bDanger = false)
{
    return BareButton(OnClick, [Label, bActive, bDanger](TAttribute<bool> Lit) -> TSharedRef<SWidget> {
        return SNew(SHorizontalBox)
            + SHorizontalBox::Slot().AutoWidth()
            [
                SNew(SBox).WidthOverride(3.f)
                [
                    SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).BorderBackgroundColor(bActive ? Cyan() : FLinearColor::Transparent)
                ]
            ]
            + SHorizontalBox::Slot().FillWidth(1.f)
            [
                SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).Padding(FMargin(23.f, 12.f))
                .BorderBackgroundColor_Lambda([bActive, Lit]() {
                    return FSlateColor(bActive ? Cyan().CopyWithNewOpacity(0.08f) : FLinearColor(1.f, 1.f, 1.f, Lit.Get() ? 0.05f : 0.f));
                })
                [
                    Txt(Label, 15.f, TAttribute<FSlateColor>::CreateLambda([bActive, bDanger, Lit]() {
                            return FSlateColor(bDanger ? Hex(TEXT("f0a8a8")) : bActive || Lit.Get() ? Ink() : Body());
                        }), true, true)
                ]
            ];
    });
}

TSharedRef<SWidget> Title(const FText& Text) { return Txt(Text, 22.f, FSlateColor(Ink()), true); }
TSharedRef<SWidget> Subtitle(const FText& Text) { return Txt(Text, 12.f, FSlateColor(Body()), false, true); }
TSharedRef<SWidget> FieldLabel(const FText& Text) { return Txt(Text, 10.5f, FSlateColor(Dim())); }

/** One of the main page's four figures. */
TSharedRef<SWidget> StatCard(const FText& Name, TAttribute<FText> Value, FLinearColor Color, const TCHAR* IconName = nullptr)
{
    TSharedRef<SHorizontalBox> Line = SNew(SHorizontalBox);
    if (IconName)
    {
        Line->AddSlot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 0.f, 6.f, 0.f)[Icon(IconName, 13.f, FSlateColor(Gold()))];
    }
    Line->AddSlot().FillWidth(1.f).VAlign(VAlign_Center)[Txt(Value, 15.f, FSlateColor(Color), true)];
    return Outlined(FSlateColor(Hairline()), FSlateColor(FLinearColor(1.f, 1.f, 1.f, 0.02f)), 10.f, FMargin(14.f),
                    SNew(SVerticalBox)
                    + SVerticalBox::Slot().AutoHeight()[FieldLabel(Name)]
                    + SVerticalBox::Slot().AutoHeight().Padding(0.f, 4.f, 0.f, 0.f)[Line]);
}

TSharedRef<SEditableTextBox> Field(const FText& Initial, bool bPassword = false)
{
    static const FEditableTextBoxStyle Style = []() {
        FEditableTextBoxStyle S = FCoreStyle::Get().GetWidgetStyle<FEditableTextBoxStyle>("NormalEditableTextBox");
        auto Box = [](const TCHAR* Edge) { return FSlateRoundedBoxBrush(Hex(TEXT("16191f")), 8.f, Hex(Edge), 1.f); };
        S.SetBackgroundImageNormal(Box(TEXT("2a2e36"))).SetBackgroundImageHovered(Box(TEXT("4a5465"))).SetBackgroundImageFocused(Box(TEXT("22d3ee")))
            .SetBackgroundImageReadOnly(Box(TEXT("2a2e36"))).SetPadding(FMargin(14.f, 9.f)).SetBackgroundColor(FLinearColor::White)
            .SetForegroundColor(Ink()).SetFocusedForegroundColor(Ink());
        return S;
    }();
    return SNew(SEditableTextBox).Style(&Style).Text(Initial).IsPassword(bPassword).Font(Px(13.5f)).ForegroundColor(Ink());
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
            .ButtonStyle(FCoreStyle::Get(), "NoBorder")
            .ContentPadding(0.f)
            .OnClicked_Lambda([this]() {
                bListening = true;
                return FReply::Handled().SetUserFocus(AsShared(), EFocusCause::SetDirectly);
            })
            [
                Outlined(TAttribute<FSlateColor>::CreateLambda([this]() {
                             return FSlateColor(bListening || IsLit(ButtonWidget) ? Cyan() : FLinearColor(1.f, 1.f, 1.f, 0.14f));
                         }),
                         FSlateColor(FLinearColor(1.f, 1.f, 1.f, 0.02f)), 6.f, FMargin(10.f, 4.f),
                         Txt(TAttribute<FText>::CreateLambda([this]() { return bListening ? LOCTEXT("PressKey", "Press a key...") : LOCTEXT("Rebind", "Rebind"); }), 11.f,
                             TAttribute<FSlateColor>::CreateLambda([this]() { return FSlateColor(bListening ? Hex(TEXT("a5f3fc")) : Hex(TEXT("c3cad4"))); })))
            ]
        ];
    }

    /** What to focus so that Enter starts listening. */
    TSharedPtr<SWidget> GetButton() const { return ButtonWidget; }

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

/** A labelled on/off switch. */
TSharedRef<SWidget> ToggleRow(const FText& Label, const FText& Help, TAttribute<bool> On, TFunction<void(bool)> OnChanged)
{
    static const FCheckBoxStyle Style = []() {
        FCheckBoxStyle S;
        const FSlateNoResource None; // the switch draws itself
        S.SetCheckBoxType(ESlateCheckBoxType::ToggleButton);
        S.SetUncheckedImage(None).SetUncheckedHoveredImage(None).SetUncheckedPressedImage(None);
        S.SetCheckedImage(None).SetCheckedHoveredImage(None).SetCheckedPressedImage(None);
        S.SetUndeterminedImage(None).SetUndeterminedHoveredImage(None).SetUndeterminedPressedImage(None);
        S.SetPadding(FMargin(0.f));
        return S;
    }();
    return SNew(SCheckBox).Style(&Style)
        .IsChecked_Lambda([On]() { return On.Get() ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
        .OnCheckStateChanged_Lambda([OnChanged](ECheckBoxState State) { OnChanged(State == ECheckBoxState::Checked); })
        [
            SNew(SHorizontalBox)
            + SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
            [
                SNew(SVerticalBox)
                + SVerticalBox::Slot().AutoHeight()[Txt(Label, 13.f, FSlateColor(Hex(TEXT("dce3eb"))))]
                + SVerticalBox::Slot().AutoHeight().Padding(0.f, 2.f, 0.f, 0.f)[Txt(Help, 10.5f, FSlateColor(Dim()), false, true)]
            ]
            + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(16.f, 0.f, 0.f, 0.f)
            [
                SNew(SBox).WidthOverride(36.f).HeightOverride(20.f)
                [
                    SNew(SBorder).BorderImage(Rounded(10.f)).Padding(3.f)
                    .BorderBackgroundColor_Lambda([On]() { return FSlateColor(On.Get() ? Cyan() : Hex(TEXT("2a2e36"))); })
                    .HAlign(HAlign_Left)
                    [
                        SNew(SBox).Padding(TAttribute<FMargin>::CreateLambda([On]() { return FMargin(On.Get() ? 16.f : 0.f, 0.f, 0.f, 0.f); }))
                        [
                            SNew(SBox).WidthOverride(14.f).HeightOverride(14.f)
                            [
                                SNew(SBorder).BorderImage(Rounded(7.f)).BorderBackgroundColor(Ink())
                            ]
                        ]
                    ]
                ]
            ]
        ];
}

FText AsPercent(float Value) { return FText::Format(LOCTEXT("Percent", "{0}%"), FMath::RoundToInt(Value * 100.f)); }

/** When each running game began, so the playtime survives travel between realms. */
double& SessionStart(const UGameInstance* Game)
{
    static TMap<TWeakObjectPtr<const UGameInstance>, double> Starts;
    if (double* Known = Starts.Find(Game))
    {
        return *Known;
    }
    return Starts.Add(Game, FPlatformTime::Seconds());
}

FText PlaytimeText(const UGameInstance* Game)
{
    const int32 Minutes = FMath::FloorToInt32((FPlatformTime::Seconds() - SessionStart(Game)) / 60.0);
    return Minutes >= 60  ? FText::Format(LOCTEXT("PlayedHours", "{0}h {1}m"), Minutes / 60, Minutes % 60)
           : Minutes >= 1 ? FText::Format(LOCTEXT("PlayedMinutes", "{0}m"), Minutes)
                          : LOCTEXT("PlayedJustNow", "Under a minute");
}
} // namespace

void UNexusPauseMenuComponent::BeginPlay()
{
    Super::BeginPlay();
    SessionStart(GetWorld() ? GetWorld()->GetGameInstance() : nullptr);
}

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
    bPausedWorld = WouldPauseWorld(); // the page's title says so
    RebuildPage();
    PC->SetShowMouseCursor(true);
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
    const TSharedRef<SWidget> Page = bShowingAccount    ? MakeAccountPage(Focus)
                                     : bShowingControls ? MakeControlsPage(Focus)
                                     : bShowingAudio    ? MakeAudioPage(Focus)
                                     : bShowingDisplay  ? MakeDisplayPage(Focus)
                                                        : MakeMainPage(Focus);

    auto Act = [Self](void (UNexusPauseMenuComponent::*Fn)()) {
        return [Self, Fn]() {
            if (Self.IsValid())
            {
                (Self.Get()->*Fn)();
            }
        };
    };
    auto Go = [Self](void (UNexusPauseMenuComponent::*Fn)(bool)) {
        return [Self, Fn]() {
            if (Self.IsValid())
            {
                (Self.Get()->*Fn)(true);
            }
        };
    };
    const TSharedRef<SVerticalBox> Rail = SNew(SVerticalBox);
    auto Add = [&Rail](TSharedRef<SButton> Button) { Rail->AddSlot().AutoHeight()[Button]; };
    const bool bMain = !bShowingAccount && !bShowingControls && !bShowingAudio && !bShowingDisplay;
    Add(RailButton(LOCTEXT("Resume", "Resume"), bMain, Act(&UNexusPauseMenuComponent::Close)));
    Add(RailButton(LOCTEXT("Avatar", "Avatar"), false, Act(&UNexusPauseMenuComponent::OpenAvatar)));
    Add(RailButton(LOCTEXT("Account", "Account"), bShowingAccount, Go(&UNexusPauseMenuComponent::ShowAccount)));
    Add(RailButton(LOCTEXT("Controls", "Controls"), bShowingControls, Go(&UNexusPauseMenuComponent::ShowControls)));
    Add(RailButton(LOCTEXT("Audio", "Audio"), bShowingAudio, Go(&UNexusPauseMenuComponent::ShowAudio)));
    Add(RailButton(LOCTEXT("Display", "Display"), bShowingDisplay, Go(&UNexusPauseMenuComponent::ShowDisplaySettings)));
    if (CanReturnHome())
    {
        Add(RailButton(FText::Format(LOCTEXT("ReturnHome", "Return to {0}"), GetHomeName()), false, Act(&UNexusPauseMenuComponent::ReturnHome)));
    }
    Rail->AddSlot().FillHeight(1.f)[SNew(SSpacer)];
    Add(RailButton(LOCTEXT("Quit", "Quit"), false, Act(&UNexusPauseMenuComponent::QuitGame), true));

    const TSharedRef<SWidget> Box =
        SNew(SHorizontalBox)
        + SHorizontalBox::Slot().AutoWidth()
        [
            SNew(SBox).WidthOverride(240.f).Padding(FMargin(0.f, 26.f))[Rail]
        ]
        + SHorizontalBox::Slot().AutoWidth()
        [
            SNew(SBox).WidthOverride(1.f)
            [
                SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).BorderBackgroundColor(Hairline())
            ]
        ]
        + SHorizontalBox::Slot().FillWidth(1.f)
        [
            SNew(SBox).Padding(FMargin(36.f))[Page]
        ];
    Menu->SetPage(Box, Focus);

    if (APlayerController* PC = GetPC())
    {
        FInputModeUIOnly Mode;
        Mode.SetWidgetToFocus(Menu->GetFocusTarget());
        Mode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
        PC->SetInputMode(Mode);
    }
}

TSharedRef<SWidget> UNexusPauseMenuComponent::MakeMainPage(TSharedPtr<SWidget>& OutFocus)
{
    TWeakObjectPtr<UNexusPauseMenuComponent> Self(this);
    const UNexusHUDComponent* HUD = GetOwner()->FindComponentByClass<UNexusHUDComponent>();
    const TWeakObjectPtr<const UGameInstance> Game(GetWorld() ? GetWorld()->GetGameInstance() : nullptr);
    const TSharedRef<SButton> ResumeButton = MenuButton(LOCTEXT("Resume", "Resume"), [Self]() { if (Self.IsValid()) Self->Close(); }, ELook::Primary, 15.f, FMargin(16.f, 15.f));
    OutFocus = ResumeButton;
    return SNew(SVerticalBox)
        // Online the world keeps running, so it isn't called paused.
        + SVerticalBox::Slot().AutoHeight()[Title(bPausedWorld ? LOCTEXT("Paused", "Game Paused") : LOCTEXT("MenuTitle", "Menu"))]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 4.f, 0.f, 0.f)[Subtitle(HUD ? HUD->GetLocationText() : FText::GetEmpty())]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 28.f, 0.f, 0.f)
        [
            SNew(SHorizontalBox)
            + SHorizontalBox::Slot().FillWidth(1.f).Padding(0.f, 0.f, 8.f, 0.f)
            [
                StatCard(LOCTEXT("Character", "Character"), InfoText(Self, [](const FPlayerInfo& I) { return FText::Format(LOCTEXT("CharacterV", "{0} · Lv {1}"), I.Name, I.Level); }), Ink())
            ]
            + SHorizontalBox::Slot().FillWidth(1.f).Padding(8.f, 0.f, 0.f, 0.f)
            [
                StatCard(LOCTEXT("Playtime", "Session playtime"), TAttribute<FText>::CreateLambda([Game]() { return PlaytimeText(Game.Get()); }), Ink())
            ]
        ]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 16.f, 0.f, 0.f)
        [
            SNew(SHorizontalBox)
            + SHorizontalBox::Slot().FillWidth(1.f).Padding(0.f, 0.f, 8.f, 0.f)
            [
                StatCard(LOCTEXT("ShardsCard", "Shards"), InfoText(Self, [](const FPlayerInfo& I) { return FText::AsNumber(I.Shards); }), Hex(TEXT("fde68a")), TEXT("diamond"))
            ]
            + SHorizontalBox::Slot().FillWidth(1.f).Padding(8.f, 0.f, 0.f, 0.f)
            [
                StatCard(LOCTEXT("SkillPointsCard", "Skill Points"), InfoText(Self, [](const FPlayerInfo& I) { return FText::Format(LOCTEXT("Unspent", "{0} unspent"), I.SkillPoints); }), Hex(TEXT("c4b5fd")))
            ]
        ]
        + SVerticalBox::Slot().FillHeight(1.f)[SNew(SSpacer)]
        + SVerticalBox::Slot().AutoHeight()[ResumeButton]
        + SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0.f, 10.f, 0.f, 0.f)[Txt(LOCTEXT("EscResume", "Esc to resume"), 11.f, FSlateColor(Faint()))];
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
    const TSharedRef<bool> bCreating = MakeShared<bool>(false);
    auto Submit = [Gate, UrlBox, NameBox, PasswordBox, bCreating]() {
        const bool bNewAccount = *bCreating;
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

    // The board's Sign In / Create Account choice, then one button for the chosen one.
    auto Choice = [bCreating](const FText& Label, bool bCreate) {
        return BareButton([bCreating, bCreate]() { *bCreating = bCreate; }, [bCreating, bCreate, Label](TAttribute<bool> Lit) -> TSharedRef<SWidget> {
            auto Picked = [bCreating, bCreate]() { return *bCreating == bCreate; };
            return Outlined(TAttribute<FSlateColor>::CreateLambda([Picked, Lit]() { return FSlateColor(Picked() ? Cyan() : FLinearColor(1.f, 1.f, 1.f, Lit.Get() ? 0.3f : 0.1f)); }),
                            TAttribute<FSlateColor>::CreateLambda([Picked]() { return FSlateColor(Cyan().CopyWithNewOpacity(Picked() ? 0.08f : 0.f)); }), 8.f, FMargin(10.f, 8.f),
                            SNew(SBox).HAlign(HAlign_Center)
                            [
                                Txt(Label, 13.f, TAttribute<FSlateColor>::CreateLambda([Picked]() { return FSlateColor(Picked() ? Cyan() : Body()); }), true)
                            ]);
        });
    };
    const TSharedRef<SButton> SubmitButton = BareButton(Submit, [bCreating](TAttribute<bool> Lit) -> TSharedRef<SWidget> {
        return SNew(SBorder).BorderImage(Rounded(10.f)).Padding(FMargin(14.f, 12.f)).HAlign(HAlign_Center)
            .BorderBackgroundColor_Lambda([Lit]() { return FSlateColor(Lit.Get() ? Hex(TEXT("5eead4")) : Cyan()); })
            [
                Txt(TAttribute<FText>::CreateLambda([bCreating]() { return *bCreating ? LOCTEXT("SignUp", "Create Account") : LOCTEXT("SignIn", "Sign In"); }), 14.f, FSlateColor(Hex(TEXT("06282b"))), true)
            ];
    });
    SubmitButton->SetEnabled(TAttribute<bool>::CreateLambda([StateIs]() { return !StateIs(ENexusAccountState::SigningIn); }));
    const TSharedRef<SButton> SignOutButton = MenuButton(LOCTEXT("SignOut", "Sign Out"), [Gate]() {
        if (Gate.IsValid())
        {
            Gate->SignOut();
        }
    }, ELook::Danger, 12.5f, FMargin(18.f, 9.f));

    const TAttribute<EVisibility> WhenSignedIn = TAttribute<EVisibility>::CreateLambda([StateIs]() {
        return StateIs(ENexusAccountState::SignedIn) ? EVisibility::Visible : EVisibility::Collapsed;
    });
    const TAttribute<EVisibility> WhenNotSignedIn = TAttribute<EVisibility>::CreateLambda([StateIs]() {
        return StateIs(ENexusAccountState::SignedIn) ? EVisibility::Collapsed : EVisibility::Visible;
    });

    const TSharedRef<SVerticalBox> Box = SNew(SVerticalBox);
    Box->AddSlot().AutoHeight()
    [
        Txt(TAttribute<FText>::CreateLambda([StateIs]() { return StateIs(ENexusAccountState::SignedIn) ? LOCTEXT("SignedInAs", "SIGNED IN AS") : LOCTEXT("AccountCaps", "ACCOUNT"); }),
            10.5f, FSlateColor(Body()), true)
    ];
    Box->AddSlot().AutoHeight().Padding(0.f, 4.f, 0.f, 0.f)
    [
        Txt(TAttribute<FText>::CreateLambda([Gate]() {
                if (!Gate.IsValid())
                {
                    return FText::GetEmpty();
                }
                switch (Gate->GetAccountState())
                {
                case ENexusAccountState::SignedIn:
                    return FText::FromString(Gate->GetAccountName());
                case ENexusAccountState::SigningIn:
                    return LOCTEXT("SigningIn", "Signing in...");
                default:
                    return LOCTEXT("NotSignedIn", "Playing offline");
                }
            }), 22.f, FSlateColor(Ink()), true, true)
    ];
    Box->AddSlot().AutoHeight().Padding(0.f, 14.f, 0.f, 0.f)
    [
        SNew(SBox).Visibility(WhenSignedIn)
        [
            StatCard(LOCTEXT("RealmServer", "Realm server"), TAttribute<FText>::CreateLambda([Gate, Net]() {
                if (Gate.IsValid() && Gate->IsJoining())
                {
                    return LOCTEXT("GettingTicket", "Asking the gateway for a ticket...");
                }
                const ENexusNetState State = Net.IsValid() ? Net->GetState() : ENexusNetState::Offline;
                if (State == ENexusNetState::Connected)
                {
                    return FText::FromString(Net->GetRealm());
                }
                if (State == ENexusNetState::Connecting)
                {
                    return FText::Format(LOCTEXT("Joining", "Joining {0}..."), FText::FromName(Gate.IsValid() ? Gate->GetTicketRealm() : NAME_None));
                }
                return LOCTEXT("NoServer", "Not on a realm server");
            }), Hex(TEXT("5eead4")))
        ]
    ];
    Box->AddSlot().AutoHeight().Padding(0.f, 6.f, 0.f, 0.f)
    [
        SNew(SBox)
        .Visibility_Lambda([Gate]() { return ShownIf(Gate.IsValid() && !Gate->GetLastError().IsEmpty()); })
        [
            Txt(TAttribute<FText>::CreateLambda([Gate]() { return FText::FromString(Gate.IsValid() ? Gate->GetLastError() : FString()); }), 12.f, FSlateColor(Red()), false, true)
        ]
    ];

    const TSharedRef<SVerticalBox> Form = SNew(SVerticalBox).Visibility(WhenNotSignedIn);
    Form->AddSlot().AutoHeight()
    [
        SNew(SHorizontalBox)
        + SHorizontalBox::Slot().FillWidth(1.f).Padding(0.f, 0.f, 4.f, 0.f)[Choice(LOCTEXT("SignIn", "Sign In"), false)]
        + SHorizontalBox::Slot().FillWidth(1.f).Padding(4.f, 0.f, 0.f, 0.f)[Choice(LOCTEXT("SignUp", "Create Account"), true)]
    ];
    auto AddField = [&Form](const FText& Label, const TSharedRef<SWidget>& Widget) {
        Form->AddSlot().AutoHeight().Padding(0.f, 12.f, 0.f, 5.f)[FieldLabel(Label)];
        Form->AddSlot().AutoHeight()[Widget];
    };
    AddField(LOCTEXT("NameLabel", "NAME"), NameBox);
    AddField(LOCTEXT("PasswordLabel", "PASSWORD"), PasswordBox);
    AddField(LOCTEXT("GatewayLabel", "GATEWAY ADDRESS"), UrlBox);
    Form->AddSlot().AutoHeight().Padding(0.f, 18.f, 0.f, 0.f)[SubmitButton];
    Form->AddSlot().AutoHeight().Padding(0.f, 10.f, 0.f, 0.f)
    [
        Txt(LOCTEXT("OfflineNote", "You can keep playing offline without an account. Signing in is only needed for shared realms."), 11.f, FSlateColor(Faint()), false, true)
    ];
    Box->AddSlot().AutoHeight().Padding(0.f, 14.f, 0.f, 0.f)[Form];
    Box->AddSlot().AutoHeight().HAlign(HAlign_Left).Padding(0.f, 16.f, 0.f, 0.f)
    [
        SNew(SBox).Visibility(WhenSignedIn)[SignOutButton]
    ];

    OutFocus = StateIs(ENexusAccountState::SignedIn) ? StaticCastSharedRef<SWidget>(SignOutButton)
                                                     : StaticCastSharedRef<SWidget>(NameBox);
    return Box;
}

TSharedRef<SWidget> UNexusPauseMenuComponent::MakeControlsPage(TSharedPtr<SWidget>& OutFocus)
{
    TWeakObjectPtr<UNexusPauseMenuComponent> Self(this);
    const TSharedRef<SVerticalBox> Box = SNew(SVerticalBox);
    Box->AddSlot().AutoHeight()[Title(LOCTEXT("ControlsTitle", "Controls"))];
    Box->AddSlot().AutoHeight().Padding(0.f, 4.f, 0.f, 0.f)[Subtitle(LOCTEXT("RebindNote", "Rebinding adds a second key; the default one keeps working too."))];

    const TArray<FNexusControlRow> Rows = FNexusInputLabels::Rows(Controls);
    TSharedRef<SScrollBox> List = SNew(SScrollBox).ScrollBarThickness(FVector2D(4.f, 4.f));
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
            const TSharedRef<SNexusKeyCapture> Capture = SNew(SNexusKeyCapture).OnKeyCaptured([Self, Action](FKey NewKey) {
                if (Self.IsValid())
                {
                    Self->SetKeyOverride(Action, NewKey);
                }
            });
            if (!OutFocus.IsValid())
            {
                OutFocus = Capture->GetButton();
            }
            const FText ActionLabel = FNexusInputLabels::ActionName(Action);
            const FNexusControlRow* Row = Rows.FindByPredicate([&ActionLabel](const FNexusControlRow& R) { return R.Action.EqualTo(ActionLabel); });
            auto Override = [Self, Action]() { return Self.IsValid() ? Self->GetOverrideKeyLabel(Action) : FText::GetEmpty(); };
            List->AddSlot()
            [
                SNew(SVerticalBox)
                + SVerticalBox::Slot().AutoHeight().Padding(0.f, 8.f, 10.f, 8.f)
                [
                    SNew(SHorizontalBox)
                    + SHorizontalBox::Slot().FillWidth(0.32f).VAlign(VAlign_Center)
                    [
                        Txt(ActionLabel, 13.f, FSlateColor(Hex(TEXT("dce3eb"))), true)
                    ]
                    + SHorizontalBox::Slot().FillWidth(0.68f).VAlign(VAlign_Center).Padding(8.f, 0.f)
                    [
                        SNew(SVerticalBox)
                        + SVerticalBox::Slot().AutoHeight()[Txt(Row ? Row->Keys : FText::GetEmpty(), 11.5f, FSlateColor(Muted()), false, true)]
                        + SVerticalBox::Slot().AutoHeight()
                        [
                            SNew(SBox).Visibility_Lambda([Override]() { return DrawnIf(!Override().IsEmpty()); })
                            [
                                Txt(TAttribute<FText>::CreateLambda([Override]() { return FText::Format(LOCTEXT("AlsoKey", "+ {0}"), Override()); }), 11.f, FSlateColor(Hex(TEXT("a5f3fc"))))
                            ]
                        ]
                    ]
                    + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
                    [
                        SNew(SBox).Visibility_Lambda([Override]() { return ShownIf(!Override().IsEmpty()); }).Padding(FMargin(0.f, 0.f, 6.f, 0.f))
                        [
                            MenuButton(LOCTEXT("ResetKey", "Reset"), [Self, Action]() { if (Self.IsValid()) Self->ResetKeyOverride(Action); }, ELook::Quiet, 11.f, FMargin(8.f, 4.f))
                        ]
                    ]
                    + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
                    [
                        Capture
                    ]
                ]
                + SVerticalBox::Slot().AutoHeight()[Rule()]
            ];
        }
    }
    Box->AddSlot().FillHeight(1.f).Padding(0.f, 18.f, 0.f, 0.f)[List];
    return Box;
}

TSharedRef<SWidget> UNexusPauseMenuComponent::MakeAudioPage(TSharedPtr<SWidget>& OutFocus)
{
    TWeakObjectPtr<UNexusPauseMenuComponent> Self(this);
    const TSharedRef<SVerticalBox> Box = SNew(SVerticalBox);
    Box->AddSlot().AutoHeight()[Title(LOCTEXT("AudioTitle", "Audio"))];
    Box->AddSlot().AutoHeight().Padding(0.f, 4.f, 0.f, 8.f)[Subtitle(LOCTEXT("AudioSub", "How loud each kind of sound is"))];

    auto AddSlider = [&Box, &OutFocus, Self](const FText& Label, TFunction<float(UNexusPauseMenuComponent*)> Get, TFunction<void(UNexusPauseMenuComponent*, float)> Set) {
        const TAttribute<float> Value = TAttribute<float>::CreateLambda([Self, Get]() { return Self.IsValid() ? Get(Self.Get()) : 1.f; });
        Box->AddSlot().AutoHeight().Padding(0.f, 18.f, 0.f, 0.f)
        [
            SliderRow(Label, Value, TAttribute<FText>::CreateLambda([Value]() { return AsPercent(Value.Get()); }),
                      [Self, Set](float V) { if (Self.IsValid()) Set(Self.Get(), V); }, OutFocus.IsValid() ? nullptr : &OutFocus)
        ];
    };
    AddSlider(LOCTEXT("Master", "Master"), [](UNexusPauseMenuComponent* M) { return M->MasterVolume; },
             [](UNexusPauseMenuComponent* M, float V) { M->SetMasterVolume(V); });
    AddSlider(LOCTEXT("Music", "Music"), [](UNexusPauseMenuComponent* M) { return M->MusicVolume; },
             [](UNexusPauseMenuComponent* M, float V) { M->SetMusicVolume(V); });
    AddSlider(LOCTEXT("SFX", "Effects"), [](UNexusPauseMenuComponent* M) { return M->SfxVolume; },
             [](UNexusPauseMenuComponent* M, float V) { M->SetSfxVolume(V); });
    AddSlider(LOCTEXT("Voice", "Voice"), [](UNexusPauseMenuComponent* M) { return M->VoiceVolume; },
             [](UNexusPauseMenuComponent* M, float V) { M->SetVoiceVolume(V); });

    return Box;
}

TSharedRef<SWidget> UNexusPauseMenuComponent::MakeDisplayPage(TSharedPtr<SWidget>& OutFocus)
{
    TWeakObjectPtr<UNexusPauseMenuComponent> Self(this);
    const TSharedRef<SVerticalBox> Box = SNew(SVerticalBox);
    Box->AddSlot().AutoHeight()[Title(LOCTEXT("DisplayTitle", "Display"))];

    Box->AddSlot().AutoHeight().Padding(0.f, 4.f, 0.f, 26.f)[Subtitle(LOCTEXT("DisplaySub", "Size and readability of the interface"))];
    Box->AddSlot().AutoHeight()
    [
        SliderRow(LOCTEXT("HudScale", "HUD scale"),
                  TAttribute<float>::CreateLambda([Self]() { return ((Self.IsValid() ? Self->HudScale : 1.f) - 0.75f) / 0.75f; }),
                  TAttribute<FText>::CreateLambda([Self]() { return AsPercent(Self.IsValid() ? Self->HudScale : 1.f); }),
                  [Self](float V) { if (Self.IsValid()) Self->HudScale = 0.75f + V * 0.75f; }, &OutFocus)
    ];
    Box->AddSlot().AutoHeight().Padding(0.f, 26.f, 0.f, 0.f)
    [
        ToggleRow(LOCTEXT("Colorblind", "Colorblind-safe palette"), LOCTEXT("ColorblindHelp", "Blue and orange in place of cyan and red on the crosshair"),
                  TAttribute<bool>::CreateLambda([Self]() { return Self.IsValid() && Self->bColorblindPalette; }),
                  [Self](bool bOn) { if (Self.IsValid()) Self->bColorblindPalette = bOn; })
    ];
    Box->AddSlot().AutoHeight().Padding(0.f, 20.f, 0.f, 0.f)
    [
        ToggleRow(LOCTEXT("ReduceMotion", "Reduce motion"), LOCTEXT("ReduceMotionHelp", "Skips the level-up and milestone banners"),
                  TAttribute<bool>::CreateLambda([Self]() { return Self.IsValid() && Self->bReduceMotion; }),
                  [Self](bool bOn) { if (Self.IsValid()) Self->bReduceMotion = bOn; })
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
