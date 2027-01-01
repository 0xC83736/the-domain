#pragma once

// The pieces the UI boards share beyond NexusUIStyle.h's cards and buttons:
// line icons, progress rings and bars, the full-screen board canvas, the HUD
// layer, and the player's real numbers (level, XP, Shards, skill points)
// every panel shows.

#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "NexusGatewaySubsystem.h"
#include "NexusHUDComponent.h"
#include "NexusLevelXPComponent.h"
#include "NexusPauseMenuComponent.h"
#include "NexusSkillTreeComponent.h"
#include "NexusUIStyle.h"
#include "Rendering/DrawElements.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SSlider.h"
#include "Widgets/Layout/SDPIScaler.h"
#include "Widgets/Layout/SScaleBox.h"
#include "Widgets/SLeafWidget.h"
#include "Widgets/SOverlay.h"

namespace NexusUI
{
/** The boards are drawn this tall; HUD and panels are laid out in the boards' own pixels and scaled to the window. */
constexpr float BoardHeight = 900.f;

inline EVisibility ShownIf(bool bShown) { return bShown ? EVisibility::Visible : EVisibility::Collapsed; }
inline EVisibility DrawnIf(bool bShown) { return bShown ? EVisibility::HitTestInvisible : EVisibility::Collapsed; }

/** One of Resources/UI/Icons at Size; white, so tint it. */
inline const FSlateBrush* IconBrush(const TCHAR* Name, float Size)
{
    static TMap<FString, TSharedPtr<FSlateBrush>>& Brushes = *new TMap<FString, TSharedPtr<FSlateBrush>>();
    TSharedPtr<FSlateBrush>& Brush = Brushes.FindOrAdd(FString::Printf(TEXT("%s@%d"), Name, FMath::RoundToInt(Size * 10.f)));
    if (!Brush.IsValid())
    {
        Brush = MakeShared<FSlateVectorImageBrush>(ResourceDir() / TEXT("Icons") / FString(Name) + TEXT(".svg"), FVector2D(Size, Size));
    }
    return Brush.Get();
}

inline TSharedRef<SWidget> Icon(const TCHAR* Name, float Size, TAttribute<FSlateColor> Color)
{
    return SNew(SImage).Image(IconBrush(Name, Size)).ColorAndOpacity(Color);
}

/** Content drawn at a live opacity. */
inline TSharedRef<SWidget> Faded(TAttribute<float> Opacity, TSharedRef<SWidget> Content)
{
    return SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("NoBorder")).Padding(0.f)
        .ColorAndOpacity_Lambda([Opacity]() { return FLinearColor(1.f, 1.f, 1.f, Opacity.Get()); })
        [
            Content
        ];
}

/** A circular outline: a faint track with Fraction of it (clockwise from the top) in Color, optionally dashed. */
class SRing : public SLeafWidget
{
public:
    SLATE_BEGIN_ARGS(SRing) : _Fraction(1.f), _Color(FLinearColor::White), _Track(FLinearColor::Transparent), _Thickness(2.f), _Size(40.f), _Dashed(false) {}
    SLATE_ATTRIBUTE(float, Fraction)
    SLATE_ATTRIBUTE(FLinearColor, Color)
    SLATE_ARGUMENT(FLinearColor, Track)
    SLATE_ARGUMENT(float, Thickness)
    SLATE_ARGUMENT(float, Size)
    SLATE_ATTRIBUTE(bool, Dashed)
    SLATE_END_ARGS()

    void Construct(const FArguments& Args)
    {
        Fraction = Args._Fraction;
        Color = Args._Color;
        Track = Args._Track;
        Thickness = Args._Thickness;
        Size = Args._Size;
        Dashed = Args._Dashed;
    }

    virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(Size, Size); }

    virtual int32 OnPaint(const FPaintArgs&, const FGeometry& Geometry, const FSlateRect&, FSlateWindowElementList& Out, int32 Layer,
                          const FWidgetStyle& Style, bool) const override
    {
        const FVector2D Mid = FVector2D(Geometry.GetLocalSize()) * 0.5;
        const double Radius = FMath::Min(Mid.X, Mid.Y) - Thickness * 0.5;
        auto Arc = [&](float From, float To, const FLinearColor& C, int32 L) {
            const int32 Steps = FMath::Max(2, FMath::CeilToInt((To - From) * 64.f));
            TArray<FVector2D> Points;
            Points.Reserve(Steps + 1);
            for (int32 I = 0; I <= Steps; ++I)
            {
                const double Angle = 2.0 * UE_DOUBLE_PI * FMath::Lerp(double(From), double(To), double(I) / Steps);
                Points.Add(Mid + FVector2D(FMath::Sin(Angle), -FMath::Cos(Angle)) * Radius);
            }
            FSlateDrawElement::MakeLines(Out, L, Geometry.ToPaintGeometry(), Points, ESlateDrawEffect::None,
                                         C * Style.GetColorAndOpacityTint(), true, Thickness);
        };
        if (Track.A > 0.f)
        {
            Arc(0.f, 1.f, Track, Layer);
        }
        const float To = FMath::Clamp(Fraction.Get(), 0.f, 1.f);
        const FLinearColor C = Color.Get();
        if (Dashed.Get())
        {
            constexpr int32 Dashes = 16;
            for (int32 I = 0; I < Dashes; ++I)
            {
                Arc(float(I) / Dashes, (float(I) + 0.55f) / Dashes, C, Layer + 1);
            }
        }
        else if (To > 0.f)
        {
            Arc(0.f, To, C, Layer + 1);
        }
        return Layer + 1;
    }

private:
    TAttribute<float> Fraction;
    TAttribute<FLinearColor> Color;
    FLinearColor Track;
    float Thickness = 2.f;
    float Size = 40.f;
    TAttribute<bool> Dashed;
};

/** A rounded progress bar as wide as its slot. */
class SBar : public SLeafWidget
{
public:
    SLATE_BEGIN_ARGS(SBar) : _Fraction(0.f), _Color(FLinearColor::White), _Height(4.f), _Width(0.f) {}
    SLATE_ATTRIBUTE(float, Fraction)
    SLATE_ATTRIBUTE(FLinearColor, Color)
    SLATE_ARGUMENT(float, Height)
    SLATE_ARGUMENT(float, Width)
    SLATE_END_ARGS()

    void Construct(const FArguments& Args)
    {
        Fraction = Args._Fraction;
        Color = Args._Color;
        BarSize = FVector2D(Args._Width, Args._Height);
    }

    virtual FVector2D ComputeDesiredSize(float) const override { return BarSize; }

    virtual int32 OnPaint(const FPaintArgs&, const FGeometry& Geometry, const FSlateRect&, FSlateWindowElementList& Out, int32 Layer,
                          const FWidgetStyle& Style, bool) const override
    {
        const FVector2f Full(Geometry.GetLocalSize());
        const FSlateBrush* Brush = Rounded(FMath::Max(1.f, float(BarSize.Y) * 0.5f));
        const FLinearColor Tint = Style.GetColorAndOpacityTint();
        FSlateDrawElement::MakeBox(Out, Layer, Geometry.ToPaintGeometry(), Brush, ESlateDrawEffect::None, FLinearColor(1.f, 1.f, 1.f, 0.14f) * Tint);
        const float Filled = Full.X * FMath::Clamp(Fraction.Get(), 0.f, 1.f);
        if (Filled >= 1.f)
        {
            FSlateDrawElement::MakeBox(Out, Layer + 1, Geometry.ToPaintGeometry(FVector2f(Filled, Full.Y), FSlateLayoutTransform()), Brush,
                                       ESlateDrawEffect::None, Color.Get() * Tint);
        }
        return Layer + 1;
    }

private:
    TAttribute<float> Fraction;
    TAttribute<FLinearColor> Color;
    FVector2D BarSize = FVector2D::ZeroVector;
};

/** The boards' near-black page, with the faint cyan and violet glows from its corners. */
class SBoardBackground : public SLeafWidget
{
public:
    SLATE_BEGIN_ARGS(SBoardBackground) {}
    SLATE_ARGUMENT(FLinearColor, Glow)
    SLATE_END_ARGS()

    void Construct(const FArguments& Args) { Glow = Args._Glow; }

    virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D::ZeroVector; }

    virtual int32 OnPaint(const FPaintArgs&, const FGeometry& Geometry, const FSlateRect&, FSlateWindowElementList& Out, int32 Layer,
                          const FWidgetStyle&, bool) const override
    {
        const FVector2D Size(Geometry.GetLocalSize());
        FSlateDrawElement::MakeBox(Out, Layer, Geometry.ToPaintGeometry(), FCoreStyle::Get().GetBrush("WhiteBrush"), ESlateDrawEffect::None,
                                   Hex(TEXT("090b10")));
        auto Wash = [&](const FLinearColor& Left, const FLinearColor& Right) {
            FSlateDrawElement::MakeGradient(Out, Layer + 1, Geometry.ToPaintGeometry(),
                                            {FSlateGradientStop(FVector2D::ZeroVector, Left), FSlateGradientStop(FVector2D(Size.X * 0.5, 0.0), FLinearColor::Transparent),
                                             FSlateGradientStop(Size, Right)},
                                            Orient_Vertical, ESlateDrawEffect::None);
        };
        Wash(Violet().CopyWithNewOpacity(0.035f), Glow.CopyWithNewOpacity(0.05f));
        return Layer + 1;
    }

private:
    FLinearColor Glow = Cyan();
};

/** The window's width in board pixels: 1440 on the boards' own 16:10, wider on wider screens, never narrower. */
inline float BoardWidth()
{
    FVector2D Pixels(1440.0, 900.0);
    if (GEngine && GEngine->GameViewport)
    {
        GEngine->GameViewport->GetViewportSize(Pixels);
    }
    return Pixels.Y > 1.0 ? FMath::Max(1440.f, BoardHeight * float(Pixels.X / Pixels.Y)) : 1440.f;
}

/** Content laid out in board pixels, scaled to fill the window over Background. */
inline TSharedRef<SWidget> Screen(TSharedRef<SWidget> Background, TSharedRef<SWidget> Content)
{
    return SNew(SOverlay)
        + SOverlay::Slot()
        [
            // Swallows clicks, so nothing reaches the game behind an open panel.
            SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("NoBorder")).Padding(0.f)
            .OnMouseButtonDown_Lambda([](const FGeometry&, const FPointerEvent&) { return FReply::Handled(); })
            [
                Background
            ]
        ]
        + SOverlay::Slot()
        [
            SNew(SScaleBox).Stretch(EStretch::ScaleToFit)
            [
                SNew(SBox).HeightOverride(BoardHeight).WidthOverride_Lambda([]() { return FOptionalSize(BoardWidth()); })
                [
                    Content
                ]
            ]
        ];
}

/** Whether HUD-layer widgets should draw: not behind the menu, the avatar editor or an open panel. */
inline bool IsHUDShown(const AActor* Owner)
{
    const UNexusHUDComponent* HUD = Owner ? Owner->FindComponentByClass<UNexusHUDComponent>() : nullptr;
    return !HUD || HUD->IsHUDVisible();
}

/** Content laid out in board pixels over the whole window, times the Display page's HUD Scale. */
inline TSharedRef<SWidget> HudLayer(TWeakObjectPtr<const UActorComponent> Self, TSharedRef<SWidget> Content)
{
    return SNew(SDPIScaler)
        .DPIScale_Lambda([Self]() {
            const AActor* Owner = Self.IsValid() ? Self->GetOwner() : nullptr;
            const UNexusPauseMenuComponent* Menu = Owner ? Owner->FindComponentByClass<UNexusPauseMenuComponent>() : nullptr;
            // The project's DPI curve makes the window 1080 units tall; the boards are 900.
            return 1080.f / BoardHeight * (Menu ? Menu->HudScale : 1.f);
        })
        [
            Content
        ];
}

/** Text drawn straight onto the world: a soft shadow keeps it readable. */
inline TSharedRef<STextBlock> HudText(TAttribute<FText> Text, float Pixels, TAttribute<FSlateColor> Color, bool bBold = true,
                                      ETextJustify::Type Justify = ETextJustify::Left)
{
    return SNew(STextBlock).Text(Text).Font(Px(Pixels, bBold)).ColorAndOpacity(Color).Justification(Justify)
        .ShadowOffset(FVector2D(0.f, 1.f)).ShadowColorAndOpacity(FLinearColor(0.f, 0.f, 0.f, 0.7f));
}

