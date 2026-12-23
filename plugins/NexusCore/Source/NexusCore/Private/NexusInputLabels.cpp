#include "NexusInputLabels.h"

#include "InputAction.h"
#include "InputCoreTypes.h"
#include "InputMappingContext.h"

FText FNexusInputLabels::KeyName(const FKey& Key)
{
    static const TMap<FName, FString> Friendly = {
        {EKeys::Gamepad_Left2D.GetFName(), TEXT("Left Stick")},
        {EKeys::Gamepad_Right2D.GetFName(), TEXT("Right Stick")},
        {EKeys::Gamepad_FaceButton_Bottom.GetFName(), TEXT("A")},
        {EKeys::Gamepad_FaceButton_Right.GetFName(), TEXT("B")},
        {EKeys::Gamepad_FaceButton_Left.GetFName(), TEXT("X")},
        {EKeys::Gamepad_FaceButton_Top.GetFName(), TEXT("Y")},
        {EKeys::Gamepad_LeftTrigger.GetFName(), TEXT("LT")},
        {EKeys::Gamepad_RightTrigger.GetFName(), TEXT("RT")},
        {EKeys::Gamepad_LeftShoulder.GetFName(), TEXT("LB")},
        {EKeys::Gamepad_RightShoulder.GetFName(), TEXT("RB")},
        {EKeys::Gamepad_DPad_Up.GetFName(), TEXT("D-pad Up")},
        {EKeys::Gamepad_DPad_Down.GetFName(), TEXT("D-pad Down")},
        {EKeys::Gamepad_DPad_Left.GetFName(), TEXT("D-pad Left")},
        {EKeys::Gamepad_DPad_Right.GetFName(), TEXT("D-pad Right")},
        {EKeys::Gamepad_Special_Left.GetFName(), TEXT("View")},
        {EKeys::Gamepad_Special_Right.GetFName(), TEXT("Start")},
        {EKeys::Mouse2D.GetFName(), TEXT("Mouse")},
        {EKeys::MouseWheelAxis.GetFName(), TEXT("Mouse Wheel")},
    };
    if (const FString* Name = Friendly.Find(Key.GetFName()))
    {
        return FText::FromString(*Name);
    }
    return Key.GetDisplayName(/*bLongDisplayName=*/false);
}

FText FNexusInputLabels::ActionName(const UInputAction* Action)
{
    if (!Action)
    {
        return FText::GetEmpty();
    }
    if (!Action->ActionDescription.IsEmpty())
    {
        return Action->ActionDescription;
    }
    FString Name = Action->GetName();
    Name.RemoveFromStart(TEXT("IA_"));
    return FText::FromString(FName::NameToDisplayString(Name, false));
}

FText FNexusInputLabels::KeyFor(const UInputMappingContext* Context, const UInputAction* Action, bool bGamepad)
{
    if (!Context || !Action)
    {
        return FText::GetEmpty();
    }
    for (const FEnhancedActionKeyMapping& Mapping : Context->GetMappings())
    {
        if (Mapping.Action == Action && Mapping.Key.IsGamepadKey() == bGamepad)
        {
            return KeyName(Mapping.Key);
        }
    }
    return FText::GetEmpty();
}

TArray<FNexusControlRow> FNexusInputLabels::Rows(const UInputMappingContext* Context)
{
    TArray<FNexusControlRow> Rows;
    if (!Context)
    {
        return Rows;
    }
    TArray<const UInputAction*> Order;
    TMap<const UInputAction*, TArray<FString>> Keys;
    for (const FEnhancedActionKeyMapping& Mapping : Context->GetMappings())
    {
        if (!Mapping.Action)
        {
            continue;
        }
        if (!Keys.Contains(Mapping.Action))
        {
            Order.Add(Mapping.Action);
        }
        Keys.FindOrAdd(Mapping.Action).AddUnique(KeyName(Mapping.Key).ToString());
    }
    for (const UInputAction* Action : Order)
    {
        Rows.Add({ActionName(Action), FText::FromString(FString::Join(Keys[Action], TEXT(", ")))});
    }
    return Rows;
}
