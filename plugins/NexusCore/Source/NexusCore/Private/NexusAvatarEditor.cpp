#include "NexusAvatarEditor.h"

#include "Framework/Application/SlateApplication.h"
#include "NexusAvatarComponent.h"
#include "NexusUIWidgets.h"
#include "Widgets/Layout/SSpacer.h"
#include "Widgets/Layout/SWrapBox.h"

#define LOCTEXT_NAMESPACE "NexusAvatarEditor"

namespace
{
using namespace NexusUI;

/** The board's accent for this screen. */
FLinearColor Fuchsia() { return Hex(TEXT("e879f9")); }

TSharedRef<SWidget> Section(const FText& Title, TSharedRef<SWidget> Content)
{
    return SNew(SVerticalBox)
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 8.f)[Txt(Title, 10.5f, FSlateColor(Body()))]
        + SVerticalBox::Slot().AutoHeight()[Content];
}
} // namespace

FNexusAvatarAppearance SNexusAvatarEditor::Current() const
{
    const UNexusAvatarComponent* A = Avatar.Get();
    return A ? A->GetAppearance() : FNexusAvatarAppearance();
}

void SNexusAvatarEditor::Change(const FEdit& Edit)
{
    if (UNexusAvatarComponent* A = Avatar.Get())
    {
        FNexusAvatarAppearance Next = A->GetAppearance();
        Edit(Next);
        A->SetAppearance(Next);
    }
}

TSharedRef<SWidget> SNexusAvatarEditor::ChoiceButton(const FText& Label, TFunction<bool(const FNexusAvatarAppearance&)> IsSelected, FEdit Edit)
{
    const TSharedRef<SButton> Button = BareButton([this, Edit]() { Change(Edit); }, [this, IsSelected, Label](TAttribute<bool> Lit) -> TSharedRef<SWidget> {
        auto Picked = [this, IsSelected]() { return IsSelected(Current()); };
        return Outlined(TAttribute<FSlateColor>::CreateLambda([Picked, Lit]() { return FSlateColor(Picked() ? Fuchsia() : FLinearColor(1.f, 1.f, 1.f, Lit.Get() ? 0.4f : 0.1f)); }),
                        TAttribute<FSlateColor>::CreateLambda([Picked]() { return FSlateColor(Fuchsia().CopyWithNewOpacity(Picked() ? 0.1f : 0.f)); }), 8.f, FMargin(6.f, 9.f),
                        SNew(SBox).HAlign(HAlign_Center)
                        [
                            Txt(Label, 12.5f, TAttribute<FSlateColor>::CreateLambda([Picked]() { return FSlateColor(Picked() ? Ink() : Body()); }), true)
                        ]);
    });
    if (!FirstButton.IsValid())
    {
        FirstButton = Button;
    }
    return Button;
}

template <typename E>
TSharedRef<SWidget> SNexusAvatarEditor::EnumRow(E FNexusAvatarAppearance::*Field, std::initializer_list<TPair<E, FText>> Options)
{
    TSharedRef<SHorizontalBox> Row = SNew(SHorizontalBox);
    for (const TPair<E, FText>& Option : Options)
    {
        const E Value = Option.Key;
        Row->AddSlot().FillWidth(1.f).Padding(Row->NumSlots() > 0 ? 8.f : 0.f, 0.f, 0.f, 0.f)
        [
            ChoiceButton(Option.Value, [Field, Value](const FNexusAvatarAppearance& A) { return A.*Field == Value; },
                         [Field, Value](FNexusAvatarAppearance& A) { A.*Field = Value; })
        ];
    }
    return Row;
}

