#include "NexusHUDComponent.h"

#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "Fonts/FontMeasure.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "EngineUtils.h"
#include "NexusAvatarComponent.h"
#include "NexusInputLabels.h"
#include "NexusInventoryComponent.h"
#include "NexusPauseMenuComponent.h"
#include "NexusQuestLogComponent.h"
#include "NexusSkillTreeComponent.h"
#include "NexusRealmManifest.h"
#include "NexusRemotePlayer.h"
#include "NexusTerrainToolComponent.h"
#include "NexusZoneBannerComponent.h"
#include "NexusZoneRegistry.h"
#include "NexusZoneVolume.h"
#include "Rendering/DrawElements.h"
#include "Styling/CoreStyle.h"
#include "Widgets/SLeafWidget.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SDPIScaler.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "NexusHUD"

namespace
{
const FLinearColor HudText(0.9f, 0.94f, 1.f, 0.9f);
const FLinearColor HudShadow(0.f, 0.f, 0.f, 0.7f);

/** A strip showing the compass points within 90 degrees either side of the view. */
class SNexusCompass : public SLeafWidget
{
public:
    SLATE_BEGIN_ARGS(SNexusCompass) {}
    SLATE_ATTRIBUTE(float, Heading)
    SLATE_END_ARGS()

    void Construct(const FArguments& Args) { Heading = Args._Heading; }

    virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(520.f, 36.f); }

    virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& Geometry, const FSlateRect& Culling,
                          FSlateWindowElementList& Out, int32 Layer, const FWidgetStyle& Style,
                          bool bParentEnabled) const override
    {
        const FVector2D Size = Geometry.GetLocalSize();
        const float Half = Size.X * 0.5f;
        const float View = Heading.Get();
        const FSlateBrush* White = FCoreStyle::Get().GetBrush("WhiteBrush");
        const FSlateFontInfo Big = FCoreStyle::GetDefaultFontStyle("Bold", 13);
        const FSlateFontInfo Small = FCoreStyle::GetDefaultFontStyle("Regular", 10);
        const TSharedRef<FSlateFontMeasure> Measure = FSlateApplication::Get().GetRenderer()->GetFontMeasureService();

        FSlateDrawElement::MakeBox(Out, Layer, Geometry.ToPaintGeometry(), White, ESlateDrawEffect::None,
                                   FLinearColor(0.f, 0.f, 0.f, 0.3f));
        static const TCHAR* Points[] = {TEXT("N"), TEXT("NE"), TEXT("E"), TEXT("SE"),
                                        TEXT("S"), TEXT("SW"), TEXT("W"), TEXT("NW")};
        for (int32 Deg = 0; Deg < 360; Deg += 15)
        {
            const float Delta = FMath::UnwindDegrees(static_cast<float>(Deg) - View);
            if (FMath::Abs(Delta) > 90.f)
            {
                continue;
            }
            const float X = Half + Delta / 90.f * Half;
            const float Fade = 1.f - FMath::Abs(Delta) / 90.f;
            const bool bPoint = Deg % 45 == 0;
            const float TickH = bPoint ? 8.f : 5.f;
            FSlateDrawElement::MakeBox(Out, Layer + 1,
                                       Geometry.ToPaintGeometry(FVector2f(1.5f, TickH), FSlateLayoutTransform(FVector2f(X - 0.75f, Size.Y - TickH))),
                                       White, ESlateDrawEffect::None, HudText.CopyWithNewOpacity(0.8f * Fade));
            if (bPoint)
            {
                const FString Label = Points[Deg / 45];
                const FSlateFontInfo& Font = Deg % 90 == 0 ? Big : Small;
                const FVector2D TextSize = Measure->Measure(Label, Font);
                FSlateDrawElement::MakeText(
                    Out, Layer + 1,
                    Geometry.ToPaintGeometry(FVector2f(TextSize), FSlateLayoutTransform(FVector2f(X - TextSize.X * 0.5f, 3.f))),
                    Label, Font, ESlateDrawEffect::None, (Deg == 0 ? FLinearColor(1.f, 0.45f, 0.3f) : HudText).CopyWithNewOpacity(Fade));
            }
        }
        // The view direction.
        FSlateDrawElement::MakeBox(Out, Layer + 2,
                                   Geometry.ToPaintGeometry(FVector2f(2.f, Size.Y), FSlateLayoutTransform(FVector2f(Half - 1.f, 0.f))),
                                   White, ESlateDrawEffect::None, FLinearColor(1.f, 1.f, 1.f, 0.9f));
        return Layer + 2;
    }

