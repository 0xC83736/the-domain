#pragma once

// Shared look for the full-screen panels built from the UI concept boards
// (journal, skill tree, bag, loadout, item inspection, confirm dialogs): the boards' near-black
// panels, hairline outlines, Space Grotesk-style caps headers and rarity
// accents. Slate colours are linear, so every board hex goes through
// FColor (sRGB) first.

#include "CoreMinimal.h"
#include "Brushes/SlateRoundedBoxBrush.h"
#include "Fonts/CompositeFont.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/Paths.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

namespace NexusUI
{
inline FLinearColor Hex(const TCHAR* InHex, float Alpha = 1.f)
{
    return FLinearColor(FColor::FromHex(InHex)).CopyWithNewOpacity(Alpha);
}

// The boards' palette.
inline FLinearColor Ink() { return Hex(TEXT("e8eef3")); }
inline FLinearColor Muted() { return Hex(TEXT("9aa5b1")); }
inline FLinearColor Dim() { return Hex(TEXT("6b7684")); }
inline FLinearColor Faint() { return Hex(TEXT("5b6676")); }
inline FLinearColor Backdrop() { return Hex(TEXT("07080b"), 0.94f); }
inline FLinearColor Card() { return Hex(TEXT("12161d"), 0.96f); }
inline FLinearColor Hairline() { return FLinearColor(1.f, 1.f, 1.f, 0.08f); }
inline FLinearColor Cyan() { return Hex(TEXT("22d3ee")); }
inline FLinearColor Violet() { return Hex(TEXT("a78bfa")); }
inline FLinearColor Gold() { return Hex(TEXT("fbbf24")); }
inline FLinearColor Green() { return Hex(TEXT("34d399")); }
inline FLinearColor Red() { return Hex(TEXT("f87171")); }
inline FLinearColor Pink() { return Hex(TEXT("ff6ec7")); }
inline FLinearColor Teal() { return Hex(TEXT("2dd4bf")); }
inline FLinearColor Body() { return Hex(TEXT("8b96a5")); }

inline const FSlateBrush* Rounded(float Radius)
{
    // One white brush per radius, tinted by each border's BorderBackgroundColor.
    static TMap<int32, TSharedPtr<FSlateRoundedBoxBrush>> Brushes;
    TSharedPtr<FSlateRoundedBoxBrush>& Brush = Brushes.FindOrAdd(FMath::RoundToInt(Radius * 10.f));
    if (!Brush.IsValid())
    {
        Brush = MakeShared<FSlateRoundedBoxBrush>(FLinearColor::White, Radius);
    }
    return Brush.Get();
}

/** Where the plugin keeps the UI's loose files (fonts, icons). */
inline const FString& ResourceDir()
{
    static const FString Dir = []() {
        const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("NexusCore"));
        return Plugin.IsValid() ? FPaths::ConvertRelativePathToFull(Plugin->GetBaseDir() / TEXT("Resources/UI")) : FString();
    }();
    return Dir;
}

/** The boards' faces: Inter for text, Space Grotesk for headings and numbers. Size is in points; see Px for board pixels. */
inline FSlateFontInfo Font(float Size, bool bBold = false)
{
    // Never freed: Slate may still hold the font while modules shut down.
    static const TSharedPtr<const FCompositeFont>* Faces = []() {
        const FString Text = ResourceDir() / TEXT("Fonts/Inter-Regular.ttf");
        const FString Head = ResourceDir() / TEXT("Fonts/SpaceGrotesk-Bold.ttf");
        TSharedPtr<const FCompositeFont> Out;
        if (FPaths::FileExists(Text) && FPaths::FileExists(Head))
        {
            TSharedRef<FStandaloneCompositeFont> Made =
                MakeShared<FStandaloneCompositeFont>(FName(TEXT("Regular")), Text, EFontHinting::Default, EFontLoadingPolicy::LazyLoad);
            Made->DefaultTypeface.AppendFont(FName(TEXT("Bold")), Head, EFontHinting::Default, EFontLoadingPolicy::LazyLoad);
            Out = Made;
        }
        return new TSharedPtr<const FCompositeFont>(Out);
    }();
    return Faces->IsValid() ? FSlateFontInfo(*Faces, Size, bBold ? FName(TEXT("Bold")) : FName(TEXT("Regular")))
                            : FCoreStyle::GetDefaultFontStyle(bBold ? "Bold" : "Regular", Size);
}

