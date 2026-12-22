"""
build_concourse_graybox.py: generates /Game/Maps/L_Concourse, the graybox
blockout of the Concourse, the social hub every player starts in.

The level is rebuilt from scratch each run, so edit the layout here rather
than in the editor until the graybox is signed off and art takes over.

Run headless from the repo root (the editor must be closed):

    "C:/Program Files/Epic Games/UE_5.8/Engine/Binaries/Win64/UnrealEditor-Cmd.exe"
        engine/TheDomain.uproject -run=pythonscript
        -script="tools/levels/build_concourse_graybox.py"
        -unattended -nullrhi -nosplash

Layout (metres, +X = north, plaza centre at the origin):

  * Arrival Plaza: a 60 m disc with the Beacon spire at its centre. Players
    spawn on its south side, facing north.
  * Gate Arc: five realm gates on a 45 m arc across the north half of the
    plaza, one per launch realm. Each holds a Portal zone volume.
  * Market Row: a boulevard running south from the plaza, lined with
    shopfronts on both sides.
  * Skywalk: a ramp east of the plaza climbs 10 m to a deck and the lobby of
    Housing Spire A, to prove out vertical traversal.
  * Creator Plot: a sunken 32 m voxel plot south-west of the plaza, the one
    place in the Concourse where building is allowed (Sandbox zone).
  * Skyline: neon-banded towers around the edge give the megacity massing.

Zone volumes: one Authored volume ("Concourse", safe zone: no combat, no
building) covers the whole map; the plaza, gates and creator plot nest
inside it.
"""

import math
import os
import shutil

import unreal

LOG = lambda msg: unreal.log("CONCOURSE " + str(msg))

MAP_PATH = "/Game/Maps/L_Concourse"
MAT_DIR = "/Game/Concourse/Materials"
M = 100.0  # cm per metre

# Dusk lighting.
SUN_PITCH = 7.0       # degrees above the horizon
SUN_LUX = 4.0
EXPOSURE_EV100 = 2.0  # pinned exposure; lower is brighter

eal = unreal.EditorAssetLibrary
mel = unreal.MaterialEditingLibrary
asset_tools = unreal.AssetToolsHelpers.get_asset_tools()
actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
level_editor = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)

CUBE = eal.load_asset("/Engine/BasicShapes/Cube.Cube")
CYLINDER = eal.load_asset("/Engine/BasicShapes/Cylinder.Cylinder")
GRID = eal.load_asset("/Engine/EngineMaterials/WorldGridMaterial.WorldGridMaterial")


# --------------------------------------------------------------------------
# Materials: one parent with Color + Emissive, and an instance per use.
# --------------------------------------------------------------------------