private:
    TAttribute<float> Heading;
};

/** A dot with four ticks around it. */
class SNexusCrosshair : public SLeafWidget
{
public:
    SLATE_BEGIN_ARGS(SNexusCrosshair) {}
    SLATE_ATTRIBUTE(FLinearColor, Color)
    SLATE_END_ARGS()

    void Construct(const FArguments& Args) { Color = Args._Color; }

    virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(32.f, 32.f); }

    virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& Geometry, const FSlateRect& Culling,
                          FSlateWindowElementList& Out, int32 Layer, const FWidgetStyle& Style,
                          bool bParentEnabled) const override
    {
        const FSlateBrush* White = FCoreStyle::Get().GetBrush("WhiteBrush");
        const FLinearColor C = Color.Get();
        const FVector2f Mid = FVector2f(Geometry.GetLocalSize()) * 0.5f;
        auto Box = [&](FVector2f Centre, FVector2f BoxSize, const FLinearColor& Tint, int32 L) {
            FSlateDrawElement::MakeBox(Out, L, Geometry.ToPaintGeometry(BoxSize, FSlateLayoutTransform(Mid + Centre - BoxSize * 0.5f)),
                                       White, ESlateDrawEffect::None, Tint);
        };
        const FLinearColor Shadow(0.f, 0.f, 0.f, 0.5f * C.A);
        // Shadows first, one pixel larger, so the crosshair reads on bright ground.
        Box(FVector2f(0, 0), FVector2f(6, 6), Shadow, Layer);
        for (const FVector2f& Dir : {FVector2f(1, 0), FVector2f(-1, 0), FVector2f(0, 1), FVector2f(0, -1)})
        {
            const FVector2f Size = Dir.X != 0 ? FVector2f(8, 2) : FVector2f(2, 8);
            Box(Dir * 10.f, Size + FVector2f(2, 2), Shadow, Layer);
            Box(Dir * 10.f, Size, C, Layer + 1);
        }
        Box(FVector2f(0, 0), FVector2f(4, 4), C, Layer + 1);
        return Layer + 1;
    }

private:
    TAttribute<FLinearColor> Color;
};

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

/** A thin fill bar: a dark track with a coloured bar over the Fraction (0..1) read. */
TSharedRef<SWidget> HudBar(FVector2D Size, TAttribute<float> Fraction, TAttribute<FLinearColor> Color)
{
    return SNew(SOverlay)
        + SOverlay::Slot()
        [
            SNew(SBox).WidthOverride(Size.X).HeightOverride(Size.Y)
            [
                SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
                .BorderBackgroundColor(FLinearColor(0.f, 0.f, 0.f, 0.45f))
            ]
        ]
        + SOverlay::Slot().HAlign(HAlign_Left)
        [
            SNew(SBox).HeightOverride(Size.Y)
            .WidthOverride_Lambda([Size, Fraction]() { return Size.X * FMath::Clamp(Fraction.Get(), 0.f, 1.f); })
            [
                SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).BorderBackgroundColor_Lambda([Color]() {
                    return FSlateColor(Color.Get());
                })
            ]
        ];
}

