#include "NexusHUDComponent.h"

#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "NexusNetSubsystem.h"
#include "Widgets/SViewport.h"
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
#include "NexusLoadoutComponent.h"
#include "NexusPauseMenuComponent.h"
#include "NexusQuestLogComponent.h"
#include "NexusSkillTreeComponent.h"
#include "NexusRealmManifest.h"
#include "NexusRemotePlayer.h"
#include "NexusTerrainToolComponent.h"
#include "NexusUIWidgets.h"
#include "NexusWeaponComponent.h"
#include "NexusWeaponHUDComponent.h"
#include "NexusZoneBannerComponent.h"
#include "NexusZoneRegistry.h"
#include "NexusZoneVolume.h"

#define LOCTEXT_NAMESPACE "NexusHUD"

namespace
{
using namespace NexusUI;
using FSelf = TWeakObjectPtr<UNexusHUDComponent>;

/** Text painted at Centre (its top middle), with the HUD's soft shadow. */
void PaintLabel(FSlateWindowElementList& Out, int32 Layer, const FGeometry& Geometry, const FString& Text, const FSlateFontInfo& Font,
                FVector2f TopMiddle, const FLinearColor& Color)
{
    const FVector2f Size(FSlateApplication::Get().GetRenderer()->GetFontMeasureService()->Measure(Text, Font));
    const FVector2f At = TopMiddle - FVector2f(Size.X * 0.5f, 0.f);
    FSlateDrawElement::MakeText(Out, Layer, Geometry.ToPaintGeometry(Size, FSlateLayoutTransform(At + FVector2f(0.f, 1.f))), Text, Font,
                                ESlateDrawEffect::None, FLinearColor(0.f, 0.f, 0.f, 0.7f * Color.A));
    FSlateDrawElement::MakeText(Out, Layer + 1, Geometry.ToPaintGeometry(Size, FSlateLayoutTransform(At)), Text, Font, ESlateDrawEffect::None, Color);
}

/** A ruler of the compass points within 90 degrees either side of the view, fading out at its ends. */
class SNexusCompass : public SLeafWidget
{
public:
    SLATE_BEGIN_ARGS(SNexusCompass) {}
    SLATE_ATTRIBUTE(float, Heading)
    SLATE_END_ARGS()

    void Construct(const FArguments& Args) { Heading = Args._Heading; }

    virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(460.f, 36.f); }

    virtual int32 OnPaint(const FPaintArgs&, const FGeometry& Geometry, const FSlateRect&, FSlateWindowElementList& Out, int32 Layer,
                          const FWidgetStyle&, bool) const override
    {
        const float Half = float(Geometry.GetLocalSize().X) * 0.5f;
        const float View = Heading.Get();
        const FSlateBrush* White = FCoreStyle::Get().GetBrush("WhiteBrush");
        auto Bar = [&](float X, float Y, float Width, float Height, const FLinearColor& Color) {
            FSlateDrawElement::MakeBox(Out, Layer + 1, Geometry.ToPaintGeometry(FVector2f(Width, Height), FSlateLayoutTransform(FVector2f(X, Y))), White,
                                       ESlateDrawEffect::None, Color);
        };

        static const TCHAR* Points[] = {TEXT("N"), TEXT("NE"), TEXT("E"), TEXT("SE"), TEXT("S"), TEXT("SW"), TEXT("W"), TEXT("NW")};
        for (int32 Deg = 0; Deg < 360; Deg += 15)
        {
            const float Delta = FMath::UnwindDegrees(static_cast<float>(Deg) - View);
            const float Fade = FMath::Clamp((1.f - FMath::Abs(Delta) / 90.f) / 0.24f, 0.f, 1.f);
            if (Fade <= 0.f)
            {
                continue;
            }
            const float X = Half + Delta / 90.f * Half;
            if (Deg % 45 != 0)
            {
                Bar(X - 0.5f, 10.f, 1.f, 6.f, FLinearColor(1.f, 1.f, 1.f, 0.35f * Fade));
                continue;
            }
            const bool bCardinal = Deg % 90 == 0;
            Bar(X - 1.f, 6.f, 2.f, 11.f, bCardinal ? Ink().CopyWithNewOpacity(Fade) : FLinearColor(1.f, 1.f, 1.f, 0.55f * Fade));
            PaintLabel(Out, Layer + 1, Geometry, Points[Deg / 45], Px(bCardinal ? 12.f : 9.f, bCardinal), FVector2f(X, 18.f),
                       (bCardinal ? Ink() : Hex(TEXT("b6c3cd"))).CopyWithNewOpacity(Fade));
        }
        // The pointer: a small cyan triangle, tip down on the ruler.
        for (int32 Row = 0; Row < 5; ++Row)
        {
            const float Width = 8.f - Row * 1.6f;
            Bar(Half - Width * 0.5f, float(Row), Width, 1.05f, Cyan());
        }
        return Layer + 2;
    }

private:
    TAttribute<float> Heading;
};

