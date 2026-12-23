"""
export_collision.py: writes each launch realm's static collision for the
headless realm server (ADR-012), to core/nexus_server/realms/<Realm>.collision.json.

Re-run after changing a level's geometry; the UE test
TheDomain.Net.CollisionFiles fails until you do. Run headless from the repo
root (editor closed):

    "C:/Program Files/Epic Games/UE_5.8/Engine/Binaries/Win64/UnrealEditor-Cmd.exe"
        engine/TheDomain.uproject -run=pythonscript
        -script="tools/setup/export_collision.py"
        -unattended -nullrhi -nosplash
"""

import unreal

REALMS = {
    "Concourse": "/Game/Maps/L_Concourse",
    "Regolith": "/Game/Maps/L_Regolith",
}

for realm, map_path in REALMS.items():
    unreal.EditorLoadingAndSavingUtils.load_map(map_path)
    world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
    path = unreal.NexusCollisionExport.collision_file_path(realm)
    if not unreal.NexusCollisionExport.write_world_collision(world, realm, path):
        raise RuntimeError("could not write " + path)
    unreal.log("COLLISION " + realm + " -> " + path)