TSharedRef<SWidget> SNexusAvatarEditor::ColorRow(FLinearColor FNexusAvatarAppearance::*Field)
{
    // Round swatches; the picked one has a ring in its own colour.
    TSharedRef<SWrapBox> Row = SNew(SWrapBox).UseAllottedSize(true);
    for (const FLinearColor& Color : FNexusAvatarAppearance::Palette())
    {
        Row->AddSlot().Padding(0.f, 0.f, 2.f, 2.f)
        [
            BareButton([this, Field, Color]() { Change([Field, Color](FNexusAvatarAppearance& A) { A.*Field = Color; }); },
                       [this, Field, Color](TAttribute<bool> Lit) -> TSharedRef<SWidget> {
                           return SNew(SBox).WidthOverride(28.f).HeightOverride(28.f)
                           [
                               SNew(SOverlay)
                               + SOverlay::Slot()
                               [
                                   SNew(SRing).Size(28.f).Thickness(2.f).Color_Lambda([this, Field, Color, Lit]() {
                                       return (Current().*Field).Equals(Color, 1e-3f) ? FMath::Lerp(Color, FLinearColor::White, 0.35f).CopyWithNewOpacity(1.f)
                                                                                      : FLinearColor(1.f, 1.f, 1.f, Lit.Get() ? 0.6f : 0.f);
                                   })
                               ]
                               + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
                               [
                                   SNew(SBox).WidthOverride(20.f).HeightOverride(20.f)
                                   [
                                       SNew(SBorder).BorderImage(Rounded(10.f)).BorderBackgroundColor(FLinearColor(1.f, 1.f, 1.f, 0.25f)).Padding(1.f)
                                       [
                                           SNew(SBorder).BorderImage(Rounded(9.f)).BorderBackgroundColor(Color)
                                       ]
                                   ]
                               ]
                           ];
                       })
        ];
    }
    return Row;
}