/** Four short ticks around the aim point. */
class SNexusCrosshair : public SLeafWidget
{
public:
    SLATE_BEGIN_ARGS(SNexusCrosshair) {}
    SLATE_ATTRIBUTE(FLinearColor, Color)
    SLATE_END_ARGS()

    void Construct(const FArguments& Args) { Color = Args._Color; }

    virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(20.f, 20.f); }

    virtual int32 OnPaint(const FPaintArgs&, const FGeometry& Geometry, const FSlateRect&, FSlateWindowElementList& Out, int32 Layer,
                          const FWidgetStyle&, bool) const override
    {
        const FSlateBrush* White = FCoreStyle::Get().GetBrush("WhiteBrush");
        const FLinearColor C = Color.Get();
        const FVector2f Mid = FVector2f(Geometry.GetLocalSize()) * 0.5f;
        auto Box = [&](FVector2f Centre, FVector2f BoxSize, const FLinearColor& Tint, int32 L) {
            FSlateDrawElement::MakeBox(Out, L, Geometry.ToPaintGeometry(BoxSize, FSlateLayoutTransform(Mid + Centre - BoxSize * 0.5f)), White,
                                       ESlateDrawEffect::None, Tint);
        };
        for (const FVector2f& Dir : {FVector2f(1, 0), FVector2f(-1, 0), FVector2f(0, 1), FVector2f(0, -1)})
        {
            const FVector2f Size = Dir.X != 0 ? FVector2f(5, 2) : FVector2f(2, 5);
            // The shadow first, slightly larger, so the crosshair reads on bright ground.
            Box(Dir * 5.5f, Size + FVector2f(1.5f, 1.5f), FLinearColor(0.f, 0.f, 0.f, 0.4f * C.A), Layer);
            Box(Dir * 5.5f, Size, C, Layer + 1);
        }
        return Layer + 1;
    }

private:
    TAttribute<FLinearColor> Color;
};

/** Four diagonal ticks round the crosshair when a hit lands; larger and red for a kill. Fades with Strength. */
class SNexusHitMarker : public SLeafWidget
{
public:
    SLATE_BEGIN_ARGS(SNexusHitMarker) {}
    SLATE_ATTRIBUTE(float, Strength)
    SLATE_ATTRIBUTE(bool, Kill)
    SLATE_END_ARGS()

    void Construct(const FArguments& Args)
    {
        Strength = Args._Strength;
        Kill = Args._Kill;
        SetVisibility(EVisibility::HitTestInvisible);
    }

    virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(72.f, 72.f); }

    virtual int32 OnPaint(const FPaintArgs&, const FGeometry& Geometry, const FSlateRect&, FSlateWindowElementList& Out, int32 Layer,
                          const FWidgetStyle&, bool) const override
    {
        const float A = Strength.Get();
        if (A <= 0.f)
        {
            return Layer;
        }
        const bool bKill = Kill.Get();
        const FVector2f Mid = FVector2f(Geometry.GetLocalSize()) * 0.5f;
        // It pops out a little as it fades.
        const float Inner = (bKill ? 12.f : 10.f) + (1.f - A) * 4.f;
        const float Outer = Inner + (bKill ? 14.f : 9.f);
        const FLinearColor Tint = bKill ? Red() : FLinearColor::White;
        for (const FVector2f& Dir : {FVector2f(1, 1), FVector2f(-1, 1), FVector2f(1, -1), FVector2f(-1, -1)})
        {
            const FVector2f D = Dir.GetSafeNormal();
            const TArray<FVector2f> Points = {Mid + D * Inner, Mid + D * Outer};
            FSlateDrawElement::MakeLines(Out, Layer, Geometry.ToPaintGeometry(), Points, ESlateDrawEffect::None,
                                         FLinearColor(0.f, 0.f, 0.f, 0.5f * A), true, bKill ? 5.5f : 4.5f);
            FSlateDrawElement::MakeLines(Out, Layer + 1, Geometry.ToPaintGeometry(), Points, ESlateDrawEffect::None,
                                         Tint.CopyWithNewOpacity(A), true, bKill ? 3.f : 2.5f);
        }
        return Layer + 1;
    }

private:
    TAttribute<float> Strength;
    TAttribute<bool> Kill;
};

/** The damage of each hit that landed, floating up from where it struck and fading. */
class SNexusDamageNumbers : public SLeafWidget
{
public:
    SLATE_BEGIN_ARGS(SNexusDamageNumbers) {}
    SLATE_END_ARGS()

