#include "NexusAvatarEditor.h"

#include "Framework/Application/SlateApplication.h"
#include "NexusAvatarComponent.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Colors/SColorBlock.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SSlider.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SWrapBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "NexusAvatarEditor"

namespace
{
const FLinearColor PanelColor(0.02f, 0.025f, 0.035f, 0.85f);
const FLinearColor Selected(0.0f, 0.75f, 0.85f);
const FLinearColor Unselected(0.18f, 0.2f, 0.24f);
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

TSharedRef<SWidget> SNexusAvatarEditor::Heading(const FText& Text) const
{
    return SNew(STextBlock)
        .Text(Text)
        .Font(FCoreStyle::GetDefaultFontStyle("Bold", 12))
        .ColorAndOpacity(FLinearColor(0.7f, 0.8f, 0.9f));
}

TSharedRef<SWidget> SNexusAvatarEditor::ChoiceButton(const FText& Label,
                                                     TFunction<bool(const FNexusAvatarAppearance&)> IsSelected, FEdit Edit)
{
    TSharedRef<SButton> Button =
        SNew(SButton)
            .ButtonColorAndOpacity_Lambda([this, IsSelected]() { return IsSelected(Current()) ? Selected : Unselected; })
            .ContentPadding(FMargin(12.f, 6.f))
            .OnClicked_Lambda([this, Edit]() {
                Change(Edit);
                return FReply::Handled();
            })
            [
                SNew(STextBlock).Text(Label).Font(FCoreStyle::GetDefaultFontStyle("Regular", 12))
                    .ColorAndOpacity(FLinearColor::White)
            ];
    if (!FirstButton.IsValid())
    {
        FirstButton = Button;
    }
    return Button;
}

template <typename E>
TSharedRef<SWidget> SNexusAvatarEditor::EnumRow(E FNexusAvatarAppearance::*Field,
                                                std::initializer_list<TPair<E, FText>> Options)
{
    TSharedRef<SHorizontalBox> Row = SNew(SHorizontalBox);
    for (const TPair<E, FText>& Option : Options)
    {
        const E Value = Option.Key;
        Row->AddSlot().AutoWidth().Padding(0.f, 0.f, 6.f, 0.f)
        [
            ChoiceButton(Option.Value, [Field, Value](const FNexusAvatarAppearance& A) { return A.*Field == Value; },
                         [Field, Value](FNexusAvatarAppearance& A) { A.*Field = Value; })
        ];
    }
    return Row;
}

TSharedRef<SWidget> SNexusAvatarEditor::ColorRow(FLinearColor FNexusAvatarAppearance::*Field)
{
    TSharedRef<SWrapBox> Row = SNew(SWrapBox).UseAllottedSize(true);
    for (const FLinearColor& Color : FNexusAvatarAppearance::Palette())
    {
        Row->AddSlot().Padding(0.f, 0.f, 5.f, 5.f)
        [
            SNew(SButton)
                .ContentPadding(FMargin(3.f))
                .ButtonColorAndOpacity_Lambda([this, Field, Color]() {
                    return (Current().*Field).Equals(Color, 1e-3f) ? FLinearColor::White : Unselected;
                })
                .OnClicked_Lambda([this, Field, Color]() {
                    Change([Field, Color](FNexusAvatarAppearance& A) { A.*Field = Color; });
                    return FReply::Handled();
                })
                [
                    SNew(SBox).WidthOverride(24.f).HeightOverride(24.f)
                    [
                        SNew(SColorBlock).Color(Color)
                    ]
                ]
        ];
    }
    return Row;
}

void SNexusAvatarEditor::Construct(const FArguments& Args)
{
    Avatar = Args._Avatar;

    using A = FNexusAvatarAppearance;
    auto Section = [this](const FText& Title, TSharedRef<SWidget> Body) {
        return SNew(SVerticalBox)
            + SVerticalBox::Slot().AutoHeight().Padding(0.f, 10.f, 0.f, 4.f)[Heading(Title)]
            + SVerticalBox::Slot().AutoHeight()[Body];
    };

    ChildSlot.HAlign(HAlign_Right).VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 48.f, 0.f))
    [
        SNew(SBox).WidthOverride(360.f)
        [
            SNew(SBorder)
                .BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
                .BorderBackgroundColor(PanelColor)
                .Padding(FMargin(20.f, 16.f))
            [
                SNew(SVerticalBox)
                + SVerticalBox::Slot().AutoHeight()
                [
                    SNew(STextBlock).Text(LOCTEXT("Title", "Avatar"))
                        .Font(FCoreStyle::GetDefaultFontStyle("Bold", 22)).ColorAndOpacity(FLinearColor::White)
                ]
                + SVerticalBox::Slot().AutoHeight()
                [
                    Section(LOCTEXT("Body", "Body"),
                            EnumRow(&A::Body, {{ENexusAvatarBody::Manny, LOCTEXT("Manny", "Manny")},
                                               {ENexusAvatarBody::Quinn, LOCTEXT("Quinn", "Quinn")}}))
                ]
                + SVerticalBox::Slot().AutoHeight()[Section(LOCTEXT("Suit", "Suit"), ColorRow(&A::SuitColor))]
                + SVerticalBox::Slot().AutoHeight()[Section(LOCTEXT("Trim", "Trim"), ColorRow(&A::TrimColor))]
                + SVerticalBox::Slot().AutoHeight()[Section(LOCTEXT("Accent", "Accent"), ColorRow(&A::AccentColor))]
                + SVerticalBox::Slot().AutoHeight()
                [
                    Section(LOCTEXT("Finish", "Finish"),
                            EnumRow(&A::Finish, {{ENexusAvatarFinish::Matte, LOCTEXT("Matte", "Matte")},
                                                 {ENexusAvatarFinish::Metallic, LOCTEXT("Metallic", "Metallic")}}))
                ]
                + SVerticalBox::Slot().AutoHeight()
                [
                    Section(LOCTEXT("Height", "Height"),
                            SNew(SSlider)
                                .MinValue(A::MinHeight)
                                .MaxValue(A::MaxHeight)
                                .StepSize(0.01f)
                                .Value_Lambda([this]() { return Current().Height; })
                                .OnValueChanged_Lambda([this](float Value) {
                                    Change([Value](A& Ap) { Ap.Height = Value; });
                                }))
                ]
                + SVerticalBox::Slot().AutoHeight()
                [
                    Section(LOCTEXT("Headgear", "Headgear"),
                            EnumRow(&A::Headgear, {{ENexusAvatarHeadgear::None, LOCTEXT("None", "None")},
                                                   {ENexusAvatarHeadgear::Helmet, LOCTEXT("Helmet", "Helmet")},
                                                   {ENexusAvatarHeadgear::Antenna, LOCTEXT("Antenna", "Antenna")}}))
                ]
                + SVerticalBox::Slot().AutoHeight()
                [
                    Section(LOCTEXT("Backpack", "Backpack"),
                            EnumRow(&A::Backpack, {{ENexusAvatarBackpack::None, LOCTEXT("NoPack", "None")},
                                                   {ENexusAvatarBackpack::Pack, LOCTEXT("Pack", "Pack")},
                                                   {ENexusAvatarBackpack::Jetpack, LOCTEXT("Jetpack", "Jetpack")}}))
                ]
                + SVerticalBox::Slot().AutoHeight().Padding(0.f, 18.f, 0.f, 0.f)
                [
                    SNew(SHorizontalBox)
                    + SHorizontalBox::Slot().AutoWidth().Padding(0.f, 0.f, 8.f, 0.f)
                    [
                        SNew(SButton)
                            .ContentPadding(FMargin(14.f, 8.f))
                            .OnClicked_Lambda([this]() {
                                FRandomStream Stream(FPlatformTime::Cycles());
                                const FNexusAvatarAppearance Random = FNexusAvatarAppearance::Random(Stream);
                                Change([Random](A& Ap) { Ap = Random; });
                                return FReply::Handled();
                            })
                            [
                                SNew(STextBlock).Text(LOCTEXT("Randomise", "Randomise"))
                                    .Font(FCoreStyle::GetDefaultFontStyle("Regular", 12))
                            ]
                    ]
                    + SHorizontalBox::Slot().AutoWidth()
                    [
                        SNew(SButton)
                            .ButtonColorAndOpacity(Selected)
                            .ContentPadding(FMargin(22.f, 8.f))
                            .OnClicked_Lambda([this]() {
                                if (UNexusAvatarComponent* Av = Avatar.Get())
                                {
                                    Av->CloseEditor();
                                }
                                return FReply::Handled();
                            })
                            [
                                SNew(STextBlock).Text(LOCTEXT("Done", "Done"))
                                    .Font(FCoreStyle::GetDefaultFontStyle("Bold", 12))
                                    .ColorAndOpacity(FLinearColor::White)
                            ]
                    ]
                ]
                + SVerticalBox::Slot().AutoHeight().Padding(0.f, 10.f, 0.f, 0.f)
                [
                    SNew(STextBlock).Text(LOCTEXT("Hint", "Esc or P to close. Your look is saved."))
                        .Font(FCoreStyle::GetDefaultFontStyle("Italic", 10))
                        .ColorAndOpacity(FLinearColor(0.55f, 0.6f, 0.65f))
                ]
            ]
        ]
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
