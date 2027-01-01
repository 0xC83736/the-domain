"""
import_cinder_wretch.py: imports the Cinder Wretch's model (ADR-032) into
/Game/Cinderreach/Enemies/CinderWretch.

The model is the Spider from Quaternius' Easy Enemy Pack (CC0,
https://quaternius.com/packs/easyenemy.html), kept beside its licence in
tools/asset-gen/enemies/quaternius_easy_enemy/. It becomes:

  * SK_CinderWretch (+ its skeleton, physics asset and materials)
  * A_CinderWretch_Idle, _Walk, _Attack, _Death, _Jump (the FBX's takes)

UNexusNetSubsystem::NpcLooks (engine/Config/DefaultGame.ini) points enemy
201 at these names. Prints the mesh's bounds, for the look's MeshScale.

Safe to re-run (replaces the folder). Run headless from the repo root
(editor closed):

    "C:/Program Files/Epic Games/UE_5.8/Engine/Binaries/Win64/UnrealEditor-Cmd.exe"
        engine/TheDomain.uproject -run=pythonscript
        -script="tools/setup/import_cinder_wretch.py"
        -unattended -nullrhi -nosplash
"""

import os

import unreal

LOG = lambda msg: unreal.log("WRETCH " + str(msg))

eal = unreal.EditorAssetLibrary
asset_tools = unreal.AssetToolsHelpers.get_asset_tools()

DEST = "/Game/Cinderreach/Enemies/CinderWretch"
MESH_NAME = "SK_CinderWretch"
# Take-name fragment -> asset name.
TAKES = {
    "Idle": "A_CinderWretch_Idle",
    "Walk": "A_CinderWretch_Walk",
    "Attack": "A_CinderWretch_Attack",
    "Death": "A_CinderWretch_Death",
    "Jump": "A_CinderWretch_Jump",
}


def repo_root():
    # The project is <repo>/engine/TheDomain.uproject.
    return os.path.abspath(os.path.join(unreal.Paths.project_dir(), ".."))


def source_fbx():
    return os.path.join(repo_root(), "tools", "asset-gen", "enemies", "quaternius_easy_enemy", "Spider.fbx")


def import_fbx(path):
    options = unreal.FbxImportUI()
    options.set_editor_property("import_mesh", True)
    options.set_editor_property("import_as_skeletal", True)
    options.set_editor_property("mesh_type_to_import", unreal.FBXImportType.FBXIT_SKELETAL_MESH)
    options.set_editor_property("import_animations", True)
    options.set_editor_property("import_materials", True)
    options.set_editor_property("import_textures", True)
    options.set_editor_property("create_physics_asset", True)
    options.skeletal_mesh_import_data.set_editor_property("import_morph_targets", False)
    options.anim_sequence_import_data.set_editor_property(
        "animation_length", unreal.FBXAnimationLengthImportType.FBXALIT_EXPORTED_TIME)

    task = unreal.AssetImportTask()
    task.set_editor_property("filename", path)
    task.set_editor_property("destination_path", DEST)
    task.set_editor_property("destination_name", MESH_NAME)
    task.set_editor_property("automated", True)
    task.set_editor_property("replace_existing", True)
    task.set_editor_property("save", False)
    task.set_editor_property("options", options)
    asset_tools.import_asset_tasks([task])
    return list(task.get_editor_property("imported_object_paths") or [])


def assets_in(folder):
    return [eal.find_asset_data(p) for p in eal.list_assets(folder, recursive=True, include_folder=False)]


def main():
    fbx = source_fbx()
    if not os.path.isfile(fbx):
        raise RuntimeError("missing " + fbx)
    if eal.does_directory_exist(DEST):
        eal.delete_directory(DEST)
    eal.make_directory(DEST)

    imported = import_fbx(fbx)
    LOG("imported: " + ", ".join(imported))

    mesh = None
    for data in assets_in(DEST):
        asset = data.get_asset()
        cls = asset.get_class().get_name()
        name = str(data.asset_name)
        if isinstance(asset, unreal.SkeletalMesh):
            if name != MESH_NAME:
                eal.rename_asset(str(data.package_name), DEST + "/" + MESH_NAME)
            mesh = eal.load_asset(DEST + "/" + MESH_NAME)
        elif isinstance(asset, unreal.AnimSequence):
            for take, target in TAKES.items():
                if take.lower() in name.lower():
                    if name != target:
                        eal.rename_asset(str(data.package_name), DEST + "/" + target)
                    break
            else:
                LOG("unrecognised take " + name + " (kept as is)")
        LOG("  %s %s" % (cls, name))

    if mesh is None:
        raise RuntimeError("the FBX gave no skeletal mesh")
    for target in TAKES.values():
        if not eal.does_asset_exist(DEST + "/" + target):
            raise RuntimeError("missing animation " + target)
        anim = eal.load_asset(DEST + "/" + target)
        anim.set_editor_property("enable_root_motion", False)

    bounds = mesh.get_bounds()
    LOG("bounds: origin %s extent %s" % (bounds.origin, bounds.box_extent))

    eal.save_directory(DEST, only_if_is_dirty=False, recursive=True)
    LOG("done")


main()