    void Construct(const FArguments&, FSelf InHud, TWeakObjectPtr<APlayerController> InPC)
    {
        Hud = InHud;
        PC = InPC;
        SetVisibility(EVisibility::HitTestInvisible);
    }

    virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D::ZeroVector; }

    virtual int32 OnPaint(const FPaintArgs&, const FGeometry& Geometry, const FSlateRect&, FSlateWindowElementList& Out, int32 Layer,
                          const FWidgetStyle&, bool) const override
    {
        const UNexusHUDComponent* H = Hud.Get();
        const APlayerController* Controller = PC.Get();
        const ULocalPlayer* Player = Controller ? Controller->GetLocalPlayer() : nullptr;
        const TSharedPtr<SViewport> Viewport =
            Player && Player->ViewportClient ? Player->ViewportClient->GetGameViewportWidget() : nullptr;
        if (!H || !Viewport.IsValid() || H->GetDamageNumbers().IsEmpty())
        {
            return Layer;
        }
        const FGeometry& ViewGeometry = Viewport->GetCachedGeometry();
        const float PixelScale = ViewGeometry.Scale > 0.f ? ViewGeometry.Scale : 1.f;
        const double Now = H->HudNow();
        for (const UNexusHUDComponent::FDamageNumber& N : H->GetDamageNumbers())
        {
            const float T = FMath::Clamp(float((Now - N.Start) / FMath::Max(H->DamageNumberSeconds, 0.05f)), 0.f, 1.f);
            FVector2D Pixel;
            if (T >= 1.f || !Controller->ProjectWorldLocationToScreen(N.World, Pixel, /*bPlayerViewportRelative=*/true))
            {
                continue;
            }
            // Viewport pixels -> the viewport widget's space -> this widget's.
            const FVector2f Local = Geometry.AbsoluteToLocal(ViewGeometry.LocalToAbsolute(FVector2f(Pixel) / PixelScale));
            // Drifts up; hits in quick succession step sideways so they don't stack.
            const FVector2f At = Local + FVector2f(N.Offset, -(18.f + 56.f * T));
            const float Alpha = 1.f - T * T;
            const FLinearColor Color = (N.bKill ? Red() : Hex(TEXT("fde68a"))).CopyWithNewOpacity(Alpha);
            PaintLabel(Out, Layer, Geometry, FString::Printf(TEXT("%d"), FMath::RoundToInt(N.Amount)),
                       Px(N.bKill ? 34.f : 26.f, /*bBold=*/true), At, Color);
        }
        return Layer + 1;
    }

private:
    FSelf Hud;
    TWeakObjectPtr<APlayerController> PC;
};

/** Fire round the edges of the view. */
class SNexusBurnEdge : public SLeafWidget
{
public:
    SLATE_BEGIN_ARGS(SNexusBurnEdge) {}
    SLATE_ATTRIBUTE(float, Strength)
    SLATE_END_ARGS()

    void Construct(const FArguments& Args)
    {
        Strength = Args._Strength;
        SetVisibility(EVisibility::HitTestInvisible);
    }

    virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D::ZeroVector; }

    virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& Geometry, const FSlateRect&, FSlateWindowElementList& Out, int32 Layer,
                          const FWidgetStyle&, bool) const override
    {
        const float Now = float(Args.GetCurrentTime());
        const float Amount = Strength.Get();
        if (Amount <= 0.f)
        {
            return Layer;
        }
        const FVector2f Full(Geometry.GetLocalSize());
        int32 Edge = 0;
        auto Side = [&](FVector2f At, FVector2f Size, EOrientation Way, bool bFromStart, float Alpha) {
            const float Flicker = 0.8f + 0.35f * FMath::PerlinNoise1D(Now * 3.5f + 17.3f * Edge++);
            const FLinearColor Hot(1.f, 0.2f, 0.02f, Alpha * Amount * Flicker), Clear(1.f, 0.2f, 0.02f, 0.f);
            const float End = Way == Orient_Vertical ? Size.X : Size.Y;
            const TArray<FSlateGradientStop> Stops = {{FVector2f::ZeroVector, bFromStart ? Hot : Clear}, {FVector2f(End, End), bFromStart ? Clear : Hot}};
            FSlateDrawElement::MakeGradient(Out, Layer, Geometry.ToPaintGeometry(Size, FSlateLayoutTransform(At)), Stops, Way, ESlateDrawEffect::None);
        };
        // Vertical stops run across, horizontal ones down.
        const float Across = Full.X * 0.16f, Down = Full.Y * 0.24f;
        Side(FVector2f::ZeroVector, FVector2f(Across, Full.Y), Orient_Vertical, true, 0.55f);
        Side(FVector2f(Full.X - Across, 0.f), FVector2f(Across, Full.Y), Orient_Vertical, false, 0.55f);
        Side(FVector2f(0.f, Full.Y - Down), FVector2f(Full.X, Down), Orient_Horizontal, false, 0.3f);
        return Layer;
    }

