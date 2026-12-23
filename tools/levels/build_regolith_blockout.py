"""
build_regolith_blockout.py: generates /Game/Maps/L_Regolith, the first rough
blockout of Regolith, the lunar dig-and-build realm, and its realm manifest
/Game/Realms/RM_Regolith.

The level is rebuilt from scratch each run, so edit the layout here rather
than in the editor until the blockout is signed off and art takes over.
The manifest is updated in place, so references to it stay valid.

Run headless from the repo root (the editor must be closed):

    "C:/Program Files/Epic Games/UE_5.8/Engine/Binaries/Win64/UnrealEditor-Cmd.exe"
        engine/TheDomain.uproject -run=pythonscript
        -script="tools/levels/build_regolith_blockout.py"
        -unattended -nullrhi -nosplash

Layout (metres, +X = north, crater centre at the origin):

  * Dig Site: a 64 m square of diggable voxel regolith sunk into the middle
    of the crater (Sandbox zone; left mouse digs, right mouse builds).
  * Crater rim: a broken ring of rock berms around the dig site, open to the
    south where the path from the gate comes in.
  * Return gate: a regolith arch 80 m south of the crater, leading back to
    the Concourse. Players arriving from the Concourse spawn 10 m in front
    of it (PlayerStart tagged "Concourse"), facing the crater.
  * Outpost: a landing pad, hab module, mast and solar panels west of the
    path.
  * Sky: no atmosphere, so the sky is black; a hard low sun, the Earth
    hanging over the crater.

Realm manifest: 0.17 g, with jump speed scaled to 0.6 so a hop peaks at about
5 m (twice an Earth jump, well under the 12 m perimeter ridge), and extra
air control for steering through the long hang time. The level names its
realm through a Nexus Realm Info actor; UNexusZoneRegistry applies
the manifest when play starts.
"""

import math
import os
import shutil

import unreal

LOG = lambda msg: unreal.log("REGOLITH " + str(msg))

MAP_PATH = "/Game/Maps/L_Regolith"
MAT_DIR = "/Game/Regolith/Materials"
REALM_DIR = "/Game/Realms"
MANIFEST_NAME = "RM_Regolith"
M = 100.0  # cm per metre

# Hard, low lunar sun over a black sky.
SUN_PITCH = 22.0      # degrees above the horizon
SUN_LUX = 10.0
EXPOSURE_EV100 = 3.0  # pinned exposure; lower is brighter

eal = unreal.EditorAssetLibrary
mel = unreal.MaterialEditingLibrary
asset_tools = unreal.AssetToolsHelpers.get_asset_tools()
actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
level_editor = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)

CUBE = eal.load_asset("/Engine/BasicShapes/Cube.Cube")
CYLINDER = eal.load_asset("/Engine/BasicShapes/Cylinder.Cylinder")
SPHERE = eal.load_asset("/Engine/BasicShapes/Sphere.Sphere")
FONT = eal.load_asset("/Engine/EngineFonts/RobotoDistanceField.RobotoDistanceField")
TEXT_MAT = None  # set in build(): glowing sign text


# --------------------------------------------------------------------------
# Realm manifest
# --------------------------------------------------------------------------

def realm_manifest(name, settings):
    """Creates or updates the realm manifest at REALM_DIR/name."""
    eal.make_directory(REALM_DIR)
    path = REALM_DIR + "/" + name
    manifest = eal.load_asset(path) if eal.does_asset_exist(path) else None
    if manifest is None:
        factory = unreal.DataAssetFactory()
        factory.set_editor_property("data_asset_class", unreal.NexusRealmManifest)
        manifest = asset_tools.create_asset(name, REALM_DIR, unreal.NexusRealmManifest, factory)
    for prop, value in settings.items():
        manifest.set_editor_property(prop, value)
    return manifest


def zone_rules(combat=False, building=False):
    rules = unreal.NexusZoneRules()
    rules.set_editor_property("allow_combat", combat)
    rules.set_editor_property("allow_building", building)
    return rules


# --------------------------------------------------------------------------
# Materials: one parent with Color + Emissive, and an instance per use.
# --------------------------------------------------------------------------