/** Text by board pixel size. */
inline TSharedRef<STextBlock> Txt(TAttribute<FText> Text, float Pixels, TAttribute<FSlateColor> Color, bool bBold = false, bool bWrap = false)
{
    return SNew(STextBlock).Text(Text).Font(Px(Pixels, bBold)).ColorAndOpacity(Color).AutoWrapText(bWrap);
}

/** A tinted pill with an icon: the wallet and skill-point chips, and quest rewards. */
inline TSharedRef<SWidget> IconPill(const TCHAR* IconName, TAttribute<FText> Text, FLinearColor Accent, FLinearColor TextColor)
{
    return Outlined(FSlateColor(Accent.CopyWithNewOpacity(0.35f)), FSlateColor(Accent.CopyWithNewOpacity(0.12f)), 8.f, FMargin(12.f, 6.f),
                    SNew(SHorizontalBox)
                    + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[Icon(IconName, 13.f, FSlateColor(Accent))]
                    + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(6.f, 0.f, 0.f, 0.f)[Txt(Text, 13.f, FSlateColor(TextColor), true)]);
}

/** Whether a button is under the mouse or holds the keyboard/gamepad focus. The panels' own Button() can't be focused; the menu's can. */
inline bool IsLit(const TWeakPtr<SButton>& Weak)
{
    const TSharedPtr<SButton> Btn = Weak.Pin();
    return Btn.IsValid() && (Btn->IsHovered() || Btn->HasAnyUserFocus().IsSet());
}

/** A focusable button drawn as Look(is it lit) around Content. */
inline TSharedRef<SButton> BareButton(TFunction<void()> OnClick, TFunction<TSharedRef<SWidget>(TAttribute<bool>)> Look)
{
    const TSharedRef<SButton> Btn = SNew(SButton)
        .ButtonStyle(FCoreStyle::Get(), "NoBorder")
        .ContentPadding(0.f)
        .HAlign(HAlign_Fill)
        .OnClicked_Lambda([OnClick]() {
            OnClick();
            return FReply::Handled();
        });
    TWeakPtr<SButton> Weak = Btn;
    Btn->SetContent(Look(TAttribute<bool>::CreateLambda([Weak]() { return IsLit(Weak); })));
    return Btn;
}

enum class ELook : uint8
{
    Primary, // filled cyan
    Quiet,   // outlined
    Danger,  // red tint
};

inline TSharedRef<SButton> MenuButton(const FText& Label, TFunction<void()> OnClick, ELook Look = ELook::Quiet, float Pixels = 13.f, FMargin Padding = FMargin(18.f, 11.f))
{
    return BareButton(OnClick, [Label, Look, Pixels, Padding](TAttribute<bool> Lit) -> TSharedRef<SWidget> {
        const FLinearColor Text = Look == ELook::Primary ? Hex(TEXT("06282b")) : Look == ELook::Danger ? Hex(TEXT("f0a8a8")) : Hex(TEXT("c3cad4"));
        return SNew(SBorder).BorderImage(Rounded(10.f)).Padding(1.f)
            .BorderBackgroundColor_Lambda([Look, Lit]() {
                const bool bLit = Lit.Get();
                switch (Look)
                {
                case ELook::Primary:
                    return FSlateColor(bLit ? Hex(TEXT("a5f3fc")) : Cyan());
                case ELook::Danger:
                    return FSlateColor(Red().CopyWithNewOpacity(bLit ? 0.7f : 0.3f));
                default:
                    return FSlateColor(bLit ? Cyan() : FLinearColor(1.f, 1.f, 1.f, 0.14f));
                }
            })
            [
                SNew(SBorder).BorderImage(Rounded(9.f)).Padding(Padding).HAlign(HAlign_Center).VAlign(VAlign_Center)
                .BorderBackgroundColor_Lambda([Look, Lit]() {
                    return FSlateColor(Look == ELook::Primary ? (Lit.Get() ? Hex(TEXT("5eead4")) : Cyan()) : Look == ELook::Danger ? Hex(TEXT("24161a")) : Hex(TEXT("14171d")));
                })
                [
                    Txt(Label, Pixels, FSlateColor(Text), true)
                ]
            ];
    });
}

