#include "NexusAvatarAppearance.h"

#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace
{
template <typename E>
E ClampEnum(E Value)
{
    const UEnum* Enum = StaticEnum<E>();
    const int64 Max = Enum->GetMaxEnumValue() - 1;
    return static_cast<E>(FMath::Clamp<int64>(static_cast<int64>(Value), 0, Max));
}

FLinearColor ClampColor(const FLinearColor& C)
{
    return FLinearColor(FMath::Clamp(C.R, 0.f, 1.f), FMath::Clamp(C.G, 0.f, 1.f), FMath::Clamp(C.B, 0.f, 1.f), 1.f);
}

template <typename E>
FString EnumName(E Value)
{
    return StaticEnum<E>()->GetNameStringByValue(static_cast<int64>(Value));
}

template <typename E>
void ReadEnum(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Field, E& Out)
{
    FString Name;
    if (Obj->TryGetStringField(Field, Name))
    {
        const int64 Value = StaticEnum<E>()->GetValueByNameString(Name);
        if (Value != INDEX_NONE)
        {
            Out = static_cast<E>(Value);
        }
    }
}

TArray<TSharedPtr<FJsonValue>> ColorToJson(const FLinearColor& C)
{
    return {MakeShared<FJsonValueNumber>(C.R), MakeShared<FJsonValueNumber>(C.G),
            MakeShared<FJsonValueNumber>(C.B)};
}

void ReadColor(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Field, FLinearColor& Out)
{
    const TArray<TSharedPtr<FJsonValue>>* Values;
    if (Obj->TryGetArrayField(Field, Values) && Values->Num() == 3)
    {
        Out = FLinearColor((*Values)[0]->AsNumber(), (*Values)[1]->AsNumber(), (*Values)[2]->AsNumber());
    }
}
} // namespace

void FNexusAvatarAppearance::Sanitize()
{
    Body = ClampEnum(Body);
    Finish = ClampEnum(Finish);
    Headgear = ClampEnum(Headgear);
    Backpack = ClampEnum(Backpack);
    SuitColor = ClampColor(SuitColor);
    TrimColor = ClampColor(TrimColor);
    AccentColor = ClampColor(AccentColor);
    Height = FMath::IsFinite(Height) ? FMath::Clamp(Height, MinHeight, MaxHeight) : 1.f;
}

const TArray<FLinearColor>& FNexusAvatarAppearance::Palette()
{
    static const TArray<FLinearColor> Colors = {
        FLinearColor(0.92f, 0.92f, 0.92f), // white
        FLinearColor(0.20f, 0.21f, 0.23f), // graphite
        FLinearColor(0.80f, 0.12f, 0.10f), // red
        FLinearColor(0.95f, 0.45f, 0.08f), // orange
        FLinearColor(0.95f, 0.80f, 0.15f), // yellow
        FLinearColor(0.15f, 0.65f, 0.25f), // green
        FLinearColor(0.00f, 0.90f, 0.90f), // cyan
        FLinearColor(0.12f, 0.30f, 0.85f), // blue
        FLinearColor(0.55f, 0.20f, 0.85f), // violet
        FLinearColor(0.95f, 0.35f, 0.65f), // pink
    };
    return Colors;
}

FNexusAvatarAppearance FNexusAvatarAppearance::Random(FRandomStream& Stream)
{
    const TArray<FLinearColor>& Colors = Palette();
    auto Pick = [&]() { return Colors[Stream.RandRange(0, Colors.Num() - 1)]; };
    FNexusAvatarAppearance A;
    A.Body = static_cast<ENexusAvatarBody>(Stream.RandRange(0, 1));
    A.SuitColor = Pick();
    A.TrimColor = Pick();
    A.AccentColor = Pick();
    A.Finish = static_cast<ENexusAvatarFinish>(Stream.RandRange(0, 1));
    A.Height = FMath::RoundToFloat(Stream.FRandRange(MinHeight, MaxHeight) * 100.f) / 100.f;
    A.Headgear = static_cast<ENexusAvatarHeadgear>(Stream.RandRange(0, 2));
    A.Backpack = static_cast<ENexusAvatarBackpack>(Stream.RandRange(0, 2));
    return A;
}

FString FNexusAvatarAppearance::ToJson() const
{
    const TSharedRef<FJsonObject> Obj = MakeShared<FJsonObject>();
    Obj->SetNumberField(TEXT("version"), 1);
    Obj->SetStringField(TEXT("body"), EnumName(Body));
    Obj->SetArrayField(TEXT("suit"), ColorToJson(SuitColor));
    Obj->SetArrayField(TEXT("trim"), ColorToJson(TrimColor));
    Obj->SetArrayField(TEXT("accent"), ColorToJson(AccentColor));
    Obj->SetStringField(TEXT("finish"), EnumName(Finish));
    Obj->SetNumberField(TEXT("height"), Height);
    Obj->SetStringField(TEXT("headgear"), EnumName(Headgear));
    Obj->SetStringField(TEXT("backpack"), EnumName(Backpack));

    FString Out;
    const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Out);
    FJsonSerializer::Serialize(Obj, Writer);
    return Out;
}

