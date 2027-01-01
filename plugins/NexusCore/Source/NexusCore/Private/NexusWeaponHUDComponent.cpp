#include "NexusWeaponHUDComponent.h"

#include "GameFramework/Pawn.h"
#include "NexusUIWidgets.h"

#define LOCTEXT_NAMESPACE "NexusHUD"

namespace
{
using namespace NexusUI;
using FSelf = TWeakObjectPtr<const UNexusWeaponHUDComponent>;

/** A bar under a small caption and value: the heat and focus readouts. */
TSharedRef<SWidget> Gauge(float Width, TAttribute<FText> Name, TAttribute<FText> Value, FLinearColor ValueColor, TSharedRef<SWidget> Bar)
{
    return SNew(SBox).WidthOverride(Width)
    [
        SNew(SVerticalBox)
        + SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 5.f)
        [
            SNew(SHorizontalBox)
            + SHorizontalBox::Slot().FillWidth(1.f)[HudText(Name, 9.f, FSlateColor(Muted()))]
            + SHorizontalBox::Slot().AutoWidth()[HudText(Value, 9.f, FSlateColor(ValueColor))]
        ]
        + SVerticalBox::Slot().AutoHeight()[Bar]
    ];
}
} // namespace

UNexusWeaponHUDComponent::UNexusWeaponHUDComponent()
{
    PrimaryComponentTick.bCanEverTick = false;
}

bool UNexusWeaponHUDComponent::IsHUDVisible() const
{
    const APawn* Pawn = Cast<APawn>(GetOwner());
    return Pawn && Pawn->IsLocallyControlled() && Pawn->IsPlayerControlled() && ResourceKind != ENexusWeaponResourceKind::None && IsHUDShown(Pawn);
}

