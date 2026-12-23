"""
setup_equip.py: input for equipping the terrain tool
(UNexusTerrainToolComponent on ADomainCharacter).

  * Input action /Game/IA_Equip (digital), described as "Terrain tool" and
    mapped in /Game/IMC_Default to 1 and the gamepad's Y button
    (Gamepad_FaceButton_Top).
  * The /Game/player Blueprint gets the action.

Safe to re-run. Run headless from the repo root (editor closed):

    "C:/Program Files/Epic Games/UE_5.8/Engine/Binaries/Win64/UnrealEditor-Cmd.exe"
        engine/TheDomain.uproject -run=pythonscript
        -script="tools/setup/setup_equip.py"
        -unattended -nullrhi -nosplash
"""

import unreal

LOG = lambda msg: unreal.log("EQUIP " + str(msg))

eal = unreal.EditorAssetLibrary
asset_tools = unreal.AssetToolsHelpers.get_asset_tools()

IMC_PATH = "/Game/IMC_Default"
PLAYER_BP = "/Game/player"
EQUIP_KEYS = ["One", "Gamepad_FaceButton_Top"]


def key(name):
    k = unreal.Key()
    k.import_text(name)
    return k


def build():
    path = "/Game/IA_Equip"
    ia = eal.load_asset(path) if eal.does_asset_exist(path) else None
    if ia is None:
        ia = asset_tools.create_asset("IA_Equip", "/Game", unreal.InputAction, unreal.InputAction_Factory())
    ia.set_editor_property("value_type", unreal.InputActionValueType.BOOLEAN)
    ia.set_editor_property("action_description", "Terrain tool")
    eal.save_loaded_asset(ia, only_if_is_dirty=False)

    imc = eal.load_asset(IMC_PATH)
    for m in imc.get_editor_property("default_key_mappings").get_editor_property("mappings"):
        if m.action != ia and m.key.export_text() in EQUIP_KEYS:
            raise RuntimeError("%s is already mapped to %s" % (m.key.export_text(), m.action.get_name()))
    imc.unmap_all_keys_from_action(ia)
    for name in EQUIP_KEYS:
        imc.map_key(ia, key(name))
    eal.save_loaded_asset(imc, only_if_is_dirty=False)

    bp = eal.load_asset(PLAYER_BP)
    unreal.BlueprintEditorLibrary.compile_blueprint(bp)  # pick up the new C++ property
    cdo = unreal.get_default_object(bp.generated_class())
    cdo.set_editor_property("equip_action", ia)
    eal.save_loaded_asset(bp, only_if_is_dirty=False)

    for m in imc.get_editor_property("default_key_mappings").get_editor_property("mappings"):
        LOG("%s <- %s" % (m.action.get_name() if m.action else None, m.key.export_text()))
    LOG("done")


build()
