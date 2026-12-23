"""
setup_avatar.py: creates the input and material assets for the avatar
(UNexusAvatarComponent on ADomainCharacter) and wires them into the player.

  * Input action /Game/IA_Avatar (digital), mapped in /Game/IMC_Default to
    P and the gamepad's View button (Gamepad_Special_Left). It opens and
    closes the avatar editor.
  * /Game/Core/Materials/M_AvatarGlow: unlit, with a "Color" parameter, for
    the glowing parts of headgear and backpacks (visor, tips, nozzles).
  * The /Game/player Blueprint gets the action and the material.

Safe to re-run. Run headless from the repo root (editor closed):

    "C:/Program Files/Epic Games/UE_5.8/Engine/Binaries/Win64/UnrealEditor-Cmd.exe"
        engine/TheDomain.uproject -run=pythonscript
        -script="tools/setup/setup_avatar.py"
        -unattended -nullrhi -nosplash
"""

import unreal

LOG = lambda msg: unreal.log("AVATAR " + str(msg))

eal = unreal.EditorAssetLibrary
mel = unreal.MaterialEditingLibrary
asset_tools = unreal.AssetToolsHelpers.get_asset_tools()

IMC_PATH = "/Game/IMC_Default"
PLAYER_BP = "/Game/player"
MAT_DIR = "/Game/Core/Materials"
KEYS = ["P", "Gamepad_Special_Left"]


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


def glow_material():
    path = MAT_DIR + "/M_AvatarGlow"
    if eal.does_asset_exist(path):
        eal.delete_asset(path)
    eal.make_directory(MAT_DIR)
    mat = asset_tools.create_asset("M_AvatarGlow", MAT_DIR, unreal.Material, unreal.MaterialFactoryNew())
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    color = mel.create_material_expression(mat, unreal.MaterialExpressionVectorParameter, -600, 0)
    color.set_editor_property("parameter_name", "Color")
    color.set_editor_property("default_value", unreal.LinearColor(0.0, 1.0, 1.0, 1.0))
    glow = mel.create_material_expression(mat, unreal.MaterialExpressionScalarParameter, -600, 200)
    glow.set_editor_property("parameter_name", "Glow")
    glow.set_editor_property("default_value", 4.0)
    mul = mel.create_material_expression(mat, unreal.MaterialExpressionMultiply, -300, 100)
    mel.connect_material_expressions(color, "", mul, "A")
    mel.connect_material_expressions(glow, "", mul, "B")
    mel.connect_material_property(mul, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    mel.recompile_material(mat)
    eal.save_loaded_asset(mat)
    return mat


def build():
    avatar = input_action("IA_Avatar", unreal.InputActionValueType.BOOLEAN)

    imc = eal.load_asset(IMC_PATH)
    for m in imc.get_editor_property("default_key_mappings").get_editor_property("mappings"):
        if m.action != avatar and m.key.export_text() in KEYS:
            raise RuntimeError("%s is already mapped to %s" % (m.key.export_text(), m.action.get_name()))
    imc.unmap_all_keys_from_action(avatar)
    for name in KEYS:
        imc.map_key(avatar, key(name))
    eal.save_loaded_asset(imc, only_if_is_dirty=False)

    mat = glow_material()

    bp = eal.load_asset(PLAYER_BP)
    unreal.BlueprintEditorLibrary.compile_blueprint(bp)  # pick up the new C++ properties
    cdo = unreal.get_default_object(bp.generated_class())
    cdo.set_editor_property("avatar_action", avatar)
    cdo.get_editor_property("avatar").set_editor_property("glow_material", mat)
    eal.save_loaded_asset(bp, only_if_is_dirty=False)

    LOG("IA_Avatar <- " + ", ".join(KEYS))
    LOG("done")


build()