void SNexusAvatarEditor::Construct(const FArguments& Args)
{
    Avatar = Args._Avatar;

    using A = FNexusAvatarAppearance;
    auto Turn = [this](float Degrees) {
        return [this, Degrees]() {
            if (UNexusAvatarComponent* Av = Avatar.Get())
            {
                Av->TurnEditorView(Degrees);
            }
        };
    };
    auto Column = [](float Width, TSharedRef<SWidget> Content) {
        return SNew(SBox).WidthOverride(Width)[Panel(Content, FSlateColor(Hairline()), FMargin(18.f))];
    };
    constexpr float Gap = 18.f;

    const TSharedRef<SWidget> Left =
        SNew(SVerticalBox)
        + SVerticalBox::Slot().AutoHeight()
        [
            Section(LOCTEXT("Body", "BASE MESH"), EnumRow(&A::Body, {{ENexusAvatarBody::Manny, LOCTEXT("Manny", "Manny")}, {ENexusAvatarBody::Quinn, LOCTEXT("Quinn", "Quinn")}}))
        ]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, Gap, 0.f, 0.f)
        [
            SliderRow(LOCTEXT("Height", "Height"),
                      TAttribute<float>::CreateLambda([this]() { return (Current().Height - A::MinHeight) / (A::MaxHeight - A::MinHeight); }),
                      TAttribute<FText>::CreateLambda([this]() {
                          FNumberFormattingOptions Two;
                          Two.SetMinimumFractionalDigits(2).SetMaximumFractionalDigits(2);
                          return FText::Format(LOCTEXT("HeightValue", "{0}×"), FText::AsNumber(Current().Height, &Two));
                      }),
                      [this](float V) { Change([V](A& Ap) { Ap.Height = FMath::RoundToFloat(FMath::Lerp(A::MinHeight, A::MaxHeight, V) * 100.f) / 100.f; }); },
                      nullptr, Fuchsia())
        ]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, Gap, 0.f, 0.f)
        [
            Section(LOCTEXT("Finish", "FINISH"),
                    EnumRow(&A::Finish, {{ENexusAvatarFinish::Matte, LOCTEXT("Matte", "Matte")}, {ENexusAvatarFinish::Metallic, LOCTEXT("Metallic", "Metallic")}}))
        ]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, Gap, 0.f, 0.f)
        [
            Txt(LOCTEXT("SaveNote", "Changes apply at once and are saved when you close. Your look follows you between realms, and other players see it."), 11.f,
                FSlateColor(Faint()), false, true)
        ];

    const TSharedRef<SWidget> Right =
        SNew(SVerticalBox)
        + SVerticalBox::Slot().AutoHeight()[Section(LOCTEXT("Suit", "SUIT COLOR"), ColorRow(&A::SuitColor))]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, Gap, 0.f, 0.f)[Section(LOCTEXT("Trim", "TRIM"), ColorRow(&A::TrimColor))]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, Gap, 0.f, 0.f)[Section(LOCTEXT("Accent", "ACCENT"), ColorRow(&A::AccentColor))]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, Gap, 0.f, 0.f)[Rule()]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, Gap, 0.f, 0.f)
        [
            Section(LOCTEXT("Headgear", "HEADGEAR"), EnumRow(&A::Headgear, {{ENexusAvatarHeadgear::None, LOCTEXT("None", "None")},
                                                                            {ENexusAvatarHeadgear::Helmet, LOCTEXT("Helmet", "Helmet")},
                                                                            {ENexusAvatarHeadgear::Antenna, LOCTEXT("Antenna", "Antenna")}}))
        ]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, Gap, 0.f, 0.f)
        [
            Section(LOCTEXT("Backpack", "BACKPACK"), EnumRow(&A::Backpack, {{ENexusAvatarBackpack::None, LOCTEXT("NoPack", "None")},
                                                                            {ENexusAvatarBackpack::Pack, LOCTEXT("Pack", "Pack")},
                                                                            {ENexusAvatarBackpack::Jetpack, LOCTEXT("Jetpack", "Jetpack")}}))
        ]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, Gap + 4.f, 0.f, 0.f)
        [
            MenuButton(LOCTEXT("Randomise", "Randomise"), [this]() {
                FRandomStream Stream(FPlatformTime::Cycles());
                const FNexusAvatarAppearance Random = FNexusAvatarAppearance::Random(Stream);
                Change([Random](A& Ap) { Ap = Random; });
            })
        ];

    // The middle stays clear: the camera has swung round to face the avatar there.
    ChildSlot
    [
        Screen(SNew(SSpacer),
            SNew(SOverlay)
            + SOverlay::Slot().HAlign(HAlign_Fill).VAlign(VAlign_Top)
            [
                SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).BorderBackgroundColor(Hex(TEXT("0a0d12"), 0.9f)).Padding(FMargin(32.f, 18.f))
                [
                    SNew(SHorizontalBox)
                    + SHorizontalBox::Slot().FillWidth(1.f)
                    [
                        SNew(SVerticalBox)
                        + SVerticalBox::Slot().AutoHeight()[Txt(LOCTEXT("Kicker", "AVATAR"), 11.f, FSlateColor(Fuchsia()), true)]
                        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 2.f, 0.f, 0.f)[Txt(LOCTEXT("Title", "Appearance Editor"), 22.f, FSlateColor(Ink()), true)]
                    ]
                    + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 0.f, 16.f, 0.f)
                    [
                        Txt(LOCTEXT("Hint", "Esc or P to close"), 11.f, FSlateColor(Faint()))
                    ]
                    + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
                    [
                        MenuButton(LOCTEXT("Done", "Apply & Close"), [this]() {
                            if (UNexusAvatarComponent* Av = Avatar.Get())
                            {
                                Av->CloseEditor();
                            }
                        }, ELook::Primary, 13.f, FMargin(22.f, 11.f))
                    ]
                ]
            ]
            + SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Top).Padding(32.f, 108.f, 0.f, 0.f)[Column(300.f, Left)]
            + SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Top).Padding(0.f, 108.f, 32.f, 0.f)[Column(340.f, Right)]
            + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Bottom).Padding(0.f, 0.f, 0.f, 28.f)
            [
                SNew(SHorizontalBox)
                + SHorizontalBox::Slot().AutoWidth()[MenuButton(LOCTEXT("TurnLeft", "Turn left"), Turn(-30.f), ELook::Quiet, 12.f, FMargin(14.f, 8.f))]
                + SHorizontalBox::Slot().AutoWidth().Padding(10.f, 0.f, 0.f, 0.f)[MenuButton(LOCTEXT("TurnRight", "Turn right"), Turn(30.f), ELook::Quiet, 12.f, FMargin(14.f, 8.f))]
            ])
    ];
}

TSharedRef<SWidget> SNexusAvatarEditor::GetFocusTarget() const
{
    return FirstButton.IsValid() ? StaticCastSharedRef<SWidget>(FirstButton.ToSharedRef())
                                 : ConstCastSharedRef<SWidget>(AsShared());
}

FReply SNexusAvatarEditor::OnKeyDown(const FGeometry& Geometry, const FKeyEvent& KeyEvent)
{
    const FKey Key = KeyEvent.GetKey();
    if (Key == EKeys::Escape || Key == EKeys::P || Key == EKeys::Gamepad_FaceButton_Right ||
        Key == EKeys::Gamepad_Special_Left)
    {
        if (UNexusAvatarComponent* A = Avatar.Get())
        {
            A->CloseEditor();
        }
        return FReply::Handled();
    }
    return SCompoundWidget::OnKeyDown(Geometry, KeyEvent);
}

#undef LOCTEXT_NAMESPACE