/** One hotbar slot: dark while idle, lit with a bright edge while On, a translucent wipe covering Cooldown01 (0: ready). */
TSharedRef<SWidget> HotbarSlot(TAttribute<FText> Label, TAttribute<bool> On, TAttribute<bool> Unlocked, TAttribute<float> Cooldown01)
{
    return SNew(SBorder)
        .BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
        .BorderBackgroundColor_Lambda([On, Unlocked]() {
            if (!Unlocked.Get())
            {
                return FLinearColor(1.f, 1.f, 1.f, 0.08f);
            }
            return On.Get() ? FLinearColor(0.13f, 0.83f, 0.93f, 0.85f) : FLinearColor(1.f, 1.f, 1.f, 0.18f);
        })
        .Padding(1.5f)
        [
            SNew(SOverlay)
            + SOverlay::Slot()
            [
                SNew(SBorder)
                .BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
                .BorderBackgroundColor_Lambda([On]() {
                    return On.Get() ? FLinearColor(0.02f, 0.12f, 0.15f, 0.75f) : FLinearColor(0.f, 0.f, 0.f, 0.4f);
                })
                .Padding(FMargin(16.f, 7.f))
                [
                    SNew(STextBlock)
                    .Text(Label)
                    .Font(FCoreStyle::GetDefaultFontStyle("Bold", 12))
                    .ColorAndOpacity_Lambda([On, Unlocked]() {
                        if (!Unlocked.Get())
                        {
                            return FSlateColor(HudText.CopyWithNewOpacity(0.3f));
                        }
                        return FSlateColor(On.Get() ? FLinearColor::White : HudText.CopyWithNewOpacity(0.6f));
                    })
                ]
            ]
            // Cooldown wipe: a dark veil receding top-to-bottom as Cooldown01 falls to 0. Simpler than a true
            // radial sweep to draw with plain Slate boxes; revisit if a radial read turns out to matter.
            + SOverlay::Slot().VAlign(VAlign_Top)
            [
                SNew(SBox).HeightOverride_Lambda([Cooldown01]() { return 34.f * FMath::Clamp(Cooldown01.Get(), 0.f, 1.f); })
                [
                    SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
                    .BorderBackgroundColor(FLinearColor(0.f, 0.f, 0.f, 0.55f))
                ]
            ]
        ];
}

/** North-up: a ring, "N" at the top, this player's heading as a triangle at centre, and nearby players as dots. */
class SNexusMinimap : public SLeafWidget
{
public:
    SLATE_BEGIN_ARGS(SNexusMinimap) {}
    SLATE_ATTRIBUTE(float, Heading)
    SLATE_ATTRIBUTE(float, RangeMetres)
    SLATE_ATTRIBUTE(TArray<FNexusMinimapBlip>, Blips)
    SLATE_END_ARGS()

    void Construct(const FArguments& Args)
    {
        Heading = Args._Heading;
        RangeMetres = Args._RangeMetres;
        Blips = Args._Blips;
    }

    virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(128.f, 128.f); }

    virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& Geometry, const FSlateRect& Culling,
                          FSlateWindowElementList& Out, int32 Layer, const FWidgetStyle& Style,
                          bool bParentEnabled) const override
    {
        const FVector2f Size(Geometry.GetLocalSize());
        const FVector2f Mid = Size * 0.5f;
        const float Radius = Mid.X - 3.f;
        const FSlateBrush* White = FCoreStyle::Get().GetBrush("WhiteBrush");
        const float Range = FMath::Max(RangeMetres.Get(), 1.f);

        FSlateDrawElement::MakeBox(Out, Layer, Geometry.ToPaintGeometry(), White, ESlateDrawEffect::None,
                                   FLinearColor(0.f, 0.f, 0.f, 0.38f));
        // The ring, as short straight segments — plain boxes, same trick SNexusCompass's view line uses.
        constexpr int32 Segments = 48;
        for (int32 I = 0; I < Segments; ++I)
        {
            const float Angle = FMath::DegreesToRadians(360.f * I / Segments);
            const FVector2f P = Mid + FVector2f(FMath::Sin(Angle), -FMath::Cos(Angle)) * Radius;
            FSlateDrawElement::MakeBox(Out, Layer + 1, Geometry.ToPaintGeometry(FVector2f(2.f, 2.f), FSlateLayoutTransform(P - FVector2f(1.f, 1.f))),
                                       White, ESlateDrawEffect::None, FLinearColor(1.f, 1.f, 1.f, 0.3f));
        }
        const FSlateFontInfo Small = FCoreStyle::GetDefaultFontStyle("Bold", 10);
        const TSharedRef<FSlateFontMeasure> Measure = FSlateApplication::Get().GetRenderer()->GetFontMeasureService();
        const FVector2D NSize = Measure->Measure(TEXT("N"), Small);
        FSlateDrawElement::MakeText(Out, Layer + 1,
                                    Geometry.ToPaintGeometry(FVector2f(NSize), FSlateLayoutTransform(FVector2f(Mid.X - NSize.X * 0.5f, 4.f))),
                                    TEXT("N"), Small, ESlateDrawEffect::None, FLinearColor(1.f, 0.45f, 0.3f, 0.9f));

        // Nearby players: east/north metres mapped onto the ring, clamped to its edge rather than hidden past range.
        for (const FNexusMinimapBlip& Blip : Blips.Get())
        {
            FVector2f Offset(Blip.OffsetMetres.X / Range * Radius, -Blip.OffsetMetres.Y / Range * Radius);
            const float Len = Offset.Size();
            if (Len > Radius)
            {
                Offset *= Radius / FMath::Max(Len, KINDA_SMALL_NUMBER);
            }
            FSlateDrawElement::MakeBox(Out, Layer + 2,
                                       Geometry.ToPaintGeometry(FVector2f(6.f, 6.f), FSlateLayoutTransform(Mid + Offset - FVector2f(3.f, 3.f))),
                                       White, ESlateDrawEffect::None, FLinearColor(0.96f, 0.76f, 0.26f, 0.95f));
        }

        // This player, as a small triangle rotated to heading — three boxes is close enough at this size.
        const float H = FMath::DegreesToRadians(Heading.Get());
        for (float D = -6.f; D <= 6.f; D += 6.f)
        {
            const FVector2f Dir(FMath::Sin(H + D * 0.09f), -FMath::Cos(H + D * 0.09f));
            FSlateDrawElement::MakeBox(Out, Layer + 3,
                                       Geometry.ToPaintGeometry(FVector2f(4.f, 4.f), FSlateLayoutTransform(Mid + Dir * (D == 0.f ? 8.f : 3.f) - FVector2f(2.f, 2.f))),
                                       White, ESlateDrawEffect::None, FLinearColor::White);
        }
        return Layer + 3;
    }

private:
    TAttribute<float> Heading;
    TAttribute<float> RangeMetres;
    TAttribute<TArray<FNexusMinimapBlip>> Blips;
};
} // namespace

UNexusHUDComponent::UNexusHUDComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.TickGroup = TG_PostUpdateWork;
}

bool UNexusHUDComponent::IsLocalPlayerPawn() const
{
    const APawn* Pawn = Cast<APawn>(GetOwner());
    return Pawn && Pawn->IsLocallyControlled() && Pawn->IsPlayerControlled();
}

bool UNexusHUDComponent::IsHUDVisible() const
{
    const AActor* Owner = GetOwner();
    const UNexusAvatarComponent* Avatar = Owner ? Owner->FindComponentByClass<UNexusAvatarComponent>() : nullptr;
    const UNexusPauseMenuComponent* Menu = Owner ? Owner->FindComponentByClass<UNexusPauseMenuComponent>() : nullptr;
    // Hidden behind any full-screen panel too, the same way it already hides behind the avatar editor/pause menu —
    // these components may not be present on every pawn (e.g. a test actor), so a missing one just means "not open".
    const UNexusInventoryComponent* Inventory = Owner ? Owner->FindComponentByClass<UNexusInventoryComponent>() : nullptr;
    const UNexusQuestLogComponent* QuestLog = Owner ? Owner->FindComponentByClass<UNexusQuestLogComponent>() : nullptr;
    const UNexusSkillTreeComponent* SkillTree = Owner ? Owner->FindComponentByClass<UNexusSkillTreeComponent>() : nullptr;
    return IsLocalPlayerPawn() && !(Avatar && Avatar->IsEditorOpen()) && !(Menu && Menu->IsOpen()) &&
           !(Inventory && Inventory->IsOpen()) && !(QuestLog && QuestLog->IsOpen()) && !(SkillTree && SkillTree->IsOpen());
}