private:
    TAttribute<float> Strength;
};

/** What a hotbar slot shows; read every frame. */
struct FSlotLook
{
    TAttribute<FText> Key;
    /** Drawn or equipped: the ring turns cyan. */
    TAttribute<bool> On = false;
    TAttribute<bool> Unlocked = true;
    /** 1: just used; the ring refills as it falls to 0. */
    TAttribute<float> Cooldown01 = 0.f;
};

/** One hotbar slot: a round 38px ring around an icon, its key underneath. */
TSharedRef<SWidget> HotbarSlot(TSharedRef<SWidget> Symbol, FSlotLook Look)
{
    return SNew(SVerticalBox)
        + SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
        [
            SNew(SOverlay)
            + SOverlay::Slot()
            [
                // A faint dark disc keeps the icon readable over bright ground.
                SNew(SBorder).BorderImage(Rounded(19.f)).BorderBackgroundColor(FLinearColor(0.f, 0.f, 0.f, 0.28f))
            ]
            + SOverlay::Slot()
            [
                SNew(SRing).Size(38.f).Thickness(1.5f).Track(FLinearColor(1.f, 1.f, 1.f, 0.16f))
                .Fraction_Lambda([Look]() { return 1.f - Look.Cooldown01.Get(); })
                .Dashed_Lambda([Look]() { return !Look.Unlocked.Get(); })
                .Color_Lambda([Look]() { return !Look.Unlocked.Get() ? Faint() : Look.On.Get() ? Cyan() : FLinearColor(1.f, 1.f, 1.f, 0.3f); })
            ]
            + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)[Symbol]
        ]
        + SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0.f, 3.f, 0.f, 0.f)
        [
            HudText(Look.Key, 9.f, TAttribute<FSlateColor>::CreateLambda([Look]() { return FSlateColor(Look.On.Get() ? Hex(TEXT("a5f3fc")) : Hex(TEXT("b6c3cd"))); }))
        ];
}

/** North-up: a thin ring with "N" above, this player's heading as an arrow, and nearby players as dots. */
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

    virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(96.f, 96.f + NorthHeight); }

    virtual int32 OnPaint(const FPaintArgs&, const FGeometry& Geometry, const FSlateRect&, FSlateWindowElementList& Out, int32 Layer,
                          const FWidgetStyle&, bool) const override
    {
        const FVector2f Mid(48.f, 48.f + NorthHeight);
        constexpr float Radius = 47.5f;
        const float Range = FMath::Max(RangeMetres.Get(), 1.f);

        FSlateDrawElement::MakeBox(Out, Layer, Geometry.ToPaintGeometry(FVector2f(96.f, 96.f), FSlateLayoutTransform(FVector2f(0.f, NorthHeight))),
                                   Rounded(48.f), ESlateDrawEffect::None, FLinearColor(0.f, 0.f, 0.f, 0.2f));
        TArray<FVector2D> Ring;
        for (int32 I = 0; I <= 64; ++I)
        {
            const float Angle = 2.f * UE_PI * I / 64.f;
            Ring.Add(FVector2D(Mid + FVector2f(FMath::Sin(Angle), -FMath::Cos(Angle)) * Radius));
        }
        FSlateDrawElement::MakeLines(Out, Layer + 1, Geometry.ToPaintGeometry(), Ring, ESlateDrawEffect::None, FLinearColor(1.f, 1.f, 1.f, 0.3f), true, 1.f);
        PaintLabel(Out, Layer + 1, Geometry, TEXT("N"), Px(9.f, true), FVector2f(48.f, 0.f), Hex(TEXT("b6c3cd")));

        // Nearby players: east/north metres mapped onto the ring, clamped to its edge rather than hidden past range.
        for (const FNexusMinimapBlip& Blip : Blips.Get())
        {
            FVector2f Offset(Blip.OffsetMetres.X / Range * Radius, -Blip.OffsetMetres.Y / Range * Radius);
            const float Len = Offset.Size();
            if (Len > Radius)
            {
                Offset *= Radius / FMath::Max(Len, KINDA_SMALL_NUMBER);
            }
            FSlateDrawElement::MakeBox(Out, Layer + 2, Geometry.ToPaintGeometry(FVector2f(5.f, 5.f), FSlateLayoutTransform(Mid + Offset - FVector2f(2.5f, 2.5f))),
                                       Rounded(2.5f), ESlateDrawEffect::None, Gold());
        }

        const FVector2f Arrow(14.f, 14.f);
        FSlateDrawElement::MakeRotatedBox(Out, Layer + 3, Geometry.ToPaintGeometry(Arrow, FSlateLayoutTransform(Mid - Arrow * 0.5f)),
                                          IconBrush(TEXT("triangle"), 14.f), ESlateDrawEffect::None, FMath::DegreesToRadians(Heading.Get()),
                                          TOptional<FVector2f>(), FSlateDrawElement::RelativeToElement, Hex(TEXT("5eead4")));
        return Layer + 3;
    }