/** A labelled 0..1 slider: a filled bar with a round handle, its value as Percent at the right. */
inline TSharedRef<SWidget> SliderRow(const FText& Label, TAttribute<float> Value, TAttribute<FText> Percent, TFunction<void(float)> OnChanged, TSharedPtr<SWidget>* OutSlider = nullptr,
                                      FLinearColor Accent = Cyan())
{
    static const FSliderStyle Style = []() {
        const FSlateRoundedBoxBrush Knob(Ink(), 7.f, FVector2D(14.f, 14.f));
        const FSlateRoundedBoxBrush Lit(Hex(TEXT("a5f3fc")), 7.f, FVector2D(14.f, 14.f));
        FSliderStyle S;
        S.SetNormalBarImage(FSlateNoResource()).SetHoveredBarImage(FSlateNoResource()).SetDisabledBarImage(FSlateNoResource());
        S.SetNormalThumbImage(Knob).SetHoveredThumbImage(Lit).SetDisabledThumbImage(Knob).SetBarThickness(4.f);
        return S;
    }();
    const TSharedRef<SSlider> Slider = SNew(SSlider).Style(&Style).Value(Value).OnValueChanged_Lambda([OnChanged](float V) { OnChanged(V); });
    if (OutSlider)
    {
        *OutSlider = Slider;
    }
    return SNew(SVerticalBox)
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 6.f)
        [
            SNew(SHorizontalBox)
            + SHorizontalBox::Slot().FillWidth(1.f)[Txt(Label, 13.f, FSlateColor(Hex(TEXT("dce3eb"))))]
            + SHorizontalBox::Slot().AutoWidth()[Txt(Percent, 12.f, FSlateColor(Hex(TEXT("a5f3fc"))), true)]
        ]
        + SVerticalBox::Slot().AutoHeight()
        [
            SNew(SOverlay)
            + SOverlay::Slot().VAlign(VAlign_Center)[SNew(SBar).Height(4.f).Color(Accent).Fraction(Value)]
            + SOverlay::Slot()[Slider]
        ];
}

/** What the panels say about the player, all read from the pawn's own components. */
struct FPlayerInfo
{
    FText Name;
    int32 Level = 1;
    int32 XP = 0;
    int32 XPForNext = 0;
    float Progress = 0.f;
    int64 Shards = 0;
    int32 SkillPoints = 0;

    static FPlayerInfo Of(const AActor* Owner)
    {
        FPlayerInfo Info;
        Info.Name = NSLOCTEXT("NexusHUD", "OfflinePlayer", "Offline player");
        if (!Owner)
        {
            return Info;
        }
        const UGameInstance* GI = Owner->GetGameInstance();
        const UNexusGatewaySubsystem* Gate = GI ? GI->GetSubsystem<UNexusGatewaySubsystem>() : nullptr;
        if (Gate && Gate->GetAccountState() == ENexusAccountState::SignedIn)
        {
            Info.Name = FText::FromString(Gate->GetAccountName());
        }
        if (const UNexusLevelXPComponent* Level = Owner->FindComponentByClass<UNexusLevelXPComponent>())
        {
            Info.Level = Level->Level;
            Info.XP = Level->CurrentXP;
            Info.XPForNext = Level->XPForNextLevel;
            Info.Progress = Level->GetProgress01();
        }
        if (const UNexusHUDComponent* HUD = Owner->FindComponentByClass<UNexusHUDComponent>())
        {
            Info.Shards = HUD->ShardsBalance;
        }
        if (const UNexusSkillTreeComponent* Skills = Owner->FindComponentByClass<UNexusSkillTreeComponent>())
        {
            Info.SkillPoints = Skills->GetSkillPointsAvailable();
        }
        return Info;
    }
};

/** Binds a line of text to the player's live numbers. */
inline TAttribute<FText> InfoText(TWeakObjectPtr<const UActorComponent> Self, TFunction<FText(const FPlayerInfo&)> Make)
{
    return TAttribute<FText>::CreateLambda([Self, Make]() { return Self.IsValid() ? Make(FPlayerInfo::Of(Self->GetOwner())) : FText::GetEmpty(); });
}

inline TAttribute<float> InfoProgress(TWeakObjectPtr<const UActorComponent> Self)
{
    return TAttribute<float>::CreateLambda([Self]() { return Self.IsValid() ? FPlayerInfo::Of(Self->GetOwner()).Progress : 0.f; });
}
} // namespace NexusUI
