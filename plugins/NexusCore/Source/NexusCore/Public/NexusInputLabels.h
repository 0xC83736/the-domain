#pragma once

#include "CoreMinimal.h"

struct FKey;
class UInputAction;
class UInputMappingContext;

/** One line of the controls list: what an action does and the keys bound to it. */
struct FNexusControlRow
{
    FText Action;
    FText Keys;
};

/**
 * Player-facing names for input, read from an Enhanced Input mapping
 * context so the pause menu's controls list and the HUD's key hints always
 * match the real bindings.
 */
struct NEXUSCORE_API FNexusInputLabels
{
    /**
     * A key as players read it: short engine names for keyboard and mouse
     * ("LMB", "Esc"), controller names for gamepad keys ("Left Stick", "A",
     * "RT", "Start", "View").
     */
    static FText KeyName(const FKey& Key);

    /** The action's description, else its asset name without "IA_", spaced out ("IA_ToggleCamera" -> "Toggle Camera"). */
    static FText ActionName(const UInputAction* Action);

    /**
     * The first key bound to Action in Context, as players read it ("P",
     * "Escape"). Keyboard and mouse keys unless bGamepad. Empty if unbound.
     */
    static FText KeyFor(const UInputMappingContext* Context, const UInputAction* Action, bool bGamepad = false);

    /** Every action in Context with all of its keys, in mapping order. */
    static TArray<FNexusControlRow> Rows(const UInputMappingContext* Context);
};