def make_parent_material():
    path = MAT_DIR + "/M_Graybox"
    if eal.does_asset_exist(path):
        eal.delete_asset(path)
    mat = asset_tools.create_asset("M_Graybox", MAT_DIR, unreal.Material, unreal.MaterialFactoryNew())
    color = mel.create_material_expression(mat, unreal.MaterialExpressionVectorParameter, -600, 0)
    color.set_editor_property("parameter_name", "Color")
    color.set_editor_property("default_value", unreal.LinearColor(0.5, 0.5, 0.5, 1.0))
    emissive = mel.create_material_expression(mat, unreal.MaterialExpressionScalarParameter, -600, 250)
    emissive.set_editor_property("parameter_name", "Emissive")
    emissive.set_editor_property("default_value", 0.0)
    rough = mel.create_material_expression(mat, unreal.MaterialExpressionScalarParameter, -600, 400)
    rough.set_editor_property("parameter_name", "Roughness")
    rough.set_editor_property("default_value", 0.7)
    mul = mel.create_material_expression(mat, unreal.MaterialExpressionMultiply, -300, 200)
    mel.connect_material_expressions(color, "", mul, "A")
    mel.connect_material_expressions(emissive, "", mul, "B")
    mel.connect_material_property(color, "", unreal.MaterialProperty.MP_BASE_COLOR)
    mel.connect_material_property(mul, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    mel.connect_material_property(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
    mel.recompile_material(mat)
    return mat


def make_instance(parent, name, rgb, emissive=0.0, roughness=0.7):
    path = MAT_DIR + "/" + name
    if eal.does_asset_exist(path):
        eal.delete_asset(path)
    mi = asset_tools.create_asset(name, MAT_DIR, unreal.MaterialInstanceConstant,
                                  unreal.MaterialInstanceConstantFactoryNew())
    mel.set_material_instance_parent(mi, parent)
    mel.set_material_instance_vector_parameter_value(mi, "Color", unreal.LinearColor(rgb[0], rgb[1], rgb[2], 1.0))
    mel.set_material_instance_scalar_parameter_value(mi, "Emissive", emissive)
    mel.set_material_instance_scalar_parameter_value(mi, "Roughness", roughness)
    mel.update_material_instance(mi)
    return mi


# Launch realms (see the master design reference, World & Realms).
REALMS = [
    # name,          neon colour
    ("Regolith",     (0.75, 0.85, 1.00)),
    ("Cinderreach",  (1.00, 0.25, 0.03)),
    ("Verdance",     (0.10, 1.00, 0.45)),
    ("Gridfall",     (1.00, 0.10, 0.85)),
    ("The Backlot",  (1.00, 0.70, 0.15)),
]


# --------------------------------------------------------------------------
# Spawning helpers
# --------------------------------------------------------------------------

def rot(yaw=0.0, pitch=0.0, roll=0.0):
    return unreal.Rotator(roll=roll, pitch=pitch, yaw=yaw)


def finish(actor, label, folder):
    actor.set_actor_label(label)
    actor.set_folder_path(folder)
    # The hub is small; keep everything resident instead of streaming it.
    actor.set_editor_property("is_spatially_loaded", False)
    return actor


def box(label, folder, centre_m, size_m, material, yaw=0.0, pitch=0.0, collision=True, mesh=None):
    """A cube (or other basic shape) sized in metres, centred at centre_m."""
    loc = unreal.Vector(centre_m[0] * M, centre_m[1] * M, centre_m[2] * M)
    a = actors.spawn_actor_from_class(unreal.StaticMeshActor, loc, rot(yaw, pitch))
    smc = a.static_mesh_component
    smc.set_static_mesh(mesh or CUBE)
    smc.set_material(0, material)
    a.set_actor_scale3d(unreal.Vector(size_m[0], size_m[1], size_m[2]))  # basic shapes are 1 m
    if not collision:
        smc.set_collision_enabled(unreal.CollisionEnabled.NO_COLLISION)
        smc.set_editor_property("cast_shadow", False)
    return finish(a, label, folder)


def slab(label, folder, x0, x1, y0, y1, top, thickness, material):
    """An axis-aligned slab between x0..x1, y0..y1 (metres) with its top at `top`."""
    return box(label, folder, ((x0 + x1) / 2, (y0 + y1) / 2, top - thickness / 2),
               (x1 - x0, y1 - y0, thickness), material)


def text(label, folder, centre_m, yaw, message, rgb, size_cm=180.0):
    loc = unreal.Vector(centre_m[0] * M, centre_m[1] * M, centre_m[2] * M)
    a = actors.spawn_actor_from_class(unreal.TextRenderActor, loc, rot(yaw))
    tc = a.text_render
    tc.set_text(message)
    tc.set_world_size(size_cm)
    tc.set_horizontal_alignment(unreal.HorizTextAligment.EHTA_CENTER)
    tc.set_vertical_alignment(unreal.VerticalTextAligment.EVRTA_TEXT_CENTER)
    tc.set_text_render_color(unreal.Color(int(rgb[0] * 255), int(rgb[1] * 255), int(rgb[2] * 255), 255))
    return finish(a, label, folder)


def zone(label, centre_m, half_m, kind, zone_id, combat=False, building=False, realm=None, yaw=0.0):
    loc = unreal.Vector(centre_m[0] * M, centre_m[1] * M, centre_m[2] * M)
    a = actors.spawn_actor_from_class(unreal.NexusZoneVolume, loc, rot(yaw))
    a.get_editor_property("bounds").set_box_extent(
        unreal.Vector(half_m[0] * M, half_m[1] * M, half_m[2] * M), False)
    a.set_editor_property("kind", kind)
    a.set_editor_property("zone_id", zone_id)
    rules = unreal.NexusZoneRules()
    rules.set_editor_property("allow_combat", combat)
    rules.set_editor_property("allow_building", building)
    a.set_editor_property("rules", rules)
    if realm:
        a.set_editor_property("destination_realm", realm)
    return finish(a, label, "Zones")


def towards_origin_yaw(x, y):
    return math.degrees(math.atan2(-y, -x))


# --------------------------------------------------------------------------
# Build
# --------------------------------------------------------------------------

def build():
    eal.make_directory(MAT_DIR)
    eal.make_directory("/Game/Maps")

    parent = make_parent_material()
    mi = {
        "floor": make_instance(parent, "MI_Graybox_Floor", (0.18, 0.19, 0.21), roughness=0.85),
        "plaza": make_instance(parent, "MI_Graybox_Plaza", (0.30, 0.32, 0.36), roughness=0.4),
        "wall": make_instance(parent, "MI_Graybox_Wall", (0.42, 0.44, 0.47)),
        "tower": make_instance(parent, "MI_Graybox_Tower", (0.12, 0.13, 0.16), roughness=0.3),
        "cyan": make_instance(parent, "MI_Neon_Cyan", (0.13, 0.83, 0.93), emissive=8.0),
        "purple": make_instance(parent, "MI_Neon_Purple", (0.65, 0.55, 0.98), emissive=8.0),
        "gold": make_instance(parent, "MI_Neon_Gold", (0.98, 0.75, 0.14), emissive=8.0),
    }
    realm_mi = {}
    for name, rgb in REALMS:
        realm_mi[name] = make_instance(parent, "MI_Portal_" + name.replace(" ", ""), rgb, emissive=12.0)

    # Fresh World Partition map (realms are World Partition levels).
    if eal.does_asset_exist(MAP_PATH):
        eal.delete_asset(MAP_PATH)
    # Deleting the map normally takes its external actor files with it, but
    # the asset registry can still list them, so sweep the folders on disk.
    content = unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_content_dir())
    for d in ("__ExternalActors__/Maps/L_Concourse", "__ExternalObjects__/Maps/L_Concourse"):
        shutil.rmtree(os.path.join(content, d), ignore_errors=True)
    if not level_editor.new_level(MAP_PATH, True):
        raise RuntimeError("could not create " + MAP_PATH)
    LOG("created " + MAP_PATH)

    # --- Sky and light: dusk, so the neon reads -----------------------------
    # A low sun behind the skyline, and exposure pinned so the engine does not
    # brighten the dusk back up to daylight.
    sun = actors.spawn_actor_from_class(unreal.DirectionalLight, unreal.Vector(0, 0, 3000), rot(yaw=-150, pitch=-SUN_PITCH))
    sun.light_component.set_editor_property("atmosphere_sun_light", True)
    sun.light_component.set_intensity(SUN_LUX)
    sun.light_component.set_light_color(unreal.LinearColor(1.0, 0.62, 0.42, 1.0))
    finish(sun, "Sun", "Lighting")
    finish(actors.spawn_actor_from_class(unreal.SkyAtmosphere, unreal.Vector(0, 0, 0)), "SkyAtmosphere", "Lighting")
    sky = actors.spawn_actor_from_class(unreal.SkyLight, unreal.Vector(0, 0, 3000))
    sky.light_component.set_editor_property("real_time_capture", True)
    sky.light_component.set_mobility(unreal.ComponentMobility.MOVABLE)
    sky.light_component.set_intensity(2.0)
    finish(sky, "SkyLight", "Lighting")
    fog = actors.spawn_actor_from_class(unreal.ExponentialHeightFog, unreal.Vector(0, 0, 0))
    fog.component.set_editor_property("fog_density", 0.02)
    fog.component.set_editor_property("fog_inscattering_luminance", unreal.LinearColor(0.10, 0.12, 0.25, 1.0))
    fog.component.set_editor_property("enable_volumetric_fog", True)
    finish(fog, "HeightFog", "Lighting")
    ppv = actors.spawn_actor_from_class(unreal.PostProcessVolume, unreal.Vector(0, 0, 0))
    ppv.set_editor_property("unbound", True)
    pp = ppv.get_editor_property("settings")
    for prop, value in (("auto_exposure_min_brightness", EXPOSURE_EV100), ("auto_exposure_max_brightness", EXPOSURE_EV100),
                        ("bloom_intensity", 1.2)):
        pp.set_editor_property("override_" + prop, True)
        pp.set_editor_property(prop, value)
    ppv.set_editor_property("settings", pp)
    finish(ppv, "PostProcess_Dusk", "Lighting")

    # --- Ground, with a hole for the sunken Creator Plot -------------------
    G = 150.0                          # ground half-size
    px0, px1, py0, py1 = -76.0, -44.0, -76.0, -44.0  # creator plot footprint
    f = "Ground"
    slab("Ground_N", f, px1, G, -G, G, 0.0, 1.0, GRID)
    slab("Ground_S", f, -G, px0, -G, G, 0.0, 1.0, GRID)
    slab("Ground_W", f, px0, px1, -G, py0, 0.0, 1.0, GRID)
    slab("Ground_E", f, px0, px1, py1, G, 0.0, 1.0, GRID)
    for i, (x0, x1, y0, y1) in enumerate([(-G, G, G, G + 2), (-G, G, -G - 2, -G), (G, G + 2, -G, G), (-G - 2, -G, -G, G)]):
        slab("PerimeterWall_%d" % i, f, x0, x1, y0, y1, 6.0, 7.0, mi["wall"])

    # --- Arrival Plaza and the Beacon --------------------------------------
    f = "Plaza"
    box("Plaza_Disc", f, (0, 0, 0.1), (60, 60, 0.2), mi["plaza"], mesh=CYLINDER)
    box("Plaza_Rim", f, (0, 0, 0.05), (61, 61, 0.1), mi["cyan"], mesh=CYLINDER, collision=False)
    box("Beacon_Base", f, (0, 0, 1.0), (10, 10, 2.0), mi["wall"], mesh=CYLINDER)
    box("Beacon_Spire", f, (0, 0, 40.0), (3, 3, 80.0), mi["tower"], mesh=CYLINDER)
    for i, z in enumerate(range(10, 80, 10)):
        box("Beacon_Ring_%d" % i, f, (0, 0, z), (3.6, 3.6, 0.4), mi["cyan"], mesh=CYLINDER, collision=False)
    text("Sign_Welcome", f, (-12, 0, 6), 180.0, "THE CONCOURSE", (0.4, 0.9, 1.0), size_cm=260.0)

    start = actors.spawn_actor_from_class(unreal.PlayerStart, unreal.Vector(-25 * M, 0, 1.2 * M), rot(yaw=0))
    finish(start, "PlayerStart_Arrival", "Plaza")

    # --- Gate Arc: one gate per launch realm -------------------------------
    radius = 45.0
    for i, (name, rgb) in enumerate(REALMS):
        ang = math.radians(-60 + 30 * i)
        cx, cy = radius * math.cos(ang), radius * math.sin(ang)
        yaw = math.degrees(ang)                    # local +X points away from the plaza
        right = (-math.sin(ang), math.cos(ang))    # local +Y
        f = "Gates/" + name
        tag = name.replace(" ", "")
        for side in (-1, 1):
            ox, oy = cx + right[0] * 4.5 * side, cy + right[1] * 4.5 * side
            box("Gate_%s_Pillar%d" % (tag, side), f, (ox, oy, 5.5), (1.5, 1.0, 11.0), mi["wall"], yaw=yaw)
        box("Gate_%s_Lintel" % tag, f, (cx, cy, 11.5), (1.5, 10.0, 1.0), mi["wall"], yaw=yaw)
        box("Gate_%s_Step" % tag, f, (cx, cy, 0.15), (6.0, 10.0, 0.3), mi["plaza"], yaw=yaw)
        box("Gate_%s_Field" % tag, f, (cx, cy, 5.5), (0.1, 8.0, 10.8), realm_mi[name], yaw=yaw, collision=False)
        text("Gate_%s_Sign" % tag, f, (cx - math.cos(ang) * 0.8, cy - math.sin(ang) * 0.8, 13.2),
             yaw + 180.0, name.upper(), rgb, size_cm=150.0)
        zone("Zone_Portal_" + tag, (cx, cy, 5.0), (1.5, 4.0, 5.0), unreal.NexusZoneKind.PORTAL,
             "Concourse.Gate." + tag, realm=name, yaw=yaw)

    # --- Market Row: shopfronts along the south boulevard ------------------
    f = "MarketRow"
    slab("Market_Boulevard", f, -120.0, -30.0, -14.0, 14.0, 0.05, 0.1, mi["plaza"])
    for side in (-1, 1):
        for i in range(6):
            x = -42.0 - i * 13.0
            y = side * 24.0
            tag = "%s%d" % ("E" if side > 0 else "W", i)
            box("Shop_%s" % tag, f, (x, y, 3.5), (10.0, 8.0, 7.0), mi["wall"])
            box("Shop_%s_Sign" % tag, f, (x, y - side * 4.05, 6.0), (8.0, 0.1, 0.8),
                mi["gold"] if i % 2 else mi["purple"], collision=False)
            box("Shop_%s_Counter" % tag, f, (x, y - side * 5.5, 0.55), (6.0, 1.0, 1.1), mi["tower"])
    text("Sign_MarketRow", f, (-36, 0, 9), 0.0, "MARKET ROW", (1.0, 0.75, 0.2), size_cm=220.0)

    # --- Skywalk: ramp up to Housing Spire A -------------------------------
    f = "Skywalk"
    rise, run, width, t = 10.0, 25.0, 6.0, 0.5
    theta = math.atan2(rise, run)
    length = math.hypot(rise, run)
    y_mid, z_mid = 35.0 + run / 2, rise / 2
    box("Skywalk_Ramp", f, (0.0, y_mid + math.sin(theta) * t / 2, z_mid - math.cos(theta) * t / 2),
        (length + 0.6, width, t), mi["plaza"], yaw=90.0, pitch=math.degrees(theta))
    for side in (-1, 1):
        box("Skywalk_RampRail%d" % side, f, (side * (width / 2 + 0.1), y_mid, z_mid + 0.6),
            (length, 0.2, 0.15), mi["cyan"], yaw=90.0, pitch=math.degrees(theta), collision=False)
    slab("Skywalk_Deck", f, -12.0, 12.0, 60.0, 86.0, rise, 1.0, mi["plaza"])
    for i in range(3):
        slab("Skywalk_Pier%d" % i, f, -1.0 + (i - 1) * 10, 1.0 + (i - 1) * 10, 64.0, 66.0, rise - 1.0, rise - 1.0, mi["wall"])
    slab("HousingSpireA", f, -7.0, 7.0, 70.0, 84.0, rise + 140.0, 140.0, mi["tower"])
    slab("HousingSpireA_Door", f, -2.0, 2.0, 69.9, 70.0, rise + 4.0, 4.0, mi["cyan"])
    for i, z in enumerate(range(30, 150, 20)):
        slab("HousingSpireA_Band%d" % i, f, -7.3, 7.3, 69.7, 84.3, rise + z + 0.4, 0.4, mi["purple"])
    text("Sign_Housing", f, (0, 69.5, rise + 6.5), -90.0, "HOUSING  SPIRE A", (0.75, 0.6, 1.0), size_cm=120.0)

    # --- Creator Plot: the Concourse's one sandbox -------------------------
    f = "CreatorPlot"
    depth = 6.5  # zone is 16 m tall with its mean surface ~6.4 m up, so sink it
    plot = actors.spawn_actor_from_class(unreal.NexusSandboxZone,
                                         unreal.Vector(px0 * M, py0 * M, -depth * M), rot())
    plot.set_editor_property("zone_size_in_chunks", unreal.IntVector(2, 2, 1))
    plot.set_editor_property("voxel_size", 50.0)
    plot.set_editor_property("material", GRID)
    finish(plot, "CreatorPlot_Terrain", f)
    for i, (x0, x1, y0, y1) in enumerate([(px0 - 0.5, px1 + 0.5, py0 - 0.5, py0), (px0 - 0.5, px1 + 0.5, py1, py1 + 0.5),
                                          (px0 - 0.5, px0, py0, py1), (px1, px1 + 0.5, py0, py1)]):
        slab("CreatorPlot_Curb%d" % i, f, x0, x1, y0, y1, 0.3, 0.3, mi["gold"])
    text("Sign_CreatorPlot", f, (px1 + 1.0, (py0 + py1) / 2, 4.0), 0.0, "CREATOR PLOT", (1.0, 0.75, 0.2), size_cm=160.0)
    zone("Zone_CreatorPlot", ((px0 + px1) / 2, (py0 + py1) / 2, 6.0), (16.0, 16.0, 14.0),
         unreal.NexusZoneKind.SANDBOX, "Concourse.CreatorPlot", building=True)

    # --- Skyline -------------------------------------------------------------
    f = "Skyline"
    towers = [  # x, y, footprint, height (m)
        (115, -60, 24, 180), (120, 45, 28, 220), (85, 110, 22, 140), (-20, 120, 26, 160),
        (-85, 105, 20, 120), (45, -115, 30, 200), (-25, -110, 24, 130), (-105, -95, 22, 170),
        (138, -5, 18, 260), (-135, 60, 20, 110), (-135, -40, 26, 150),
    ]
    neon = [mi["cyan"], mi["purple"], mi["gold"]]
    for i, (x, y, w, h) in enumerate(towers):
        box("Tower_%02d" % i, f, (x, y, h / 2), (w, w, h), mi["tower"])
        for j, z in enumerate(range(25, int(h), 35)):
            box("Tower_%02d_Band%d" % (i, j), f, (x, y, z), (w + 0.4, w + 0.4, 0.5), neon[(i + j) % 3], collision=False)

    # --- Zones ---------------------------------------------------------------
    zone("Zone_Concourse", (0, 0, 100.0), (G, G, 150.0), unreal.NexusZoneKind.AUTHORED, "Concourse")
    zone("Zone_ArrivalPlaza", (0, 0, 10.0), (32.0, 32.0, 12.0), unreal.NexusZoneKind.AUTHORED, "Concourse.Plaza")

    if not unreal.EditorLoadingAndSavingUtils.save_dirty_packages(True, True):
        raise RuntimeError("saving failed")
    LOG("saved " + MAP_PATH)


build()