private:
    static constexpr float NorthHeight = 14.f;
    TAttribute<float> Heading;
    TAttribute<float> RangeMetres;
    TAttribute<TArray<FNexusMinimapBlip>> Blips;
};

/** An interact prompt is "key, two spaces, action"; Part 0 is the key (empty when there is none), 1 the action. */
FText PromptPart(const FText& Prompt, int32 Part)
{
    FString Key, Action;
    if (!Prompt.ToString().Split(TEXT("  "), &Key, &Action))
    {
        return Part == 0 ? FText::GetEmpty() : Prompt;
    }
    return FText::FromString((Part == 0 ? Key : Action).TrimStartAndEnd());
}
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
    const UNexusLoadoutComponent* Loadout = Owner ? Owner->FindComponentByClass<UNexusLoadoutComponent>() : nullptr;
    return IsLocalPlayerPawn() && !(Avatar && Avatar->IsEditorOpen()) && !(Menu && Menu->IsOpen()) &&
           !(Inventory && Inventory->IsOpen()) && !(QuestLog && QuestLog->IsOpen()) && !(SkillTree && SkillTree->IsOpen()) &&
           !(Loadout && Loadout->IsOpen());
}

FLinearColor UNexusHUDComponent::GetCrosshairColor() const
{
    const UNexusTerrainToolComponent* Tool = GetOwner()->FindComponentByClass<UNexusTerrainToolComponent>();
    const UNexusPauseMenuComponent* Menu = GetOwner()->FindComponentByClass<UNexusPauseMenuComponent>();
    const bool bColorblind = Menu && Menu->bColorblindPalette;
    switch (Tool ? Tool->GetTarget() : ENexusTerrainTarget::None)
    {
    case ENexusTerrainTarget::Editable:
        return bColorblind ? Hex(TEXT("0072b2")) : EditableColor;
    case ENexusTerrainTarget::Forbidden:
        return bColorblind ? Hex(TEXT("e69f00")) : ForbiddenColor;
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

const UNexusItemDefinition* UNexusHUDComponent::GetWeaponSlotItem() const
{
    const UNexusWeaponComponent* Weapon = GetOwner()->FindComponentByClass<UNexusWeaponComponent>();
    const UNexusItemDefinition* Item = Weapon ? Weapon->GetEquippedItem() : nullptr;
    if (Weapon && !Item)
    {
        // Nothing equipped: name what the key would take out of the bag.
        if (const UNexusInventoryComponent* Inventory = GetOwner()->FindComponentByClass<UNexusInventoryComponent>())
        {
            const FNexusInventorySlot* First = Inventory->BagSlots.FindByPredicate(
                [](const FNexusInventorySlot& Slot) { return Slot.bOccupied && Slot.Item && Slot.Item->IsEquippable(); });
            Item = First ? First->Item.Get() : nullptr;
        }
    }
    return Item;
}

FText UNexusHUDComponent::GetWeaponSlotText() const
{
    const UNexusItemDefinition* Item = GetWeaponSlotItem();
    if (!Item)
    {
        return FText::GetEmpty();
    }
    const FText Key = FNexusInputLabels::KeyFor(Controls, WeaponAction);
    return Key.IsEmpty() ? Item->DisplayName : FText::Format(LOCTEXT("Hotbar", "{0}   {1}"), Key, Item->DisplayName);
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

double UNexusHUDComponent::HudNow() const
{
    return FPlatformTime::Seconds();
}

void UNexusHUDComponent::ShowHit(FVector WorldLocation, float Damage, bool bKill)
{
    const double Now = HudNow();
    // A kill marker still showing isn't cut short by a plain hit straight after.
    bKillMarker = bKill || (bKillMarker && GetHitMarker01() > 0.f);
    HitMarkerAt = Now;
    // Step sideways from the last number if it's still fresh, so a burst of hits stays readable.
    const bool bFresh = !DamageNumbers.IsEmpty() && Now - DamageNumbers.Last().Start < 0.35;
    NextNumberSide = bFresh ? (NextNumberSide + 1) % 3 : 0;
    const float Offset = (NextNumberSide == 0 ? 0.f : NextNumberSide == 1 ? 26.f : -26.f);
    DamageNumbers.Add(FDamageNumber{WorldLocation, Damage, bKill, Now, Offset});
    constexpr int32 MaxNumbers = 24;
    if (DamageNumbers.Num() > MaxNumbers)
    {
        DamageNumbers.RemoveAt(0, DamageNumbers.Num() - MaxNumbers);
    }
}

float UNexusHUDComponent::GetHitMarker01() const
{
    const float Length = FMath::Max(bKillMarker ? KillMarkerSeconds : HitMarkerSeconds, 0.01f);
    return FMath::Clamp(1.f - float(HudNow() - HitMarkerAt) / Length, 0.f, 1.f);
}

void UNexusHUDComponent::HandleNpcHit(int64 Instance, float Damage, float HealthLeft, bool bKilled, FVector Location)
{
    ShowHit(Location, Damage, bKilled);
}

void UNexusHUDComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
    Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
    const double Now = HudNow();
    DamageNumbers.RemoveAll([this, Now](const FDamageNumber& N) { return Now - N.Start > DamageNumberSeconds; });
    if (!bListeningForHits && IsLocalPlayerPawn())
    {
        UGameInstance* GI = GetWorld() ? GetWorld()->GetGameInstance() : nullptr;
        if (UNexusNetSubsystem* Net = GI ? GI->GetSubsystem<UNexusNetSubsystem>() : nullptr)
        {
            Net->OnNpcHit.AddUniqueDynamic(this, &UNexusHUDComponent::HandleNpcHit);
            bListeningForHits = true;
        }
    }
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

    FSelf Self(this);
    auto Get = [Self](FText (UNexusHUDComponent::*Fn)() const) {
        return TAttribute<FText>::CreateLambda([Self, Fn]() { return Self.IsValid() ? (Self.Get()->*Fn)() : FText::GetEmpty(); });
    };
    auto KeyOf = [Self](TObjectPtr<UInputAction> UNexusHUDComponent::*Action) {
        return TAttribute<FText>::CreateLambda([Self, Action]() {
            return Self.IsValid() ? FNexusInputLabels::KeyFor(Self->Controls, Self.Get()->*Action) : FText::GetEmpty();
        });
    };
    const FSlateColor SlotInk(Hex(TEXT("dce3eb")));

    // The hotbar: one slot per thing the player really has. First the terrain tool.
    FSlotLook ToolLook;
    ToolLook.Key = KeyOf(&UNexusHUDComponent::EquipAction);
    ToolLook.On = TAttribute<bool>::CreateLambda([Self]() { return Self.IsValid() && Self->IsToolEquipped(); });
    TSharedRef<SHorizontalBox> HotbarRow = SNew(SHorizontalBox)
        + SHorizontalBox::Slot().AutoWidth().Padding(7.f, 0.f)
        [
            SNew(SBox).Visibility_Lambda([Self]() { return DrawnIf(Self.IsValid() && !Self->GetHotbarText().IsEmpty()); })
            [
                HotbarSlot(Icon(TEXT("pick"), 16.f, SlotInk), ToolLook)
            ]
        ];

    // The weapon in hand, or the one its key would take out of the bag.
    auto WeaponStyleIs = [Self](bool bMelee) {
        const UNexusItemDefinition* Item = Self.IsValid() ? Self->GetWeaponSlotItem() : nullptr;
        return Item && (Item->Weapon.Style == ENexusWeaponStyle::Melee) == bMelee;
    };
    FSlotLook WeaponLook;
    WeaponLook.Key = KeyOf(&UNexusHUDComponent::WeaponAction);
    WeaponLook.On = TAttribute<bool>::CreateLambda([Self]() {
        const UNexusWeaponComponent* Weapon = Self.IsValid() ? Self->GetOwner()->FindComponentByClass<UNexusWeaponComponent>() : nullptr;
        return Weapon && Weapon->IsDrawn();
    });
    HotbarRow->AddSlot().AutoWidth().Padding(7.f, 0.f)
    [
        SNew(SBox).Visibility_Lambda([Self]() { return DrawnIf(Self.IsValid() && Self->GetWeaponSlotItem()); })
        [
            HotbarSlot(SNew(SOverlay)
                       + SOverlay::Slot()
                       [
                           SNew(SBox).Visibility_Lambda([WeaponStyleIs]() { return DrawnIf(WeaponStyleIs(false)); })[Icon(TEXT("pistol"), 17.f, SlotInk)]
                       ]
                       + SOverlay::Slot()
                       [
                           SNew(SBox).Visibility_Lambda([WeaponStyleIs]() { return DrawnIf(WeaponStyleIs(true)); })[Icon(TEXT("blade"), 17.f, SlotInk)]
                       ],
                       WeaponLook)
        ]
    ];

    // Up to four abilities, each shown only once it is set up.
    for (int32 I = 0; I < 4; ++I)
    {
        auto Ability = [Self, I]() -> const FNexusAbilitySlot* {
            return Self.IsValid() && Self->AbilitySlots.IsValidIndex(I) ? &Self->AbilitySlots[I] : nullptr;
        };
        FSlotLook Look;
        Look.Key = TAttribute<FText>::CreateLambda([Self, Ability]() {
            return Ability() ? FNexusInputLabels::KeyFor(Self->Controls, Ability()->Action) : FText::GetEmpty();
        });
        Look.Unlocked = TAttribute<bool>::CreateLambda([Ability]() { return Ability() && Ability()->bUnlocked; });
        Look.Cooldown01 = TAttribute<float>::CreateLambda([Ability]() { return Ability() ? Ability()->CooldownRemaining01 : 0.f; });
        HotbarRow->AddSlot().AutoWidth().Padding(7.f, 0.f)
        [
            SNew(SBox).Visibility_Lambda([Ability]() { return DrawnIf(Ability() != nullptr); })[HotbarSlot(Icon(TEXT("star"), 16.f, SlotInk), Look)]
        ];
    }

    // The equipped weapon's ammunition, heat or focus closes the row.
    if (UNexusWeaponHUDComponent* WeaponHUD = GetOwner()->FindComponentByClass<UNexusWeaponHUDComponent>())
    {
        HotbarRow->AddSlot().AutoWidth()[WeaponHUD->BuildReadout()];
    }

    const TSharedRef<SWidget> Objective =
        SNew(SVerticalBox)
        .Visibility_Lambda([Self]() { return DrawnIf(Self.IsValid() && !Self->ObjectiveText.IsEmpty()); })
        + SVerticalBox::Slot().AutoHeight()
        [
            HudText(TAttribute<FText>::CreateLambda([Self]() { return Self.IsValid() ? Self->ObjectiveText : FText::GetEmpty(); }), 11.f, FSlateColor(Hex(TEXT("dce3eb"))))
        ]
        + SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Left).Padding(0.f, 7.f, 0.f, 0.f)
        [
            SNew(SBox).Visibility_Lambda([Self]() { return DrawnIf(Self.IsValid() && Self->ObjectiveProgress01 >= 0.f); })
            [
                SNew(SBar).Width(140.f).Height(2.f).Color(Hex(TEXT("5eead4"))).Fraction_Lambda([Self]() { return Self.IsValid() ? Self->ObjectiveProgress01 : 0.f; })
            ]
        ];

    // One callout for every interaction, just under the crosshair: the key in a small frame, then what it does.
    auto Prompt = [Self](int32 Part) {
        return TAttribute<FText>::CreateLambda([Self, Part]() { return Self.IsValid() ? PromptPart(Self->InteractPromptText, Part) : FText::GetEmpty(); });
    };
    const TSharedRef<SWidget> Interact =
        SNew(SHorizontalBox)
        .Visibility_Lambda([Self]() { return DrawnIf(Self.IsValid() && !Self->InteractPromptText.IsEmpty()); })
        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
        [
            SNew(SBorder)
            .Visibility_Lambda([Prompt]() { return DrawnIf(!Prompt(0).Get().IsEmpty()); })
            .BorderImage(Rounded(4.f)).BorderBackgroundColor(FLinearColor(1.f, 1.f, 1.f, 0.55f)).Padding(1.f)
            [
                SNew(SBorder).BorderImage(Rounded(3.f)).BorderBackgroundColor(FLinearColor(0.01f, 0.012f, 0.016f, 0.9f)).Padding(FMargin(6.f, 2.f))
                [
                    Txt(Prompt(0), 10.f, FSlateColor(Ink()), true)
                ]
            ]
        ]
        + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(8.f, 0.f, 0.f, 0.f)[HudText(Prompt(1), 12.f, FSlateColor(Ink()))];

    const TSharedRef<SWidget> Layer =
        SNew(SOverlay)
        + SOverlay::Slot()[SNew(SNexusBurnEdge).Strength_Lambda([Self]() { return Self.IsValid() ? Self->Burning01 : 0.f; })]
        + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Top).Padding(0.f, 14.f, 0.f, 0.f)
        [
            SNew(SVerticalBox)
            + SVerticalBox::Slot().AutoHeight()
            [
                SNew(SNexusCompass).Heading_Lambda([Self]() { return Self.IsValid() ? Self->GetHeading() : 0.f; })
            ]
            + SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
            [
                HudText(TAttribute<FText>::CreateLambda([Self]() {
                            return FText::FromString(FString::Printf(TEXT("%03d°"), Self.IsValid() ? FMath::RoundToInt(Self->GetHeading()) % 360 : 0));
                        }), 9.f, FSlateColor(Hex(TEXT("9ae6db"))))
            ]
            + SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0.f, 6.f, 0.f, 0.f)
            [
                HudText(TAttribute<FText>::CreateLambda([Self]() { return Self.IsValid() ? Self->GetLocationText().ToUpper() : FText::GetEmpty(); }), 12.f, FSlateColor(Hex(TEXT("f3e8c8"))))
            ]
        ]
        + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
        [
            SNew(SNexusCrosshair).Color_Lambda([Self]() { return Self.IsValid() ? Self->GetCrosshairColor() : FLinearColor::Transparent; })
        ]
        + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
        [
            SNew(SNexusHitMarker)
            .Strength_Lambda([Self]() { return Self.IsValid() ? Self->GetHitMarker01() : 0.f; })
            .Kill_Lambda([Self]() { return Self.IsValid() && Self->IsKillMarker(); })
        ]
        + SOverlay::Slot()[SNew(SNexusDamageNumbers, Self, TWeakObjectPtr<APlayerController>(const_cast<APlayerController*>(PC)))]
        + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center).Padding(0.f, 90.f, 0.f, 0.f)[Interact]
        + SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Top).Padding(32.f, 66.f, 0.f, 0.f)[Objective]
        // The wallet: a single global Shards balance, not per-realm (economy-system.md §1).
        + SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Top).Padding(0.f, 66.f, 32.f, 0.f)
        [
            SNew(SHorizontalBox)
            + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[Icon(TEXT("diamond"), 12.f, FSlateColor(Gold()))]
            + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(5.f, 0.f, 0.f, 0.f)
            [
                HudText(Get(&UNexusHUDComponent::GetWalletText), 12.f, FSlateColor(Hex(TEXT("fde68a"))))
            ]
        ]
        // Vitals: a bare health bar. (The level ring docks to its right; see UNexusLevelXPComponent.)
        + SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Bottom).Padding(32.f, 0.f, 0.f, 34.f)
        [
            SNew(SBar).Width(200.f).Height(4.f).Color(Red()).Fraction_Lambda([Self]() { return Self.IsValid() ? Self->Health01 : 1.f; })
        ]
        + SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Bottom).Padding(32.f, 0.f, 0.f, 44.f)
        [
            SNew(SBox).Visibility_Lambda([Self]() { return DrawnIf(Self.IsValid() && Self->Burning01 > 0.f); })
            [
                HudText(LOCTEXT("Burning", "BURNING"), 14.f, FSlateColor(Hex(TEXT("fff1d6"))), true)
            ]
        ]
        + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Bottom).Padding(0.f, 0.f, 0.f, 86.f)
        [
            HudText(Get(&UNexusHUDComponent::GetToolText), 11.5f, FSlateColor(Hex(TEXT("dce3eb"))), false, ETextJustify::Center)
        ]
        + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Bottom).Padding(0.f, 0.f, 0.f, 18.f)[HotbarRow]
        + SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Bottom).Padding(0.f, 0.f, 32.f, 34.f)
        [
            SNew(SNexusMinimap)
            .Heading_Lambda([Self]() { return Self.IsValid() ? Self->GetHeading() : 0.f; })
            .RangeMetres_Lambda([Self]() { return Self.IsValid() ? Self->MinimapRangeMetres : 40.f; })
            .Blips_Lambda([Self]() { return Self.IsValid() ? Self->GetMinimapBlips() : TArray<FNexusMinimapBlip>(); })
        ]
        + SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Bottom).Padding(0.f, 0.f, 32.f, 12.f)
        [
            HudText(Get(&UNexusHUDComponent::GetHintsText), 9.f, FSlateColor(Hex(TEXT("b6c3cd"), 0.8f)), false, ETextJustify::Right)
        ];

    Widget = SNew(SBox).Visibility_Lambda([Self]() { return DrawnIf(Self.IsValid() && Self->IsHUDVisible()); })[HudLayer(Self, Layer)];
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
    UGameInstance* GI = GetWorld() ? GetWorld()->GetGameInstance() : nullptr;
    if (UNexusNetSubsystem* Net = GI ? GI->GetSubsystem<UNexusNetSubsystem>() : nullptr)
    {
        Net->OnNpcHit.RemoveDynamic(this, &UNexusHUDComponent::HandleNpcHit);
    }
    bListeningForHits = false;
    Super::EndPlay(Reason);
}

#undef LOCTEXT_NAMESPACE
