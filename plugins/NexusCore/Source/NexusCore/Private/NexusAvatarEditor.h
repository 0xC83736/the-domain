#pragma once

#include "CoreMinimal.h"
#include "NexusAvatarAppearance.h"
#include "Widgets/SCompoundWidget.h"

class UNexusAvatarComponent;
class SButton;

/**
 * The avatar editor UNexusAvatarComponent::OpenEditor shows, laid out like
 * its board around the live avatar: body, height and finish on the left,
 * three colour rows, headgear, backpack and Randomise on the right. Every change applies at once. Escape, P or the gamepad's B
 * button also close it. Works with mouse, keyboard and gamepad (Slate
 * navigation).
 */
class SNexusAvatarEditor : public SCompoundWidget
{
public:
    SLATE_BEGIN_ARGS(SNexusAvatarEditor) {}
    SLATE_ARGUMENT(TWeakObjectPtr<UNexusAvatarComponent>, Avatar)
    SLATE_END_ARGS()

    void Construct(const FArguments& Args);

    /** The widget to give keyboard and gamepad focus when the panel opens. */
    TSharedRef<SWidget> GetFocusTarget() const;

    virtual FReply OnKeyDown(const FGeometry& Geometry, const FKeyEvent& KeyEvent) override;
    virtual bool SupportsKeyboardFocus() const override { return true; }

private:
    using FEdit = TFunction<void(FNexusAvatarAppearance&)>;

    void Change(const FEdit& Edit);
    FNexusAvatarAppearance Current() const;

    TSharedRef<SWidget> ChoiceButton(const FText& Label, TFunction<bool(const FNexusAvatarAppearance&)> IsSelected,
                                     FEdit Edit);
    TSharedRef<SWidget> ColorRow(FLinearColor FNexusAvatarAppearance::*Field);

    template <typename E>
    TSharedRef<SWidget> EnumRow(E FNexusAvatarAppearance::*Field, std::initializer_list<TPair<E, FText>> Options);

    TWeakObjectPtr<UNexusAvatarComponent> Avatar;
    TSharedPtr<SButton> FirstButton;
};