TSharedRef<SWidget> UNexusWeaponHUDComponent::BuildReadout() const
{
    FSelf Self(this);
    auto Kind = [Self](ENexusWeaponResourceKind Want) {
        return TAttribute<EVisibility>::CreateLambda([Self, Want]() { return DrawnIf(Self.IsValid() && Self->ResourceKind == Want); });
    };
    auto Reloading = [Self]() { return Self.IsValid() && Self->ReloadRemaining01 > 0.f; };

    // Ammo: "7 / 53", the magazine and what is left in the bag. While reloading, a ring fills in the bullet's place.
    const TSharedRef<SWidget> Ammo =
        SNew(SHorizontalBox)
        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
        [
            SNew(SBox).WidthOverride(28.f).HeightOverride(28.f)
            [
                SNew(SOverlay)
                + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
                [
                    SNew(SBox).Visibility_Lambda([Reloading]() { return DrawnIf(!Reloading()); })[Icon(TEXT("round"), 22.f, FSlateColor(Ink()))]
                ]
                + SOverlay::Slot()
                [
                    SNew(SBox).Visibility_Lambda([Reloading]() { return DrawnIf(Reloading()); })
                    [
                        SNew(SRing).Size(28.f).Thickness(2.f).Track(FLinearColor(1.f, 1.f, 1.f, 0.16f)).Color(Hex(TEXT("5eead4")))
                        .Fraction_Lambda([Self]() { return Self.IsValid() ? 1.f - Self->ReloadRemaining01 : 1.f; })
                    ]
                ]
            ]
        ]
        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(8.f, 0.f, 0.f, 0.f)
        [
            HudText(TAttribute<FText>::CreateLambda([Self]() { return FText::AsNumber(Self.IsValid() ? Self->AmmoInMag : 0); }), 26.f,
                    TAttribute<FSlateColor>::CreateLambda([Self, Reloading]() {
                        return FSlateColor(Self.IsValid() && Self->AmmoInMag == 0 && !Reloading() ? Red() : Ink());
                    }))
        ]
        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Bottom).Padding(6.f, 0.f, 0.f, 4.f)
        [
            HudText(TAttribute<FText>::CreateLambda([Self]() {
                        // Without a reserve (free reloads) the second number is the magazine's size.
                        return Self.IsValid() ? FText::Format(LOCTEXT("AmmoOf", "/ {0}"), Self->ReserveAmmo >= 0 ? Self->ReserveAmmo : Self->MagSize) : FText::GetEmpty();
                    }), 14.f, FSlateColor(Muted()))
        ];

    const TSharedRef<SWidget> HeatGauge = Gauge(
        160.f, TAttribute<FText>::CreateLambda([Self]() { return Self.IsValid() && Self->bOverheated ? LOCTEXT("Overheated", "OVERHEATED") : LOCTEXT("Heat", "HEAT"); }),
        TAttribute<FText>::CreateLambda([Self]() { return FText::AsPercent(Self.IsValid() ? Self->Heat01 : 0.f); }), Hex(TEXT("fca5a5")),
        SNew(SBar).Height(8.f)
        .Fraction_Lambda([Self]() { return Self.IsValid() ? Self->Heat01 : 0.f; })
        .Color_Lambda([Self]() { return Self.IsValid() ? (Self->bOverheated ? Red() : FMath::Lerp(Gold(), Red(), Self->Heat01)) : Gold(); }));

    // Focus: the notch marks what the next cast costs.
    const TSharedRef<SWidget> FocusGauge = Gauge(
        170.f, LOCTEXT("FocusName", "FOCUS"),
        TAttribute<FText>::CreateLambda([Self]() {
            return Self.IsValid() ? FText::Format(LOCTEXT("Focus", "{0} / {1}"), FMath::RoundToInt(Self->Focus), FMath::RoundToInt(Self->MaxFocus)) : FText::GetEmpty();
        }),
        Hex(TEXT("a5f3fc")),
        SNew(SOverlay)
        + SOverlay::Slot().VAlign(VAlign_Center)
        [
            SNew(SBar).Height(8.f).Color(Violet()).Fraction_Lambda([Self]() { return Self.IsValid() ? Self->GetFocus01() : 0.f; })
        ]
        + SOverlay::Slot().HAlign(HAlign_Left).Padding(TAttribute<FMargin>::CreateLambda([Self]() {
            return FMargin(170.f * FMath::Max(0.f, Self.IsValid() ? Self->GetCastCostNotch01() : 0.f) - 1.f, 0.f, 0.f, 0.f);
        }))
        [
            SNew(SBox).WidthOverride(2.f).HeightOverride(14.f)
            .Visibility_Lambda([Self]() { return DrawnIf(Self.IsValid() && Self->GetCastCostNotch01() >= 0.f); })
            [
                SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).BorderBackgroundColor(Ink())
            ]
        ]);

    return SNew(SHorizontalBox)
        .Visibility_Lambda([Self]() { return DrawnIf(Self.IsValid() && Self->ResourceKind != ENexusWeaponResourceKind::None); })
        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Top).Padding(9.f, 0.f, 16.f, 0.f)
        [
            SNew(SBox).WidthOverride(1.f).HeightOverride(38.f)
            [
                SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).BorderBackgroundColor(FLinearColor(1.f, 1.f, 1.f, 0.2f))
            ]
        ]
        + SHorizontalBox::Slot().AutoWidth()
        [
            SNew(SBox).HeightOverride(38.f).VAlign(VAlign_Center).Visibility(Kind(ENexusWeaponResourceKind::Ammo))[Ammo]
        ]
        + SHorizontalBox::Slot().AutoWidth()
        [
            SNew(SBox).HeightOverride(38.f).VAlign(VAlign_Center).Visibility(Kind(ENexusWeaponResourceKind::Heat))[HeatGauge]
        ]
        + SHorizontalBox::Slot().AutoWidth()
        [
            SNew(SBox).HeightOverride(38.f).VAlign(VAlign_Center).Visibility(Kind(ENexusWeaponResourceKind::Focus))[FocusGauge]
        ];
}

#undef LOCTEXT_NAMESPACE
