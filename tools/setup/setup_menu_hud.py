"""
setup_menu_hud.py: input assets for the pause menu and HUD
(UNexusPauseMenuComponent and UNexusHUDComponent on ADomainCharacter).

  * Input action /Game/IA_Pause (digital), mapped in /Game/IMC_Default to
    Escape and the gamepad's Start button (Gamepad_Special_Right).
  * Every IA_* action gets a player-facing description, which the pause
    menu's controls page and the HUD's key hints show.
  * The /Game/player Blueprint gets the action.

Safe to re-run. Run headless from the repo root (editor closed):

    "C:/Program Files/Epic Games/UE_5.8/Engine/Binaries/Win64/UnrealEditor-Cmd.exe"
        engine/TheDomain.uproject -run=pythonscript
        -script="tools/setup/setup_menu_hud.py"
        -unattended -nullrhi -nosplash

In the editor, Escape also stops Play In Editor. To use it for the menu
there, change Editor Preferences > Keyboard Shortcuts > Play World > Stop to
another key (Shift+Escape, say); the gamepad's Start button works either way.
"""

import unreal

LOG = lambda msg: unreal.log("MENU HUD " + str(msg))

eal = unreal.EditorAssetLibrary
asset_tools = unreal.AssetToolsHelpers.get_asset_tools()

IMC_PATH = "/Game/IMC_Default"
PLAYER_BP = "/Game/player"
PAUSE_KEYS = ["Escape", "Gamepad_Special_Right"]

DESCRIPTIONS = {
    "IA_Move": "Move",
    "IA_Look": "Look",
    "IA_Jump": "Jump",
    "IA_ToggleCamera": "Switch camera",
    "IA_Dig": "Dig",
    "IA_Build": "Build",
    "IA_BrushSize": "Brush size",
    "IA_Avatar": "Avatar",
    "IA_Pause": "Menu",
    "IA_Equip": "Terrain tool",
}


def key(name):
    k = unreal.Key()
    k.import_text(name)
    return k


def input_action(name, value_type):
    path = "/Game/" + name
    ia = eal.load_asset(path) if eal.does_asset_exist(path) else None
    if ia is None:
        ia = asset_tools.create_asset(name, "/Game", unreal.InputAction, unreal.InputAction_Factory())
    ia.set_editor_property("value_type", value_type)
    eal.save_loaded_asset(ia, only_if_is_dirty=False)
    return ia


def build():
    pause = input_action("IA_Pause", unreal.InputActionValueType.BOOLEAN)

    imc = eal.load_asset(IMC_PATH)
    for m in imc.get_editor_property("default_key_mappings").get_editor_property("mappings"):
        if m.action != pause and m.key.export_text() in PAUSE_KEYS:
            raise RuntimeError("%s is already mapped to %s" % (m.key.export_text(), m.action.get_name()))
    imc.unmap_all_keys_from_action(pause)
    for name in PAUSE_KEYS:
        imc.map_key(pause, key(name))
    eal.save_loaded_asset(imc, only_if_is_dirty=False)

    for name, text in DESCRIPTIONS.items():
        path = "/Game/" + name
        if not eal.does_asset_exist(path):
            LOG("no " + path)
            continue
        ia = eal.load_asset(path)
        ia.set_editor_property("action_description", text)
        eal.save_loaded_asset(ia, only_if_is_dirty=False)

    bp = eal.load_asset(PLAYER_BP)
    unreal.BlueprintEditorLibrary.compile_blueprint(bp)  # pick up the new C++ properties
    cdo = unreal.get_default_object(bp.generated_class())
    cdo.set_editor_property("pause_action", pause)
    eal.save_loaded_asset(bp, only_if_is_dirty=False)

    for m in imc.get_editor_property("default_key_mappings").get_editor_property("mappings"):
        LOG("%s <- %s" % (m.action.get_name() if m.action else None, m.key.export_text()))
    LOG("done")


build()
