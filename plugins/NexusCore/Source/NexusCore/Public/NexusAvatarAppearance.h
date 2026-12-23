#pragma once

#include "CoreMinimal.h"
#include "NexusAvatarAppearance.generated.h"

/** Which body the avatar uses. Both share the mannequin skeleton and animations. */
UENUM(BlueprintType)
enum class ENexusAvatarBody : uint8
{
    Manny,
    Quinn,
};

/** Paint finish of the suit. */
UENUM(BlueprintType)
enum class ENexusAvatarFinish : uint8
{
    Matte,
    Metallic,
};

UENUM(BlueprintType)
enum class ENexusAvatarHeadgear : uint8
{
    None,
    Helmet,
    Antenna,
};

UENUM(BlueprintType)
enum class ENexusAvatarBackpack : uint8
{
    None,
    Pack,
    Jetpack,
};

/**
 * FNexusAvatarAppearance
 *
 * Everything that makes one player's avatar look different, kept small and
 * plain to save as JSON (ADR-007) and to send to other players as a
 * 25-byte block (ADR-011). UNexusAvatarComponent turns it into meshes and materials.
 */
USTRUCT(BlueprintType)
struct NEXUSCORE_API FNexusAvatarAppearance
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Avatar")
    ENexusAvatarBody Body = ENexusAvatarBody::Manny;

    /** Torso paint. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Avatar")
    FLinearColor SuitColor = FLinearColor(0.92f, 0.92f, 0.92f);

    /** Head and leg paint. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Avatar")
    FLinearColor TrimColor = FLinearColor(0.92f, 0.92f, 0.92f);

    /** Chest emblem and the glowing parts of headgear and backpacks. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Avatar")
    FLinearColor AccentColor = FLinearColor(0.f, 1.f, 1.f);

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Avatar")
    ENexusAvatarFinish Finish = ENexusAvatarFinish::Matte;

    /** Body scale, MinHeight..MaxHeight (1 = the mannequin's 1.8 m). */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Avatar", meta = (ClampMin = "0.9", ClampMax = "1.1"))
    float Height = 1.f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Avatar")
    ENexusAvatarHeadgear Headgear = ENexusAvatarHeadgear::None;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Avatar")
    ENexusAvatarBackpack Backpack = ENexusAvatarBackpack::None;

    static constexpr float MinHeight = 0.9f;
    static constexpr float MaxHeight = 1.1f;

    /** Clamps every field into range (enums, colours 0..1, height). */
    void Sanitize();

    /** A random but tasteful appearance: colours come from the editor's palette. */
    static FNexusAvatarAppearance Random(FRandomStream& Stream);

    /** The swatches the avatar editor offers. */
    static const TArray<FLinearColor>& Palette();

    FString ToJson() const;

    /** Reads JSON written by ToJson. Missing fields keep their defaults; the result is sanitized. */
    static bool FromJson(const FString& Json, FNexusAvatarAppearance& Out);

    /**
     * The compact block that carries a look over the network (ADR-011):
     * 25 bytes, a format version first. Colours and height are kept to
     * 1/65535 of their range, well within operator=='s tolerance.
     */
    TArray<uint8> ToBlock() const;

    /** Reads a block written by ToBlock (sanitized). False, Out untouched, for anything else. */
    static bool FromBlock(TConstArrayView<uint8> Block, FNexusAvatarAppearance& Out);

    /** The block format version ToBlock writes. */
    static constexpr uint8 BlockVersion = 1;

    bool operator==(const FNexusAvatarAppearance& Other) const;
    bool operator!=(const FNexusAvatarAppearance& Other) const { return !(*this == Other); }
};