FLinearColor UNexusHUDComponent::GetCrosshairColor() const
{
    const UNexusTerrainToolComponent* Tool = GetOwner()->FindComponentByClass<UNexusTerrainToolComponent>();
    switch (Tool ? Tool->GetTarget() : ENexusTerrainTarget::None)
    {
    case ENexusTerrainTarget::Editable:
        return EditableColor;
    case ENexusTerrainTarget::Forbidden:
        return ForbiddenColor;
    default:
        return FLinearColor(1.f, 1.f, 1.f, 0.85f);
    }
}

float UNexusHUDComponent::GetHeading() const
{
    const APawn* Pawn = Cast<APawn>(GetOwner());
    const float Yaw = Pawn && Pawn->GetController() ? Pawn->GetController()->GetControlRotation().Yaw
                                                    : (Pawn ? Pawn->GetActorRotation().Yaw : 0.f);
    return FMath::Fmod(FMath::Fmod(Yaw, 360.f) + 360.f, 360.f);
}

FText UNexusHUDComponent::HeadingLabel(float Heading)
{
    static const TCHAR* Points[] = {TEXT("N"), TEXT("NE"), TEXT("E"), TEXT("SE"),
                                    TEXT("S"), TEXT("SW"), TEXT("W"), TEXT("NW")};
    const int32 Index = FMath::RoundToInt(FMath::Fmod(FMath::Fmod(Heading, 360.f) + 360.f, 360.f) / 45.f) % 8;
    return FText::FromString(Points[Index]);
}

FText UNexusHUDComponent::GetLocationText() const
{
    const UNexusZoneRegistry* Registry = UNexusZoneRegistry::Get(this);
    const UNexusRealmManifest* Realm = Registry ? Registry->GetRealm() : nullptr;
    const UNexusZoneBannerComponent* Banner = GetOwner()->FindComponentByClass<UNexusZoneBannerComponent>();
    const ANexusZoneVolume* Zone = Banner ? Banner->GetCurrentZone() : nullptr;

    const FText RealmName = Realm ? (Realm->DisplayName.IsEmpty() ? FText::FromName(Realm->RealmId) : Realm->DisplayName)
                                  : FText::GetEmpty();
    const bool bZoneIsRealm = !Zone || (Realm && Zone->ZoneId == Realm->RealmId);
    if (bZoneIsRealm)
    {
        return RealmName;
    }
    if (RealmName.IsEmpty())
    {
        return Zone->GetDisplayName();
    }
    return FText::Format(LOCTEXT("Location", "{0}  ·  {1}"), RealmName, Zone->GetDisplayName());
}

FText UNexusHUDComponent::GetToolText() const
{
    const UNexusTerrainToolComponent* Tool = GetOwner()->FindComponentByClass<UNexusTerrainToolComponent>();
    if (!Tool)
    {
        return FText::GetEmpty();
    }
    switch (Tool->GetTarget())
    {
    case ENexusTerrainTarget::Editable:
    {
        FNumberFormattingOptions OneDecimal;
        OneDecimal.SetMinimumFractionalDigits(1).SetMaximumFractionalDigits(1);
        return FText::Format(LOCTEXT("Tool", "Brush {0} m      {1} Dig  ·  {2} Build"),
                             FText::AsNumber(Tool->BrushRadius / 100.f, &OneDecimal),
                             FNexusInputLabels::KeyFor(Controls, DigAction), FNexusInputLabels::KeyFor(Controls, BuildAction));
    }
    case ENexusTerrainTarget::Forbidden:
        return UNexusTerrainToolComponent::RefusalReason(ENexusTerrainTarget::Forbidden);
    default:
        return FText::GetEmpty();
    }
}

FText UNexusHUDComponent::GetHintsText() const
{
    TArray<FString> Parts;
    for (const FNexusHUDHint& Hint : Hints)
    {
        const FText Key = FNexusInputLabels::KeyFor(Controls, Hint.Action);
        if (!Key.IsEmpty())
        {
            Parts.Add(FString::Printf(TEXT("%s  %s"), *Key.ToString(), *Hint.Label.ToString()));
        }
    }
    return FText::FromString(FString::Join(Parts, TEXT("      ")));
}

