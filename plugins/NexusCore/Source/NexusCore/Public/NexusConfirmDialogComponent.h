#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "NexusInventoryComponent.h"
#include "NexusConfirmDialogComponent.generated.h"

class SWidget;
class ULocalPlayer;

/** The dialog's accent, one per kind of irreversible or costly action (ConfirmDialogs design board). */
UENUM(BlueprintType)
enum class ENexusConfirmStyle : uint8
{
    /** Cyan: respec and other refundable-but-costly changes. */
    Neutral,
    /** Gold: spending Shards on an item. */
    Purchase,
    /** Red: cancelling or destroying something, fees not refunded. */
    Danger,
    /** Prismatic: a Relic binding to the account, which can never be undone. */
    Relic,
};

/** Everything one confirmation shows. Empty fields are left out of the dialog. */
USTRUCT(BlueprintType)
struct NEXUSCORE_API FNexusConfirmRequest
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Confirm")
    ENexusConfirmStyle Style = ENexusConfirmStyle::Neutral;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Confirm")
    FText Title;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Confirm")
    FText Body;

    /** An item card under the body; empty ItemName hides it. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Confirm")
    FText ItemName;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Confirm")
    FText ItemSubtitle;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Confirm")
    ENexusItemRarity ItemRarity = ENexusItemRarity::Common;

    /** A cost row, e.g. "Respec cost (tier-scaled)" / "◆ 250"; empty CostValue hides it. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Confirm")
    FText CostLabel;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Confirm")
    FText CostValue;

    /** Small print under everything else. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Confirm")
    FText Footnote;

    /** Defaults to "Cancel" / "Confirm" when empty. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Confirm")
    FText CancelLabel;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Confirm")
    FText ConfirmLabel;
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FNexusConfirmResult, bool, bConfirmed);

/**
 * UNexusConfirmDialogComponent
 *
 * One modal confirmation shared by every panel: a centred card over a
 * dimmed screen with Cancel and Confirm buttons, styled by what is being
 * confirmed (purchase, respec, cancel listing, Relic bind). Only one is
 * shown at a time; asking for another while one is open replaces it and
 * counts as cancelling the first. Esc cancels (the character routes it
 * here before the pause menu).
 *
 * The dialog only asks: whatever the caller does on confirm still goes
 * through that system's own request path, the same as without a dialog.
 */
UCLASS(ClassGroup = (Nexus), meta = (BlueprintSpawnableComponent))
class NEXUSCORE_API UNexusConfirmDialogComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    UNexusConfirmDialogComponent();

    /** Shows Request; OnConfirm runs if the player confirms, OnCancel if they cancel or it is replaced. */
    void Show(const FNexusConfirmRequest& Request, TFunction<void()> OnConfirm, TFunction<void()> OnCancel = nullptr);

    /** Blueprint form: the answer arrives on OnResult. */
    UFUNCTION(BlueprintCallable, Category = "Confirm")
    void ShowConfirm(const FNexusConfirmRequest& Request);

    UPROPERTY(BlueprintAssignable, Category = "Confirm")
    FNexusConfirmResult OnResult;

    UFUNCTION(BlueprintCallable, Category = "Confirm")
    void Confirm();

    UFUNCTION(BlueprintCallable, Category = "Confirm")
    void Cancel();

    UFUNCTION(BlueprintPure, Category = "Confirm")
    bool IsOpen() const { return bOpen; }

    const FNexusConfirmRequest& GetRequest() const { return Current; }

    virtual void TickComponent(float DeltaTime, ELevelTick TickType,
                               FActorComponentTickFunction* ThisTickFunction) override;

protected:
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
    bool IsLocalPlayerPawn() const;
    void Finish(bool bConfirmed);

    bool bOpen = false;
    FNexusConfirmRequest Current;
    TFunction<void()> PendingConfirm;
    TFunction<void()> PendingCancel;

    TSharedPtr<SWidget> Widget;
    TWeakObjectPtr<ULocalPlayer> WidgetPlayer;
};
