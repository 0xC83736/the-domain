"""
setup_terrain_tool.py: creates the input and preview assets for the dig and
build tool (UNexusTerrainToolComponent on ADomainCharacter) and wires them
into the player.

  * Input actions /Game/IA_Dig and /Game/IA_Build (digital) and
    /Game/IA_BrushSize (Axis1D).
  * /Game/IMC_Default mappings:
      Dig:        left mouse, gamepad right trigger
      Build:      right mouse, gamepad left trigger
      Brush size: mouse wheel, d-pad up (+) and down (-)
  * /Game/Core/Materials/M_BrushPreview: translucent, unlit, with a "Color"
    parameter the tool sets to cyan (can edit) or red (can't).
  * The /Game/player Blueprint gets the three actions and the material.

Safe to re-run: existing assets are updated and old mappings for these
actions are replaced. Run headless from the repo root (editor closed):

    "C:/Program Files/Epic Games/UE_5.8/Engine/Binaries/Win64/UnrealEditor-Cmd.exe"
        engine/TheDomain.uproject -run=pythonscript
        -script="tools/setup/setup_terrain_tool.py"
        -unattended -nullrhi -nosplash
"""

import unreal

LOG = lambda msg: unreal.log("TERRAIN TOOL " + str(msg))

eal = unreal.EditorAssetLibrary
mel = unreal.MaterialEditingLibrary
asset_tools = unreal.AssetToolsHelpers.get_asset_tools()

IMC_PATH = "/Game/IMC_Default"
PLAYER_BP = "/Game/player"
MAT_DIR = "/Game/Core/Materials"
K = unreal.Key


def key(name):
    k = K()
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


def brush_preview_material():
    path = MAT_DIR + "/M_BrushPreview"
    if eal.does_asset_exist(path):
        eal.delete_asset(path)
    eal.make_directory(MAT_DIR)
    mat = asset_tools.create_asset("M_BrushPreview", MAT_DIR, unreal.Material, unreal.MaterialFactoryNew())
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    mat.set_editor_property("two_sided", True)
    color = mel.create_material_expression(mat, unreal.MaterialExpressionVectorParameter, -600, 0)
    color.set_editor_property("parameter_name", "Color")
    color.set_editor_property("default_value", unreal.LinearColor(0.13, 0.83, 0.93, 1.0))
    glow = mel.create_material_expression(mat, unreal.MaterialExpressionScalarParameter, -600, 200)
    glow.set_editor_property("parameter_name", "Glow")
    glow.set_editor_property("default_value", 2.0)
    opacity = mel.create_material_expression(mat, unreal.MaterialExpressionScalarParameter, -600, 350)
    opacity.set_editor_property("parameter_name", "Opacity")
    opacity.set_editor_property("default_value", 0.3)
    mul = mel.create_material_expression(mat, unreal.MaterialExpressionMultiply, -300, 100)
    mel.connect_material_expressions(color, "", mul, "A")
    mel.connect_material_expressions(glow, "", mul, "B")
    mel.connect_material_property(mul, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    mel.connect_material_property(opacity, "", unreal.MaterialProperty.MP_OPACITY)
    mel.recompile_material(mat)
    eal.save_loaded_asset(mat)
    return mat


def map_keys(imc, action, keys):
    """Replaces action's mappings with keys: a list of (key name, negate)."""
    imc.unmap_all_keys_from_action(action)
    for name, negate in keys:
        imc.map_key(action, key(name))
        if negate:
            data = imc.get_editor_property("default_key_mappings")
            mappings = data.get_editor_property("mappings")
            mapping = mappings[-1]
            mapping.set_editor_property("modifiers", [unreal.new_object(unreal.InputModifierNegate, outer=imc)])
            mappings[-1] = mapping
            data.set_editor_property("mappings", mappings)
            imc.set_editor_property("default_key_mappings", data)


def build():
    dig = input_action("IA_Dig", unreal.InputActionValueType.BOOLEAN)
    build_ia = input_action("IA_Build", unreal.InputActionValueType.BOOLEAN)
    brush = input_action("IA_BrushSize", unreal.InputActionValueType.AXIS1D)

    imc = eal.load_asset(IMC_PATH)
    map_keys(imc, dig, [("LeftMouseButton", False), ("Gamepad_RightTrigger", False)])
    map_keys(imc, build_ia, [("RightMouseButton", False), ("Gamepad_LeftTrigger", False)])
    map_keys(imc, brush, [("MouseWheelAxis", False), ("Gamepad_DPad_Up", False), ("Gamepad_DPad_Down", True)])
    eal.save_loaded_asset(imc, only_if_is_dirty=False)

    mat = brush_preview_material()

    bp = eal.load_asset(PLAYER_BP)
    unreal.BlueprintEditorLibrary.compile_blueprint(bp)  # pick up the new C++ properties
    cdo = unreal.get_default_object(bp.generated_class())
    cdo.set_editor_property("dig_action", dig)
    cdo.set_editor_property("build_action", build_ia)
    cdo.set_editor_property("brush_size_action", brush)
    cdo.get_editor_property("terrain_tool").set_editor_property("preview_material", mat)
    eal.save_loaded_asset(bp, only_if_is_dirty=False)

    for m in imc.get_editor_property("default_key_mappings").get_editor_property("mappings"):
        if m.action in (dig, build_ia, brush):
            LOG("%s <- %s%s" % (m.action.get_name(), m.key.export_text(),
                                " (negated)" if len(m.modifiers) else ""))
    LOG("done")


build()