/** Font by the boards' CSS pixel size. */
inline FSlateFontInfo Px(float Pixels, bool bBold = false) { return Font(Pixels * 0.75f, bBold); }

/** Small spaced caps, the boards' section headers ("SELECTED SLOT — CHEST"). */
inline TSharedRef<STextBlock> Caps(TAttribute<FText> Text, TAttribute<FSlateColor> Color = FSlateColor(Dim()), float Size = 9.f)
{
    return SNew(STextBlock).Text(Text).Font(Font(Size, true)).ColorAndOpacity(Color);
}

inline TSharedRef<STextBlock> Label(TAttribute<FText> Text, float Size = 11.f, TAttribute<FSlateColor> Color = FSlateColor(Muted()),
                                    bool bBold = false, bool bWrap = false)
{
    return SNew(STextBlock).Text(Text).Font(Font(Size, bBold)).ColorAndOpacity(Color).AutoWrapText(bWrap);
}

/** An outlined rounded box: Outline shows as a 1.5px edge around Fill. */
inline TSharedRef<SBorder> Outlined(TAttribute<FSlateColor> Outline, TAttribute<FSlateColor> Fill, float Radius, FMargin Padding,
                                    TSharedRef<SWidget> Content)
{
    return SNew(SBorder)
        .BorderImage(Rounded(Radius))
        .BorderBackgroundColor(Outline)
        .Padding(1.5f)
        [
            SNew(SBorder)
            .BorderImage(Rounded(Radius - 1.f))
            // The fill sits on top of the outline colour, so a translucent fill would let the outline bleed through:
            // composite it over the card colour and draw it opaque instead.
            .BorderBackgroundColor_Lambda([Fill]() {
                // The boards' tints are mixed in sRGB, as browsers do; mixing linear colours comes out far stronger.
                const FLinearColor F = Fill.Get().GetSpecifiedColor();
                const FColor Base = Card().ToFColorSRGB();
                const FColor Top = F.ToFColorSRGB();
                auto Mix = [&F](uint8 From, uint8 To) { return uint8(FMath::RoundToInt(FMath::Lerp(float(From), float(To), F.A))); };
                return FSlateColor(FLinearColor(FColor(Mix(Base.R, Top.R), Mix(Base.G, Top.G), Mix(Base.B, Top.B))).CopyWithNewOpacity(FMath::Max(Card().A, F.A)));
            })
            .Padding(Padding)
            [
                Content
            ]
        ];
}

/** A panel card from the boards: near-black, hairline edge, 14px corners. */
inline TSharedRef<SBorder> Panel(TSharedRef<SWidget> Content, TAttribute<FSlateColor> Outline = FSlateColor(Hairline()),
                                 FMargin Padding = FMargin(20.f))
{
    return Outlined(Outline, FSlateColor(Card()), 12.f, Padding, Content);
}

/** A rarity / status chip ("LEGENDARY", "Tradeable"). */
inline TSharedRef<SWidget> Chip(TAttribute<FText> Text, TAttribute<FSlateColor> Color)
{
    return SNew(SBorder)
        .BorderImage(Rounded(5.f))
        .BorderBackgroundColor_Lambda([Color]() {
            return FSlateColor(Color.Get().GetSpecifiedColor().CopyWithNewOpacity(0.16f));
        })
        .Padding(FMargin(8.f, 3.f))
        [
            SNew(STextBlock).Text(Text).Font(Font(8, true)).ColorAndOpacity(Color)
        ];
}