def make_parent_material():
    path = MAT_DIR + "/M_Regolith_Graybox"
    if eal.does_asset_exist(path):
        eal.delete_asset(path)
    mat = asset_tools.create_asset("M_Regolith_Graybox", MAT_DIR, unreal.Material, unreal.MaterialFactoryNew())
    color = mel.create_material_expression(mat, unreal.MaterialExpressionVectorParameter, -600, 0)
    color.set_editor_property("parameter_name", "Color")
    color.set_editor_property("default_value", unreal.LinearColor(0.5, 0.5, 0.5, 1.0))
    emissive = mel.create_material_expression(mat, unreal.MaterialExpressionScalarParameter, -600, 250)
    emissive.set_editor_property("parameter_name", "Emissive")
    emissive.set_editor_property("default_value", 0.0)
    rough = mel.create_material_expression(mat, unreal.MaterialExpressionScalarParameter, -600, 400)
    rough.set_editor_property("parameter_name", "Roughness")
    rough.set_editor_property("default_value", 0.9)
    mul = mel.create_material_expression(mat, unreal.MaterialExpressionMultiply, -300, 200)
    mel.connect_material_expressions(color, "", mul, "A")
    mel.connect_material_expressions(emissive, "", mul, "B")
    mel.connect_material_property(color, "", unreal.MaterialProperty.MP_BASE_COLOR)
    mel.connect_material_property(mul, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    mel.connect_material_property(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
    mel.recompile_material(mat)
    return mat


def make_text_material():
    """Unlit, glowing sign text (same set-up as the Concourse's M_NeonText)."""
    path = MAT_DIR + "/M_Regolith_SignText"
    if eal.does_asset_exist(path):
        eal.delete_asset(path)
    mat = asset_tools.create_asset("M_Regolith_SignText", MAT_DIR, unreal.Material, unreal.MaterialFactoryNew())
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
    mat.set_editor_property("opacity_mask_clip_value", 0.5)
    font = mel.create_material_expression(mat, unreal.MaterialExpressionFontSampleParameter, -600, 200)
    font.set_editor_property("parameter_name", "Font")
    font.set_editor_property("font", FONT)
    font.set_editor_property("font_texture_page", 0)
    vcol = mel.create_material_expression(mat, unreal.MaterialExpressionVertexColor, -600, -100)
    glow = mel.create_material_expression(mat, unreal.MaterialExpressionScalarParameter, -600, 0)
    glow.set_editor_property("parameter_name", "Glow")
    glow.set_editor_property("default_value", 4.0)
    mul = mel.create_material_expression(mat, unreal.MaterialExpressionMultiply, -300, -50)
    mel.connect_material_expressions(vcol, "", mul, "A")
    mel.connect_material_expressions(glow, "", mul, "B")
    mel.connect_material_property(mul, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    mel.connect_material_property(font, "A", unreal.MaterialProperty.MP_OPACITY_MASK)
    mel.recompile_material(mat)
    return mat


def make_instance(parent, name, rgb, emissive=0.0, roughness=0.9):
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


# --------------------------------------------------------------------------
# Spawning helpers
# --------------------------------------------------------------------------

def rot(yaw=0.0, pitch=0.0, roll=0.0):
    return unreal.Rotator(roll=roll, pitch=pitch, yaw=yaw)


def finish(actor, label, folder):
    actor.set_actor_label(label)
    actor.set_folder_path(folder)
    # The blockout is small; keep everything resident instead of streaming it.
    actor.set_editor_property("is_spatially_loaded", False)
    return actor


def box(label, folder, centre_m, size_m, material, yaw=0.0, pitch=0.0, collision=True, mesh=None, rotation=None):
    """A basic shape (1 m across) sized in metres, centred at centre_m, turned by yaw/pitch or rotation."""
    loc = unreal.Vector(centre_m[0] * M, centre_m[1] * M, centre_m[2] * M)
    a = actors.spawn_actor_from_class(unreal.StaticMeshActor, loc, rotation or rot(yaw, pitch))
    smc = a.static_mesh_component
    smc.set_static_mesh(mesh or CUBE)
    smc.set_material(0, material)
    a.set_actor_scale3d(unreal.Vector(size_m[0], size_m[1], size_m[2]))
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
    tc.set_text_material(TEXT_MAT)
    tc.set_world_size(size_cm)
    tc.set_horizontal_alignment(unreal.HorizTextAligment.EHTA_CENTER)
    tc.set_vertical_alignment(unreal.VerticalTextAligment.EVRTA_TEXT_CENTER)
    # Keywords matter: unreal.Color's positional order is B, G, R, A.
    tc.set_text_render_color(unreal.Color(r=int(rgb[0] * 255), g=int(rgb[1] * 255), b=int(rgb[2] * 255), a=255))
    return finish(a, label, folder)


def zone(label, centre_m, half_m, kind, zone_id, combat=False, building=False, realm=None, yaw=0.0):
    loc = unreal.Vector(centre_m[0] * M, centre_m[1] * M, centre_m[2] * M)
    a = actors.spawn_actor_from_class(unreal.NexusZoneVolume, loc, rot(yaw))
    a.get_editor_property("bounds").set_box_extent(
        unreal.Vector(half_m[0] * M, half_m[1] * M, half_m[2] * M), False)
    a.set_editor_property("kind", kind)
    a.set_editor_property("zone_id", zone_id)
    a.set_editor_property("rules", zone_rules(combat, building))
    if realm:
        a.set_editor_property("destination_realm", realm)
    return finish(a, label, "Zones")


def point_light(label, folder, pos_m, rgb, candelas, radius_m):
    a = actors.spawn_actor_from_class(unreal.PointLight, unreal.Vector(pos_m[0] * M, pos_m[1] * M, pos_m[2] * M))
    lc = a.light_component
    lc.set_mobility(unreal.ComponentMobility.MOVABLE)
    lc.set_editor_property("intensity_units", unreal.LightUnits.CANDELAS)
    lc.set_intensity(candelas)
    lc.set_light_color(unreal.LinearColor(rgb[0], rgb[1], rgb[2], 1.0))
    lc.set_attenuation_radius(radius_m * M)
    lc.set_cast_shadows(False)
    return finish(a, label, folder)


# --------------------------------------------------------------------------
# Build
# --------------------------------------------------------------------------

def build():
    eal.make_directory(MAT_DIR)
    eal.make_directory("/Game/Maps")

    parent = make_parent_material()
    mi = {
        "ground": make_instance(parent, "MI_Regolith_Ground", (0.30, 0.30, 0.31)),
        "dust": make_instance(parent, "MI_Regolith_Dust", (0.40, 0.39, 0.38)),
        "rock": make_instance(parent, "MI_Regolith_RimRock", (0.22, 0.22, 0.24), roughness=0.95),
        "pad": make_instance(parent, "MI_Regolith_Pad", (0.55, 0.56, 0.58), roughness=0.5),
        "hab": make_instance(parent, "MI_Regolith_Hab", (0.85, 0.85, 0.82), roughness=0.4),
        "panel": make_instance(parent, "MI_Regolith_Panel", (0.02, 0.04, 0.12), roughness=0.15),
        "amber": make_instance(parent, "MI_Regolith_Amber", (1.0, 0.55, 0.12), emissive=8.0),
        "glow": make_instance(parent, "MI_Regolith_Glow", (0.75, 0.85, 1.00), emissive=10.0),
        "field": make_instance(parent, "MI_Regolith_GateField", (0.13, 0.83, 0.93), emissive=3.0),
        "earth": make_instance(parent, "MI_Regolith_Earth", (0.20, 0.45, 1.00), emissive=1.5),
    }
    global TEXT_MAT
    TEXT_MAT = make_text_material()

    manifest = realm_manifest(MANIFEST_NAME, {
        "realm_id": "Regolith",
        "display_name": "Regolith",
        "gravity_scale": 0.17,
        "jump_velocity_scale": 0.6,  # the 7 m/s jump would peak near 15 m at 0.17 g; this gives ~5 m
        "air_control": 0.5,
        "lighting_preset": "HardSun",
        "world_mode": unreal.NexusWorldMode.MIXED,
        "max_players_per_zone": 64,
        "max_npcs_per_zone": 100,
        "default_rules": zone_rules(combat=False, building=False),
    })

    # Fresh World Partition map (realms are World Partition levels).
    if eal.does_asset_exist(MAP_PATH):
        eal.delete_asset(MAP_PATH)
    content = unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_content_dir())
    for d in ("__ExternalActors__/Maps/L_Regolith", "__ExternalObjects__/Maps/L_Regolith"):
        shutil.rmtree(os.path.join(content, d), ignore_errors=True)
    if not level_editor.new_level(MAP_PATH, True):
        raise RuntimeError("could not create " + MAP_PATH)
    LOG("created " + MAP_PATH)
    manifest.set_editor_property("map", eal.load_asset(MAP_PATH))

    info = actors.spawn_actor_from_class(unreal.NexusRealmInfo, unreal.Vector(0, 0, 0))
    info.set_editor_property("manifest", manifest)
    finish(info, "RealmInfo", "Realm")

    # --- Sky and light: black sky, hard sun, the Earth overhead ------------
    sun = actors.spawn_actor_from_class(unreal.DirectionalLight, unreal.Vector(0, 0, 3000),
                                        rot(yaw=-35, pitch=-SUN_PITCH))
    sun.light_component.set_intensity(SUN_LUX)
    sun.light_component.set_light_color(unreal.LinearColor(1.0, 0.98, 0.95, 1.0))
    finish(sun, "Sun", "Lighting")
    # No SkyAtmosphere, so the sky renders black. A dim sky light with a
    # solid lower hemisphere stands in for light bouncing off the ground, so
    # shadows are dark but not pitch black.
    sky = actors.spawn_actor_from_class(unreal.SkyLight, unreal.Vector(0, 0, 3000))
    slc = sky.light_component
    slc.set_mobility(unreal.ComponentMobility.MOVABLE)
    slc.set_editor_property("real_time_capture", True)
    slc.set_editor_property("lower_hemisphere_is_black", True)  # i.e. use lower_hemisphere_color
    slc.set_editor_property("lower_hemisphere_color", unreal.LinearColor(0.25, 0.25, 0.26, 1.0))
    slc.set_intensity(0.6)
    finish(sky, "SkyLight", "Lighting")
    ppv = actors.spawn_actor_from_class(unreal.PostProcessVolume, unreal.Vector(0, 0, 0))
    ppv.set_editor_property("unbound", True)
    pp = ppv.get_editor_property("settings")
    for prop, value in (("auto_exposure_min_brightness", EXPOSURE_EV100),
                        ("auto_exposure_max_brightness", EXPOSURE_EV100), ("bloom_intensity", 0.8)):
        pp.set_editor_property("override_" + prop, True)
        pp.set_editor_property(prop, value)
    ppv.set_editor_property("settings", pp)
    finish(ppv, "PostProcess_HardSun", "Lighting")
    box("Earth", "Lighting", (420, -260, 260), (70, 70, 70), mi["earth"], mesh=SPHERE, collision=False)

    # --- Ground, with a hole for the sunken Dig Site -----------------------
    G = 150.0   # ground half-size
    D = 32.0    # dig site half-size: 4 x 4 chunks of 32 voxels at 50 cm
    f = "Ground"
    slab("Ground_N", f, D, G, -G, G, 0.0, 1.0, mi["ground"])
    slab("Ground_S", f, -G, -D, -G, G, 0.0, 1.0, mi["ground"])
    slab("Ground_W", f, -D, D, -G, -D, 0.0, 1.0, mi["ground"])
    slab("Ground_E", f, -D, D, D, G, 0.0, 1.0, mi["ground"])
    for i, (x0, x1, y0, y1) in enumerate([(-G, G, G, G + 3), (-G, G, -G - 3, -G), (G, G + 3, -G, G),
                                          (-G - 3, -G, -G, G)]):
        slab("PerimeterRidge_%d" % i, f, x0, x1, y0, y1, 12.0, 13.0, mi["rock"])

    # --- Dig Site: voxel regolith sunk below the crater floor ---------------
    f = "DigSite"
    depth = 8.0  # the zone is 16 m tall with its mean surface ~6.4 m up: a ~1.6 m deep basin
    site = actors.spawn_actor_from_class(unreal.NexusSandboxZone, unreal.Vector(-D * M, -D * M, -depth * M), rot())
    site.set_editor_property("zone_size_in_chunks", unreal.IntVector(4, 4, 1))
    site.set_editor_property("voxel_size", 50.0)
    site.set_editor_property("seed", 1969)
    site.set_editor_property("material", mi["dust"])
    site.set_editor_property("persistence_id", "Regolith.DigSite")  # digs survive leaving
    finish(site, "DigSite_Terrain", f)
    for i, (x0, x1, y0, y1) in enumerate([(-D - 0.5, D + 0.5, -D - 0.5, -D), (-D - 0.5, D + 0.5, D, D + 0.5),
                                          (-D - 0.5, -D, -D, D), (D, D + 0.5, -D, D)]):
        slab("DigSite_Edge%d" % i, f, x0, x1, y0, y1, 0.2, 0.2, mi["amber"])
    text("Sign_DigSite", f, (-D - 1.0, 0, 3.5), 180.0, "DIG SITE", (1.0, 0.6, 0.2), size_cm=200.0)
    for i, (x, y) in enumerate(((-D, -D), (-D, D), (D, -D), (D, D))):
        box("DigSite_LightMast%d" % i, f, (x * 1.06, y * 1.06, 4.0), (0.3, 0.3, 8.0), mi["pad"], mesh=CYLINDER)
        point_light("DigSite_Light%d" % i, f, (x * 0.95, y * 0.95, 8.5), (1.0, 0.85, 0.65), 400.0, 45.0)

    # --- Crater rim: rock berms in a ring, open to the south ----------------
    f = "CraterRim"
    R, n = 52.0, 28
    for i in range(n):
        ang = 2 * math.pi * i / n
        if abs(math.cos(ang) + 1.0) < 0.15:  # leave a gap facing south (-X)
            continue
        x, y = R * math.cos(ang), R * math.sin(ang)
        h = 4.0 + 2.5 * math.sin(3 * ang + 1.0) ** 2
        box("Rim_%02d" % i, f, (x, y, h / 2 - 1.0), (9.0, 14.0, h), mi["rock"],
            yaw=math.degrees(ang), pitch=-18.0)
    boulders = [(-20, 44, 3.5), (30, -46, 4.0), (60, 24, 2.5), (-40, -62, 3.0), (75, -70, 5.0),
                (-90, 70, 4.5), (100, 95, 6.0), (-110, -100, 5.5), (45, 90, 2.0), (-60, 40, 1.8)]
    for i, (x, y, s) in enumerate(boulders):
        box("Boulder_%02d" % i, f, (x, y, s * 0.3), (s, s * 1.2, s * 0.8), mi["rock"], mesh=SPHERE, yaw=i * 37.0)

    # --- Return gate to the Concourse ---------------------------------------
    # The gate faces north (towards the crater); stepping south through it
    # returns to the Concourse.
    f = "Gate"
    gx, gR, spring, t = -80.0, 5.0, 6.0, 1.2
    box("Gate_Step", f, (gx, 0, 0.15), (6.0, 10.0, 0.3), mi["pad"])
    for side in (-1, 1):
        box("Gate_Pillar%d" % side, f, (gx, side * gR, spring / 2), (1.4, t, spring), mi["rock"])
        box("Gate_PillarGlow%d" % side, f, (gx + 0.72, side * (gR - t / 2 - 0.02), spring / 2), (0.12, 0.12, spring),
            mi["glow"], collision=False)
    segments = 12
    for i in range(segments):
        phi = math.pi * (i + 0.5) / segments
        y, z = gR * math.cos(phi), spring + gR * math.sin(phi)
        length = 2 * gR * math.sin(math.pi / (2 * segments)) * 1.12
        # Each segment: X through the gate, Z pointing out from the arch centre.
        radial = unreal.Vector(0, math.cos(phi), math.sin(phi))
        box("Gate_Arch%02d" % i, f, (gx, y, z), (1.4, length + 0.25, t), mi["rock"],
            rotation=unreal.MathLibrary.make_rot_from_zx(radial, unreal.Vector(1, 0, 0)))
    inner = gR - t / 2
    box("Gate_Field", f, (gx, 0, spring / 2), (0.1, inner * 2, spring), mi["field"], collision=False)
    box("Gate_FieldHead", f, (gx, 0, spring), (inner * 2, inner * 2, 0.1), mi["field"], mesh=CYLINDER,
        pitch=90.0, collision=False)
    text("Gate_Sign", f, (gx + 0.8, 0, spring + gR + 2.0), 0.0, "THE CONCOURSE", (0.4, 0.9, 1.0), size_cm=170.0)
    point_light("Gate_Glow", f, (gx + 3.5, 0, 4.0), (0.4, 0.9, 1.0), 250.0, 20.0)
    zone("Zone_Portal_Concourse", (gx, 0, 5.0), (1.5, 4.0, 5.0), unreal.NexusZoneKind.PORTAL,
         "Regolith.Gate.Concourse", realm="Concourse", yaw=180.0)

    # Arrivals from the Concourse land just in front of the gate, facing the crater.
    start = actors.spawn_actor_from_class(unreal.PlayerStart, unreal.Vector((gx + 10.0) * M, 0, 1.2 * M), rot(yaw=0))
    start.set_editor_property("player_start_tag", "Concourse")
    finish(start, "PlayerStart_FromConcourse", f)
    text("Sign_Welcome", "Gate", (gx + 28.0, 0, 7.0), 180.0, "REGOLITH", (0.85, 0.9, 1.0), size_cm=320.0)
    slab("Path", "Gate", gx - 3.0, -D - 0.5, -3.0, 3.0, 0.05, 0.1, mi["pad"])

    # --- Outpost: landing pad, hab, mast, solar panels ----------------------
    f = "Outpost"
    ox, oy = -60.0, 30.0
    box("Pad", f, (ox, oy, 0.15), (18, 18, 0.3), mi["pad"], mesh=CYLINDER)
    box("Pad_Ring", f, (ox, oy, 0.31), (16, 16, 0.02), mi["amber"], mesh=CYLINDER, collision=False)
    box("Hab", f, (ox - 2.0, oy + 18.0, 2.4), (4.5, 4.5, 12.0), mi["hab"], mesh=CYLINDER, pitch=90.0)
    box("Hab_Door", f, (ox + 4.05, oy + 18.0, 1.4), (0.1, 1.4, 2.2), mi["amber"], collision=False)
    box("Hab_Airlock", f, (ox + 5.2, oy + 18.0, 1.4), (2.2, 2.4, 2.8), mi["hab"])
    box("Mast", f, (ox - 10.0, oy + 8.0, 7.5), (0.4, 0.4, 15.0), mi["pad"], mesh=CYLINDER)
    box("Mast_Beacon", f, (ox - 10.0, oy + 8.0, 15.3), (0.8, 0.8, 0.8), mi["amber"], mesh=SPHERE, collision=False)
    point_light("Mast_Light", f, (ox - 10.0, oy + 8.0, 15.3), (1.0, 0.55, 0.12), 150.0, 25.0)
    for i in range(4):
        x = ox - 6.0 + i * 5.0
        box("Solar_Post%d" % i, f, (x, oy - 14.0, 1.0), (0.2, 0.2, 2.0), mi["pad"], mesh=CYLINDER)
        box("Solar_Panel%d" % i, f, (x, oy - 14.0, 2.1), (4.0, 2.4, 0.08), mi["panel"], pitch=25.0)
    text("Sign_Outpost", f, (ox + 9.5, oy, 3.5), 0.0, "OUTPOST", (1.0, 0.6, 0.2), size_cm=150.0)

    # --- Zones ---------------------------------------------------------------
    zone("Zone_Regolith", (0, 0, 100.0), (G, G, 150.0), unreal.NexusZoneKind.AUTHORED, "Regolith")
    zone("Zone_DigSite", (0, 0, -2.0), (D, D, 10.0), unreal.NexusZoneKind.SANDBOX, "Regolith.DigSite",
         building=True)

    if not unreal.EditorLoadingAndSavingUtils.save_dirty_packages(True, True):
        raise RuntimeError("saving failed")
    LOG("saved " + MAP_PATH + " and " + REALM_DIR + "/" + MANIFEST_NAME)


build()