FText UNexusHUDComponent::GetHotbarText() const
{
    const UNexusTerrainToolComponent* Tool = GetOwner()->FindComponentByClass<UNexusTerrainToolComponent>();
    if (!Tool)
    {
        return FText::GetEmpty();
    }
    const FText Key = FNexusInputLabels::KeyFor(Controls, EquipAction);
    return Key.IsEmpty() ? Tool->DisplayName : FText::Format(LOCTEXT("Hotbar", "{0}   {1}"), Key, Tool->DisplayName);
}

bool UNexusHUDComponent::IsToolEquipped() const
{
    const UNexusTerrainToolComponent* Tool = GetOwner()->FindComponentByClass<UNexusTerrainToolComponent>();
    return Tool && Tool->IsEquipped();
}

FText UNexusHUDComponent::GetWalletText() const
{
    // Grouped with commas every three digits, same convention a fuller wallet display would use.
    FString Digits = FString::Printf(TEXT("%lld"), ShardsBalance);
    const bool bNegative = Digits.StartsWith(TEXT("-"));
    if (bNegative)
    {
        Digits.RightChopInline(1);
    }
    FString Grouped;
    for (int32 I = 0; I < Digits.Len(); ++I)
    {
        if (I > 0 && (Digits.Len() - I) % 3 == 0)
        {
            Grouped.AppendChar(TEXT(','));
        }
        Grouped.AppendChar(Digits[I]);
    }
    return FText::FromString((bNegative ? TEXT("-") : TEXT("")) + Grouped);
}

TArray<FNexusMinimapBlip> UNexusHUDComponent::GetMinimapBlips() const
{
    TArray<FNexusMinimapBlip> Blips;
    const AActor* Owner = GetOwner();
    const UWorld* World = GetWorld();
    if (!Owner || !World)
    {
        return Blips;
    }
    const FVector OwnerLoc = Owner->GetActorLocation();
    const float RangeCm = MinimapRangeMetres * 100.f;
    for (TActorIterator<ANexusRemotePlayer> It(World); It; ++It)
    {
        const FVector Delta = It->GetActorLocation() - OwnerLoc;
        if (Delta.SizeSquared2D() > RangeCm * RangeCm)
        {
            continue;
        }
        FNexusMinimapBlip Blip;
        Blip.OffsetMetres = FVector2D(Delta.X, Delta.Y) / 100.0;
        Blips.Add(Blip);
    }
    return Blips;
}

void UNexusHUDComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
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

    TWeakObjectPtr<UNexusHUDComponent> Self(this);
    auto Visible = [Self]() {
        return Self.IsValid() && Self->IsHUDVisible() ? EVisibility::HitTestInvisible : EVisibility::Collapsed;
    };
    auto Get = [Self](FText (UNexusHUDComponent::*Fn)() const) {
        return [Self, Fn]() { return Self.IsValid() ? (Self.Get()->*Fn)() : FText::GetEmpty(); };
    };

    // The hotbar: the terrain tool's slot (unlocked and real since it already has gameplay behind it), then up
    // to four generic ability slots, completing the five-slot hotbar the First-Person HUD board calls for.
    TSharedRef<SHorizontalBox> HotbarRow = SNew(SHorizontalBox)
        + SHorizontalBox::Slot().AutoWidth().Padding(3.f, 0.f)
        [
            HotbarSlot(TAttribute<FText>::CreateLambda(Get(&UNexusHUDComponent::GetHotbarText)), TAttribute<bool>::CreateLambda([Self]() {
                return Self.IsValid() && Self->IsToolEquipped();
            }), true, 0.f)
        ];
    for (int32 I = 0; I < 4; ++I)
    {
        HotbarRow->AddSlot().AutoWidth().Padding(3.f, 0.f)
        [
            HotbarSlot(
                TAttribute<FText>::CreateLambda([Self, I]() {
                    if (!Self.IsValid() || !Self->AbilitySlots.IsValidIndex(I))
                    {
                        return FText::GetEmpty();
                    }
                    const FNexusAbilitySlot& Slot = Self->AbilitySlots[I];
                    const FText Key = FNexusInputLabels::KeyFor(Self->Controls, Slot.Action);
                    return Key.IsEmpty() ? Slot.DisplayName : FText::Format(LOCTEXT("Hotbar", "{0}   {1}"), Key, Slot.DisplayName);
                }),
                TAttribute<bool>::CreateLambda([]() { return false; }), // only the terrain tool slot lights as "equipped" for now
                TAttribute<bool>::CreateLambda([Self, I]() {
                    return Self.IsValid() && Self->AbilitySlots.IsValidIndex(I) && Self->AbilitySlots[I].bUnlocked;
                }),
                TAttribute<float>::CreateLambda([Self, I]() {
                    return Self.IsValid() && Self->AbilitySlots.IsValidIndex(I) ? Self->AbilitySlots[I].CooldownRemaining01 : 0.f;
                }))
        ];
    }

    Widget = SNew(SOverlay)
        .Visibility_Lambda(Visible)
        + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Top).Padding(0.f, 14.f, 0.f, 0.f)
        [
            SNew(SNexusCompass).Heading_Lambda([Self]() { return Self.IsValid() ? Self->GetHeading() : 0.f; })
        ]
        + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
        [
            SNew(SNexusCrosshair).Color_Lambda([Self]() {
                return Self.IsValid() ? Self->GetCrosshairColor() : FLinearColor::Transparent;
            })
        ]
        + SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Top).Padding(24.f, 18.f)
        [
            SNew(SVerticalBox)
            + SVerticalBox::Slot().AutoHeight()
            [
                HudLabel(Get(&UNexusHUDComponent::GetLocationText), 14)
            ]
            + SVerticalBox::Slot().AutoHeight().Padding(0.f, 6.f, 0.f, 0.f)
            [
                // The objective tracker: hidden while ObjectiveText is empty, no quest system wired in yet.
                SNew(SVerticalBox)
                .Visibility_Lambda([Self]() {
                    return Self.IsValid() && !Self->ObjectiveText.IsEmpty() ? EVisibility::HitTestInvisible : EVisibility::Collapsed;
                })
                + SVerticalBox::Slot().AutoHeight()
                [
                    SNew(STextBlock)
                    .Text_Lambda([Self]() { return Self.IsValid() ? Self->ObjectiveText : FText::GetEmpty(); })
                    .Font(FCoreStyle::GetDefaultFontStyle("Regular", 13))
                    .ColorAndOpacity(FLinearColor(0.56f, 0.85f, 0.75f, 0.95f))
                    .ShadowOffset(FVector2D(1.f, 1.f))
                    .ShadowColorAndOpacity(HudShadow)
                ]
                + SVerticalBox::Slot().AutoHeight().Padding(0.f, 3.f, 0.f, 0.f)
                [
                    SNew(SBox).Visibility_Lambda([Self]() {
                        return Self.IsValid() && Self->ObjectiveProgress01 >= 0.f ? EVisibility::HitTestInvisible : EVisibility::Collapsed;
                    })
                    [
                        HudBar(FVector2D(160.f, 4.f),
                               TAttribute<float>::CreateLambda([Self]() { return Self.IsValid() ? Self->ObjectiveProgress01 : 0.f; }),
                               FLinearColor(0.18f, 0.83f, 0.68f, 0.9f))
                    ]
                ]
            ]
        ]
        + SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Top).Padding(24.f, 18.f)
        [
            SNew(SVerticalBox)
            + SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
            [
                SNew(SNexusMinimap)
                .Heading_Lambda([Self]() { return Self.IsValid() ? Self->GetHeading() : 0.f; })
                .RangeMetres_Lambda([Self]() { return Self.IsValid() ? Self->MinimapRangeMetres : 40.f; })
                .Blips_Lambda([Self]() { return Self.IsValid() ? Self->GetMinimapBlips() : TArray<FNexusMinimapBlip>(); })
            ]
            // The wallet: a single global Shards balance, not per-realm (economy-system.md §1).
            + SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0.f, 6.f, 0.f, 0.f)
            [
                SNew(SHorizontalBox)
                + SHorizontalBox::Slot().AutoWidth()
                [
                    SNew(STextBlock)
                    .Text_Lambda(Get(&UNexusHUDComponent::GetWalletText))
                    .Font(FCoreStyle::GetDefaultFontStyle("Bold", 13))
                    .ColorAndOpacity(FLinearColor(0.96f, 0.8f, 0.3f, 0.95f))
                    .ShadowOffset(FVector2D(1.f, 1.f))
                    .ShadowColorAndOpacity(HudShadow)
                ]
                + SHorizontalBox::Slot().AutoWidth().Padding(5.f, 0.f, 0.f, 0.f)
                [
                    HudLabel([]() { return LOCTEXT("Shards", "Shards"); }, 13)
                ]
            ]
        ]
        // The contextual interact prompt: one callout for every request_*-backed interaction, just under the crosshair.
        + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center).Padding(0.f, 44.f, 0.f, 0.f)
        [
            SNew(SBorder)
            .Visibility_Lambda([Self]() {
                return Self.IsValid() && !Self->InteractPromptText.IsEmpty() ? EVisibility::HitTestInvisible : EVisibility::Collapsed;
            })
            .BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
            .BorderBackgroundColor(FLinearColor(0.f, 0.f, 0.f, 0.5f))
            .Padding(FMargin(12.f, 5.f))
            [
                SNew(STextBlock)
                .Text_Lambda([Self]() { return Self.IsValid() ? Self->InteractPromptText : FText::GetEmpty(); })
                .Font(FCoreStyle::GetDefaultFontStyle("Bold", 13))
                .ColorAndOpacity(FLinearColor::White)
                .Justification(ETextJustify::Center)
            ]
        ]
        + SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Bottom).Padding(24.f, 0.f, 0.f, 20.f)
        [
            // Vitals: the bottom-left health bar, matching the FPS_HUD board's convention.
            SNew(SBox).Visibility_Lambda([Self]() {
                return Self.IsValid() ? EVisibility::HitTestInvisible : EVisibility::Collapsed;
            })
            [
                SNew(SVerticalBox)
                + SVerticalBox::Slot().AutoHeight()
                [
                    HudLabel([]() { return NSLOCTEXT("NexusHUD", "Health", "HEALTH"); }, 9)
                ]
                + SVerticalBox::Slot().AutoHeight().Padding(0.f, 3.f, 0.f, 0.f)
                [
                    HudBar(FVector2D(180.f, 10.f),
                           TAttribute<float>::CreateLambda([Self]() { return Self.IsValid() ? Self->Health01 : 1.f; }),
                           TAttribute<FLinearColor>::CreateLambda([Self]() {
                               const float H = Self.IsValid() ? Self->Health01 : 1.f;
                               return H > 0.5f ? FLinearColor(0.2f, 0.85f, 0.55f, 0.95f)
                                               : FMath::Lerp(FLinearColor(0.9f, 0.3f, 0.25f, 0.95f),
                                                              FLinearColor(0.95f, 0.75f, 0.2f, 0.95f), H / 0.5f);
                           }))
                ]
            ]
        ]
        + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Bottom).Padding(0.f, 0.f, 0.f, 76.f)
        [
            HudLabel(Get(&UNexusHUDComponent::GetToolText), 13, ETextJustify::Center)
        ]
        + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Bottom).Padding(0.f, 0.f, 0.f, 22.f)
        [
            HotbarRow
        ]
        + SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Bottom).Padding(24.f, 18.f)
        [
            HudLabel(Get(&UNexusHUDComponent::GetHintsText), 12, ETextJustify::Right)
        ];
    // HUD Scale (Display settings): scales the whole overlay about its center, read live each frame from a
    // sibling pause-menu component if one is present; absent, it's just 1.0 (no scaling).
    Widget = SNew(SDPIScaler)
        .DPIScale_Lambda([Self]() {
            const UNexusPauseMenuComponent* Menu = Self.IsValid() ? Self->GetOwner()->FindComponentByClass<UNexusPauseMenuComponent>() : nullptr;
            return Menu ? Menu->HudScale : 1.f;
        })
        [
            Widget.ToSharedRef()
        ];
    WidgetPlayer = PC->GetLocalPlayer();
    Viewport->AddViewportWidgetForPlayer(PC->GetLocalPlayer(), Widget.ToSharedRef(), 5);
}

void UNexusHUDComponent::EndPlay(const EEndPlayReason::Type Reason)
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