/** A labelled 0..1 stat bar: "Physical resist ........ 64". */
inline TSharedRef<SWidget> StatBar(TAttribute<FText> Name, TAttribute<FText> Value, TAttribute<float> Fraction, FLinearColor Color,
                                   float Width = 380.f)
{
    return SNew(SBox).WidthOverride(Width)
    [
        SNew(SVerticalBox)
        + SVerticalBox::Slot().AutoHeight()
        [
            SNew(SHorizontalBox)
            + SHorizontalBox::Slot().FillWidth(1.f)[Label(Name, 10)]
            + SHorizontalBox::Slot().AutoWidth()[Label(Value, 10)]
        ]
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 4.f, 0.f, 0.f)
        [
            SNew(SBorder)
            .BorderImage(Rounded(2.f))
            .BorderBackgroundColor(FLinearColor(1.f, 1.f, 1.f, 0.1f))
            .Padding(0.f)
            .HAlign(HAlign_Left)
            [
                SNew(SBox)
                .HeightOverride(4.f)
                .WidthOverride_Lambda([Fraction, Width]() { return FOptionalSize(FMath::Clamp(Fraction.Get(), 0.f, 1.f) * Width); })
                [
                    SNew(SBorder).BorderImage(Rounded(2.f)).BorderBackgroundColor(Color)
                ]
            ]
        ]
    ];
}

/** A filled, rounded button; brightens while hovered and dims while disabled. Ghost: outline only. */
inline TSharedRef<SWidget> Button(TAttribute<FText> Text, FLinearColor Accent, FOnClicked OnClicked, TAttribute<bool> Enabled = true,
                                  bool bGhost = false, int32 FontSize = 11)
{
    TSharedPtr<SButton> Btn;
    TSharedRef<SWidget> Result =
        SAssignNew(Btn, SButton)
        .ButtonStyle(FCoreStyle::Get(), "NoBorder")
        .IsFocusable(false) // Space/Enter would otherwise re-press the last button clicked (Space is also Jump)
        .ContentPadding(0.f)
        .IsEnabled(Enabled)
        .OnClicked(OnClicked)
        [
            SNew(SBorder)
            .BorderImage(Rounded(8.f))
            .BorderBackgroundColor_Lambda([Accent, bGhost, Enabled]() {
                const bool bOn = Enabled.Get();
                if (bGhost)
                {
                    return FSlateColor(FLinearColor(1.f, 1.f, 1.f, bOn ? 0.18f : 0.08f));
                }
                return FSlateColor(bOn ? Accent : Accent.CopyWithNewOpacity(0.25f));
            })
            .Padding(1.f)
            [
                SNew(SBorder)
                .BorderImage(Rounded(7.f))
                .BorderBackgroundColor_Lambda([Accent, bGhost, Enabled]() {
                    if (bGhost)
                    {
                        return FSlateColor(Card());
                    }
                    return FSlateColor(Enabled.Get() ? Accent : Accent.CopyWithNewOpacity(0.15f));
                })
                .HAlign(HAlign_Center)
                .Padding(FMargin(14.f, 9.f))
                [
                    SNew(STextBlock)
                    .Text(Text)
                    .Font(Font(FontSize, true))
                    .ColorAndOpacity_Lambda([bGhost, Enabled]() {
                        if (!Enabled.Get())
                        {
                            return FSlateColor(Faint());
                        }
                        return FSlateColor(bGhost ? Hex(TEXT("aab3c0")) : Hex(TEXT("0a0d12")));
                    })
                ]
            ]
        ];
    // Brighten on hover, per the boards' interactive states.
    TWeakPtr<SButton> Weak = Btn;
    Btn->SetColorAndOpacity(TAttribute<FLinearColor>::CreateLambda([Weak]() {
        const TSharedPtr<SButton> B = Weak.Pin();
        return B.IsValid() && B->IsHovered() ? FLinearColor(1.15f, 1.15f, 1.15f, 1.f) : FLinearColor::White;
    }));
    return Result;
}

inline TSharedRef<SWidget> Rule()
{
    return SNew(SBox).HeightOverride(1.f)[SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).BorderBackgroundColor(Hairline())];
}
} // namespace NexusUI