bool FNexusAvatarAppearance::FromJson(const FString& Json, FNexusAvatarAppearance& Out)
{
    TSharedPtr<FJsonObject> Obj;
    const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
    if (!FJsonSerializer::Deserialize(Reader, Obj) || !Obj.IsValid())
    {
        return false;
    }
    FNexusAvatarAppearance A;
    ReadEnum(Obj, TEXT("body"), A.Body);
    ReadColor(Obj, TEXT("suit"), A.SuitColor);
    ReadColor(Obj, TEXT("trim"), A.TrimColor);
    ReadColor(Obj, TEXT("accent"), A.AccentColor);
    ReadEnum(Obj, TEXT("finish"), A.Finish);
    double Height;
    if (Obj->TryGetNumberField(TEXT("height"), Height))
    {
        A.Height = static_cast<float>(Height);
    }
    ReadEnum(Obj, TEXT("headgear"), A.Headgear);
    ReadEnum(Obj, TEXT("backpack"), A.Backpack);
    A.Sanitize();
    Out = A;
    return true;
}

namespace NexusAvatarBlock
{
    constexpr int32 Bytes = 25;

    void PutUnit(TArray<uint8>& Out, float Value, float Min, float Max)
    {
        const float T = FMath::Clamp((Value - Min) / (Max - Min), 0.f, 1.f);
        const uint16 Q = static_cast<uint16>(FMath::RoundToInt(T * 65535.f));
        Out.Add(static_cast<uint8>(Q & 0xFF));
        Out.Add(static_cast<uint8>(Q >> 8));
    }

    float GetUnit(TConstArrayView<uint8> In, int32& At, float Min, float Max)
    {
        const uint16 Q = static_cast<uint16>(In[At] | (In[At + 1] << 8));
        At += 2;
        return Min + (Max - Min) * (Q / 65535.f);
    }
}

TArray<uint8> FNexusAvatarAppearance::ToBlock() const
{
    using namespace NexusAvatarBlock;
    FNexusAvatarAppearance A = *this;
    A.Sanitize();
    TArray<uint8> Out;
    Out.Reserve(Bytes);
    Out.Add(BlockVersion);
    Out.Add(static_cast<uint8>(A.Body));
    Out.Add(static_cast<uint8>(A.Finish));
    Out.Add(static_cast<uint8>(A.Headgear));
    Out.Add(static_cast<uint8>(A.Backpack));
    PutUnit(Out, A.Height, MinHeight, MaxHeight);
    for (const FLinearColor& C : {A.SuitColor, A.TrimColor, A.AccentColor})
    {
        PutUnit(Out, C.R, 0.f, 1.f);
        PutUnit(Out, C.G, 0.f, 1.f);
        PutUnit(Out, C.B, 0.f, 1.f);
    }
    check(Out.Num() == Bytes);
    return Out;
}

bool FNexusAvatarAppearance::FromBlock(TConstArrayView<uint8> Block, FNexusAvatarAppearance& Out)
{
    using namespace NexusAvatarBlock;
    if (Block.Num() != Bytes || Block[0] != BlockVersion)
    {
        return false;
    }
    FNexusAvatarAppearance A;
    A.Body = static_cast<ENexusAvatarBody>(Block[1]);
    A.Finish = static_cast<ENexusAvatarFinish>(Block[2]);
    A.Headgear = static_cast<ENexusAvatarHeadgear>(Block[3]);
    A.Backpack = static_cast<ENexusAvatarBackpack>(Block[4]);
    int32 At = 5;
    A.Height = GetUnit(Block, At, MinHeight, MaxHeight);
    for (FLinearColor* C : {&A.SuitColor, &A.TrimColor, &A.AccentColor})
    {
        C->R = GetUnit(Block, At, 0.f, 1.f);
        C->G = GetUnit(Block, At, 0.f, 1.f);
        C->B = GetUnit(Block, At, 0.f, 1.f);
        C->A = 1.f;
    }
    A.Sanitize();
    Out = A;
    return true;
}

bool FNexusAvatarAppearance::operator==(const FNexusAvatarAppearance& O) const
{
    return Body == O.Body && SuitColor.Equals(O.SuitColor, 1e-3f) && TrimColor.Equals(O.TrimColor, 1e-3f) &&
           AccentColor.Equals(O.AccentColor, 1e-3f) && Finish == O.Finish && FMath::IsNearlyEqual(Height, O.Height, 1e-3f) &&
           Headgear == O.Headgear && Backpack == O.Backpack;
}
