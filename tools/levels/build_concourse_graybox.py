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
    plaza, one per launch realm, each arch themed on its realm (lunar,
    volcanic, jungle, pixel arcade, film lot). Each holds a Portal zone.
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

Realm: the script also creates or updates the realm manifest
/Game/Realms/RM_Concourse and places a Nexus Realm Info actor naming it.
Each gate has a PlayerStart in front of it, tagged with the gate's realm,
where players coming back from that realm arrive.
"""

import math
import os
import shutil
import sys

import unreal

# Shared helpers live next to this script.
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import lighting_presets  # noqa: E402

LOG = lambda msg: unreal.log("CONCOURSE " + str(msg))

MAP_PATH = "/Game/Maps/L_Concourse"
MAT_DIR = "/Game/Concourse/Materials"
REALM_DIR = "/Game/Realms"
MANIFEST_NAME = "RM_Concourse"
M = 100.0  # cm per metre

eal = unreal.EditorAssetLibrary
mel = unreal.MaterialEditingLibrary
asset_tools = unreal.AssetToolsHelpers.get_asset_tools()
actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
level_editor = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)

CUBE = eal.load_asset("/Engine/BasicShapes/Cube.Cube")
CYLINDER = eal.load_asset("/Engine/BasicShapes/Cylinder.Cylinder")
SPHERE = eal.load_asset("/Engine/BasicShapes/Sphere.Sphere")
CONE = eal.load_asset("/Engine/BasicShapes/Cone.Cone")
FONT = eal.load_asset("/Engine/EngineFonts/RobotoDistanceField.RobotoDistanceField")
TEXT_MAT = None  # set in build(): glowing sign text
GRID = eal.load_asset("/Engine/EngineMaterials/WorldGridMaterial.WorldGridMaterial")

# Hero-asset swap-in path for gate_regolith(). Not created by this script: a
# one-time manual import of tools/asset-gen/portals/exports/RegolithGate_Orion.fbx
# via the Content Browser (Combine Meshes on, so the ~175 sub-objects collapse
# to one StaticMesh), placed at this path. gate_regolith() checks for it and
# falls back to its procedural arch when it isn't there yet.
REGOLITH_HERO_MESH_PATH = "/Game/Regolith/Meshes/SM_RegolithGate_Orion.SM_RegolithGate_Orion"


# --------------------------------------------------------------------------
# Realm manifest
# --------------------------------------------------------------------------

def realm_manifest(name, settings):
    """Creates or updates the realm manifest at REALM_DIR/name, in place so
    that references to it stay valid."""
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


def make_text_material():
    """Unlit, glowing sign text. TextRender feeds its font into any font
    parameter and its colour in as vertex colour, so one material serves
    every sign."""
    path = MAT_DIR + "/M_NeonText"
    if eal.does_asset_exist(path):
        eal.delete_asset(path)
    mat = asset_tools.create_asset("M_NeonText", MAT_DIR, unreal.Material, unreal.MaterialFactoryNew())
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
    mat.set_editor_property("opacity_mask_clip_value", 0.5)  # distance-field glyph edge
    font = mel.create_material_expression(mat, unreal.MaterialExpressionFontSampleParameter, -600, 200)
    font.set_editor_property("parameter_name", "Font")
    font.set_editor_property("font", FONT)
    font.set_editor_property("font_texture_page", 0)
    vcol = mel.create_material_expression(mat, unreal.MaterialExpressionVertexColor, -600, -100)
    glow = mel.create_material_expression(mat, unreal.MaterialExpressionScalarParameter, -600, 0)
    glow.set_editor_property("parameter_name", "Glow")
    glow.set_editor_property("default_value", 6.0)
    mul = mel.create_material_expression(mat, unreal.MaterialExpressionMultiply, -300, -50)
    mel.connect_material_expressions(vcol, "", mul, "A")
    mel.connect_material_expressions(glow, "", mul, "B")
    mel.connect_material_property(mul, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    mel.connect_material_property(font, "A", unreal.MaterialProperty.MP_OPACITY_MASK)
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


def mesh_actor(label, folder, centre_m, rotation, size_m, material, mesh=None, collision=True):
    """A basic shape (1 m across, centred on its pivot) scaled to size_m metres."""
    loc = unreal.Vector(centre_m[0] * M, centre_m[1] * M, centre_m[2] * M)
    a = actors.spawn_actor_from_class(unreal.StaticMeshActor, loc, rotation)
    smc = a.static_mesh_component
    smc.set_static_mesh(mesh or CUBE)
    smc.set_material(0, material)
    a.set_actor_scale3d(unreal.Vector(size_m[0], size_m[1], size_m[2]))  # basic shapes are 1 m
    if not collision:
        smc.set_collision_enabled(unreal.CollisionEnabled.NO_COLLISION)
        smc.set_editor_property("cast_shadow", False)
    return finish(a, label, folder)


def box(label, folder, centre_m, size_m, material, yaw=0.0, pitch=0.0, collision=True, mesh=None):
    """A basic shape sized in metres, centred at centre_m, turned by yaw/pitch."""
    return mesh_actor(label, folder, centre_m, rot(yaw, pitch), size_m, material, mesh=mesh, collision=collision)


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


def zone(label, centre_m, half_m, kind, zone_id, combat=False, building=False, realm=None, yaw=0.0,
         display_name=None):
    loc = unreal.Vector(centre_m[0] * M, centre_m[1] * M, centre_m[2] * M)
    a = actors.spawn_actor_from_class(unreal.NexusZoneVolume, loc, rot(yaw))
    a.get_editor_property("bounds").set_box_extent(
        unreal.Vector(half_m[0] * M, half_m[1] * M, half_m[2] * M), False)
    a.set_editor_property("kind", kind)
    a.set_editor_property("zone_id", zone_id)
    a.set_editor_property("rules", zone_rules(combat, building))
    if display_name:
        a.set_editor_property("display_name", display_name)
    if realm:
        a.set_editor_property("destination_realm", realm)
    return finish(a, label, "Zones")


def towards_origin_yaw(x, y):
    return math.degrees(math.atan2(-y, -x))


# --------------------------------------------------------------------------
# Realm gates. Each gate is built in its own frame: local +X points away from
# the plaza (through the gate), +Y to the right as seen from the plaza, +Z up.
# The glowing field is the portal's face; the arch around it is themed on the
# realm behind it.
# --------------------------------------------------------------------------

class Gate:
    def __init__(self, name, ang, radius, field_mi, glow_mi):
        self.name, self.tag = name, name.replace(" ", "")
        self.folder = "Gates/" + name
        self.fwd = (math.cos(ang), math.sin(ang))
        self.right = (-math.sin(ang), math.cos(ang))
        self.c = (radius * self.fwd[0], radius * self.fwd[1])
        self.yaw = math.degrees(ang)
        self.field_mi, self.glow_mi = field_mi, glow_mi
        self.count = 0

    def vec(self, v):
        return unreal.Vector(v[0] * self.fwd[0] + v[1] * self.right[0],
                             v[0] * self.fwd[1] + v[1] * self.right[1], v[2])

    def world(self, p):
        return (self.c[0] + p[0] * self.fwd[0] + p[1] * self.right[0],
                self.c[1] + p[0] * self.fwd[1] + p[1] * self.right[1], p[2])

    def part(self, pos, size, mat, mesh=None, x=(1, 0, 0), z=(0, 0, 1), collision=True):
        """A basic shape at local pos, its own X and Z axes along local x and z."""
        self.count += 1
        rotation = unreal.MathLibrary.make_rot_from_zx(self.vec(z), self.vec(x))
        return mesh_actor("Gate_%s_%03d" % (self.tag, self.count), self.folder, self.world(pos), rotation,
                          size, mat, mesh=mesh, collision=collision)

    def glow(self, pos, size, mesh=None, x=(1, 0, 0), z=(0, 0, 1), mat=None):
        return self.part(pos, size, mat or self.glow_mi, mesh=mesh, x=x, z=z, collision=False)

    # Field shapes -----------------------------------------------------------
    def hero_mesh(self, label, static_mesh, scale=1.0, z_offset=0.0, materials=None):
        """Places one pre-authored hero static mesh at the gate's origin, facing
        out along local +X (away from the plaza) the same way procedural gate
        parts do. Used in place of a gate_*() function's procedural geometry
        once that gate has a real imported asset; see REGOLITH_HERO_MESH_PATH."""
        rotation = unreal.MathLibrary.make_rot_from_zx(self.vec((0, 0, 1)), self.vec((1, 0, 0)))
        loc = self.world((0, 0, z_offset))
        world_loc = unreal.Vector(loc[0] * M, loc[1] * M, loc[2] * M)
        a = actors.spawn_actor_from_class(unreal.StaticMeshActor, world_loc, rotation)
        smc = a.static_mesh_component
        smc.set_static_mesh(static_mesh)
        a.set_actor_scale3d(unreal.Vector(scale, scale, scale))
        if materials:
            for i, mat in enumerate(materials):
                if mat is not None:
                    smc.set_material(i, mat)
        return finish(a, label, self.folder)

    def field_rect(self, z0, z1, half_w):
        self.glow((0, 0, (z0 + z1) / 2), (0.1, half_w * 2, z1 - z0), mat=self.field_mi)

    def field_round(self, spring, radius):
        """A doorway with a semicircular head springing at height `spring`."""
        self.field_rect(0, spring, radius)
        self.glow((0, 0, spring), (radius * 2, radius * 2, 0.1), mesh=CYLINDER, x=(0, 1, 0), z=(1, 0, 0),
                  mat=self.field_mi)

    def arc(self, radius, spring, segments, size_fn, mat, mesh=None, x_off=0.0, wobble=None, glow=False):
        """Segments along a semicircle in the gate plane. size_fn(length) gives the part size."""
        for i in range(segments):
            phi = math.pi * (i + 0.5) / segments
            r = radius + (wobble(phi) if wobble else 0.0)
            pos = (x_off, r * math.cos(phi), spring + r * math.sin(phi))
            tangent = (0, -math.sin(phi), math.cos(phi))
            length = 2 * r * math.sin(math.pi / (2 * segments)) * 1.12
            if mesh is CYLINDER or mesh is CONE:  # round parts run along their own Z
                self.part(pos, size_fn(length), mat, mesh=mesh, x=(1, 0, 0), z=tangent, collision=not glow)
            else:
                self.part(pos, size_fn(length), mat, mesh=mesh, x=tangent, z=(1, 0, 0), collision=not glow)


def gate_regolith(g, m):
    """Lunar frontier, now an industrial ore-containment gate.

    27 Dec 2026: the realm's hero-portal direction changed from the carved
    shrine-arch concept (tools/asset-gen/portals/regolith_shrine.py, still
    present for reference) to an "Orion Mining Corp" ore-containment gate,
    modelled live in Blender and exported to
    tools/asset-gen/portals/exports/RegolithGate_Orion.{fbx,glb} (source
    .blend alongside it). concourse-planet-scale-and-portal-modelling.md
    needs its §3/§4.1 updated to match — not done yet, flagged here so it
    isn't lost.

    This function uses that hero mesh if it has been imported into the
    project as REGOLITH_HERO_MESH_PATH (a one-time Content Browser import
    this headless script can't do itself — see that constant's comment),
    and falls back to the original basic-shape procedural arch otherwise,
    so the gate never goes missing if the import hasn't happened yet."""
    hero = eal.load_asset(REGOLITH_HERO_MESH_PATH) if eal.does_asset_exist(REGOLITH_HERO_MESH_PATH) else None
    if hero is not None:
        g.hero_mesh("Gate_%s_Hero" % g.tag, hero, scale=1.0)
        g.field_round(6.0, 2.3)  # keep the portal-zone trigger volume the same size/spot
        return 17.0

    R, spring, t = 5.0, 6.0, 1.2
    inner = R - t / 2
    for side in (-1, 1):
        g.part((0, side * R, spring / 2), (1.4, t, spring), m["rock"])
        g.glow((-0.72, side * (inner - 0.02), spring / 2), (0.12, 0.12, spring))
    g.arc(R, spring, 12, lambda L: (L + 0.25, t, 1.4), m["rock"])
    g.arc(inner - 0.02, spring, 24, lambda L: (L, 0.12, 0.12), g.glow_mi, x_off=-0.72, glow=True)
    g.glow((0, 0, spring + R + 3.4), (3.2, 3.2, 3.2), mesh=SPHERE, mat=m["moon"])
    for x, y, s in ((0.6, 6.8, 1.8), (-0.4, -6.6, 1.5), (1.2, 7.9, 1.0), (0.8, -7.6, 1.2), (-1.0, 6.2, 0.7)):
        g.part((x, y, s * 0.35), (s, s * 1.15, s * 0.8), m["rock"], mesh=SPHERE)
    g.field_round(spring, inner + 0.1)
    return 17.0


def gate_cinderreach(g, m):
    """Volcanic: two obsidian spires lean into a jagged point, veined with lava."""
    base_y, apex_y, apex_z, r0 = 5.6, 0.4, 13.0, 1.2
    for side in (-1, 1):
        dy, dz = side * (apex_y - base_y), apex_z
        length = math.hypot(dy, dz)
        axis = (0, dy / length, dz / length)
        g.part((0, side * (base_y + apex_y) / 2, apex_z / 2), (r0 * 2, r0 * 2, length), m["obsidian"],
               mesh=CONE, z=axis)
        for k, t in enumerate((0.08, 0.2, 0.33, 0.46, 0.6, 0.74)):  # lava seams on the plaza face
            r = r0 * (1 - t)
            y = side * (base_y + (apex_y - base_y) * t) - side * r * 0.35
            g.glow((-r * 0.85, y, apex_z * t), (0.18, 0.5 * (1 - t) + 0.15, 0.9 * (1 - t) + 0.3),
                   x=(1, 0, 0), z=(0, side * 0.5 * (-1) ** k, 0.87))
    for x, y, h, lean in ((0.8, 7.4, 5.0, 18), (1.4, -7.2, 6.0, -22), (-0.6, 8.6, 3.0, 35),
                          (-0.4, -8.4, 3.4, -30), (2.2, 6.0, 4.0, 8), (2.0, -5.8, 3.6, -10)):
        a = math.radians(lean)
        g.part((x, y + math.sin(a) * h / 2, math.cos(a) * h / 2 - 0.2), (h * 0.3, h * 0.3, h), m["obsidian"],
               mesh=CONE, z=(0, math.sin(a), math.cos(a)))
    g.glow((-1.0, 0, 0.32), (4.5, 8.0, 0.04), mesh=CYLINDER)  # lava pool on the step
    for z0 in range(0, 12):  # field follows the spires' inner edge
        t = (z0 + 1) / apex_z
        half = base_y - (base_y - apex_y) * t - r0 * 1.08 * (1 - t) + 0.25
        if half > 0.1:
            g.field_rect(z0, z0 + 1, half)
    return 16.5


def gate_verdance(g, m):
    """Bioluminescent jungle: twisted vines with glowing bulbs, a canopy and a floating island."""
    R, spring = 5.0, 5.5
    for k, (r, d, ph) in enumerate(((R, 0.8, 0.0), (R + 0.45, 0.55, 1.7))):
        x_off = 0.25 - 0.5 * k
        wob = lambda phi, ph=ph: 0.22 * math.sin(3 * phi + ph)
        g.arc(r, spring, 14, lambda L, d=d: (d, d, L + 0.3), m["vine"], mesh=CYLINDER, x_off=x_off, wobble=wob)
        for side in (-1, 1):
            g.part((x_off, side * r, spring / 2), (d * 1.1, d * 1.1, spring + 0.2), m["vine"], mesh=CYLINDER)
            g.part((x_off, side * (r + 0.4), 0.3), (d * 2.4, d * 2.2, 0.9), m["vine"], mesh=SPHERE)
    for i in range(0, 14, 2):  # bulbs along the inner vine
        phi = math.pi * (i + 0.5) / 14
        g.glow((-0.45, R * math.cos(phi), spring + R * math.sin(phi)), (0.55, 0.55, 0.55), mesh=SPHERE)
    for phi in (0.55, 1.15, 1.95, 2.6):  # hanging pods
        y, z = (R - 0.2) * math.cos(phi), spring + (R - 0.2) * math.sin(phi)
        g.part((0, y, z - 0.6), (0.08, 0.08, 1.2), m["vine"], mesh=CYLINDER, collision=False)
        g.glow((0, y, z - 1.35), (0.45, 0.45, 0.6), mesh=SPHERE, mat=m["bloom"])
    for x, y, z, s in ((0.2, -2.2, 11.0, (3.2, 3.0, 1.5)), (0.0, 2.4, 11.2, (3.0, 3.2, 1.4)),
                       (0.4, 0.0, 11.9, (3.8, 3.6, 1.7)), (-0.3, 4.6, 9.6, (2.0, 2.0, 1.1))):
        g.part((x, y, z), s, m["leaf"], mesh=SPHERE, collision=False)
    g.part((0, 0, 13.6), (3.2, 3.2, 2.4), m["island"], mesh=CONE, z=(0, 0, -1), collision=False)
    g.part((0, 0, 14.9), (3.5, 3.5, 0.3), m["leaf"], mesh=CYLINDER, collision=False)
    g.part((0, 0.3, 15.6), (0.25, 0.25, 1.3), m["vine"], mesh=CYLINDER, collision=False)
    g.glow((0, 0.3, 16.4), (1.3, 1.3, 1.1), mesh=SPHERE, mat=m["bloom"])
    g.field_round(spring, R - 0.35)
    return 18.0


def gate_gridfall(g, m):
    """Wireframe arcade: a stepped pixel-art arch, neon-faced blocks and a grid floor."""
    half_cells = [(5, z + 0.5) for z in range(7)] + [(4, 7.5), (5, 7.5), (3, 8.5), (4, 8.5), (2, 9.5), (3, 9.5),
                                                      (1, 10.5), (2, 10.5)]
    cells = [(y, z) for y, z in half_cells] + [(-y, z) for y, z in half_cells] + [(0, 10.5)]
    for y, z in cells:
        g.part((0, y, z), (1.2, 1.0, 1.0), m["pixel"])
        face = g.glow_mi if (int(y) + int(z)) % 2 == 0 else m["cyan"]
        for x in (-0.62, 0.62):
            g.glow((x, y, z), (0.04, 0.78, 0.78), mat=face)
    for i, (y, z, s) in enumerate(((-6.6, 9.0, 0.5), (6.9, 10.4, 0.6), (-3.2, 12.6, 0.45), (3.9, 12.1, 0.5),
                                   (0.6, 13.4, 0.7), (-7.4, 11.6, 0.35), (7.6, 8.2, 0.4))):
        g.glow((0, y, z), (s, s, s), mat=g.glow_mi if i % 2 else m["cyan"])
    for x in (-2.9, -1.45, 0.0, 1.45, 2.9):  # grid floor on the step
        g.glow((x, 0, 0.31), (0.06, 9.8, 0.02))
    for k in range(9):
        g.glow((0, -5 + k * 1.25, 0.31), (5.9, 0.06, 0.02))
    for z0, z1, half in ((0, 7, 4.5), (7, 8, 3.5), (8, 9, 2.5), (9, 10, 1.5)):
        g.field_rect(z0, z1, half)
    return 16.0


def gate_backlot(g, m):
    """Film-studio lot: a giant clapperboard on marquee-lit posts."""
    for side in (-1, 1):
        g.part((0, side * 5.0, 5.0), (0.9, 0.9, 10.0), m["steel"])
    g.part((0, 0, 10.8), (1.0, 12.0, 1.6), m["black"])
    for x in (-0.52, 0.52):
        for i in range(-5, 6):
            g.part((x, i * 1.0, 10.8), (0.04, 0.42, 1.9), m["white"], z=(0, 0.6, 0.8), collision=False)
    hinge, a = (-6.0, 11.65), math.radians(11)
    d, n = (0, math.cos(a), math.sin(a)), (0, -math.sin(a), math.cos(a))
    centre = (0, hinge[0] + 6.2 * d[1] + 0.45 * n[1], hinge[1] + 6.2 * d[2] + 0.45 * n[2])
    g.part(centre, (12.4, 0.9, 1.0), m["black"], x=d, z=(1, 0, 0))
    for x in (-0.52, 0.52):
        for k in range(-5, 6):
            u = k * 1.1
            p = (x, centre[1] + u * d[1], centre[2] + u * d[2])
            diag = (0, 0.6 * d[1] + 0.8 * n[1], 0.6 * d[2] + 0.8 * n[2])
            g.part(p, (0.04, 0.4, 1.05), m["white"], z=diag, collision=False)
    z = 0.6
    while z < 9.8:  # marquee bulbs up the posts
        for side in (-1, 1):
            g.glow((-0.5, side * 4.5, z), (0.28, 0.28, 0.28), mesh=SPHERE, mat=m["bulb"])
        z += 0.8
    y = -4.0
    while y <= 4.01:
        g.glow((-0.5, y, 9.85), (0.28, 0.28, 0.28), mesh=SPHERE, mat=m["bulb"])
        y += 0.8
    g.field_rect(0, 9.9, 4.55)
    return 16.0


GATE_BUILDERS = {
    "Regolith": gate_regolith,
    "Cinderreach": gate_cinderreach,
    "Verdance": gate_verdance,
    "Gridfall": gate_gridfall,
    "The Backlot": gate_backlot,
}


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
# Lived-in dressing: a repeated-prop pass over the Plaza, Market Row and
# Skywalk so the Concourse reads as inhabited rather than an empty graybox.
# Everything here is the same basic-shape-plus-material-instance vocabulary
# the rest of this script uses (no bespoke meshes), and nothing overhead or
# decorative carries collision, so it never blocks movement or the dig/build
# tool.
# --------------------------------------------------------------------------

def _lamp_post(folder, label, pos_m, m, height=4.2):
    x, y, z = pos_m
    box(label + "_Post", folder, (x, y, z + height / 2), (0.22, 0.22, height), m["tower"])
    box(label + "_Arm", folder, (x, y, z + height - 0.15), (0.6, 0.22, 0.18), m["tower"], collision=False)
    box(label + "_Globe", folder, (x, y, z + height - 0.05), (0.42, 0.42, 0.42), m["bollard"],
        mesh=SPHERE, collision=False)


def _bench(folder, label, pos_m, yaw, m):
    x, y, z = pos_m
    box(label + "_Seat", folder, (x, y, z + 0.45), (1.8, 0.55, 0.08), m["tower"], yaw=yaw)
    box(label + "_Back", folder, (x, y, z + 0.8), (1.8, 0.08, 0.55), m["tower"], yaw=yaw, collision=False)
    for side in (-1, 1):
        dx = side * 0.8 * math.cos(math.radians(yaw))
        dy = side * 0.8 * math.sin(math.radians(yaw))
        box("%s_Leg%d" % (label, side), folder, (x + dx, y + dy, z + 0.22), (0.1, 0.1, 0.45), m["tower"],
            yaw=yaw, collision=False)


def _planter(folder, label, pos_m, m, radius=0.55):
    x, y, z = pos_m
    box(label + "_Pot", folder, (x, y, z + 0.3), (radius * 2, radius * 2, 0.6), m["plaza"], mesh=CYLINDER)
    for i in range(5):
        ang = 2 * math.pi * i / 5
        r = radius * 0.5
        box("%s_Leaf%d" % (label, i), folder, (x + r * math.cos(ang), y + r * math.sin(ang), z + 0.75),
            (0.5, 0.5, 0.9), m["foliage"], mesh=SPHERE, collision=False)


def build_lived_in_dressing(m):
    # --- Plaza ring: alternating lamp posts, benches and planters ----------
    f = "Plaza"
    ring_r, n = 34.0, 18
    for i in range(n):
        ang = 2 * math.pi * i / n
        x, y = ring_r * math.cos(ang), ring_r * math.sin(ang)
        kind = i % 3
        if kind == 0:
            _lamp_post(f, "PlazaLamp_%02d" % i, (x, y, 0.1), m)
        elif kind == 1:
            _bench(f, "PlazaBench_%02d" % i, (x, y, 0.1), math.degrees(ang) + 90.0, m)
        else:
            _planter(f, "PlazaPlanter_%02d" % i, (x, y, 0.1), m)

    # --- Market Row: awnings, banners, lamps, planters, crate clutter ------
    f = "MarketRow"
    for side in (-1, 1):
        for i in range(6):
            x = -42.0 - i * 13.0
            y = side * 24.0
            tag = "%s%d" % ("E" if side > 0 else "W", i)
            awning_mat = m["gold"] if i % 2 else m["purple"]
            box("Shop_%s_Awning" % tag, f, (x, y - side * 4.6, 5.1), (8.6, 1.6, 0.1), awning_mat,
                pitch=-side * 18.0, collision=False)
            _lamp_post(f, "Shop_%s_Lamp" % tag, (x + 4.5, y - side * 6.0, 0.05), m)
            _planter(f, "Shop_%s_Planter" % tag, (x - 4.5, y - side * 6.0, 0.05), m)
            for k in range(3):  # a loose stack of market crates by the counter
                box("Shop_%s_Crate%d" % (tag, k), f,
                    (x + 2.0 - k * 0.9, y - side * 4.9, 0.3 + (k % 2) * 0.55),
                    (0.7, 0.7, 0.6), m["crate"], yaw=12.0 * k)
    for i in range(6):  # bunting banners strung across the boulevard
        x = -36.0 - i * 13.0
        box("Banner_%d" % i, f, (x, 0.0, 7.4), (0.3, 48.0, 0.25), m["cyan"] if i % 2 else m["purple"],
            collision=False)

    # --- Skywalk deck: edge railings and a line of lamps --------------------
    f = "Skywalk"
    rise = 10.0
    deck_x0, deck_x1, deck_y0, deck_y1 = -12.0, 12.0, 60.0, 86.0
    for x0, x1, y0, y1 in ((deck_x0, deck_x1, deck_y1, deck_y1),
                           (deck_x0, deck_x0, deck_y0, deck_y1),
                           (deck_x1, deck_x1, deck_y0, deck_y1)):
        length = max(x1 - x0, y1 - y0)
        cx, cy = (x0 + x1) / 2, (y0 + y1) / 2
        along_x = x1 == x0
        size = (0.15, length, 0.15) if along_x else (length, 0.15, 0.15)
        box("Skywalk_DeckRail_%+.0f_%.0f" % (cx, cy), f, (cx, cy, rise + 1.1), size, m["cyan"], collision=False)
    for i in range(5):
        _lamp_post(f, "Skywalk_Lamp_%d" % i, (-9.0 + i * 4.5, 61.0, rise + 0.05), m)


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
    mi.update({
        "rock": make_instance(parent, "MI_Regolith_Rock", (0.42, 0.42, 0.45), roughness=0.95),
        "moon": make_instance(parent, "MI_Regolith_Moon", (0.85, 0.88, 0.95), emissive=2.5),
        "obsidian": make_instance(parent, "MI_Cinder_Obsidian", (0.02, 0.02, 0.025), roughness=0.15),
        "vine": make_instance(parent, "MI_Verdance_Vine", (0.04, 0.14, 0.06), roughness=0.6),
        "leaf": make_instance(parent, "MI_Verdance_Leaf", (0.05, 0.28, 0.10), roughness=0.5),
        "bloom": make_instance(parent, "MI_Verdance_Bloom", (0.35, 1.0, 0.85), emissive=10.0),
        "island": make_instance(parent, "MI_Verdance_Rock", (0.18, 0.13, 0.10), roughness=0.9),
        "pixel": make_instance(parent, "MI_Gridfall_Block", (0.02, 0.02, 0.05), roughness=0.3),
        "steel": make_instance(parent, "MI_Backlot_Steel", (0.22, 0.23, 0.25), roughness=0.35),
        "black": make_instance(parent, "MI_Backlot_Black", (0.015, 0.015, 0.015), roughness=0.5),
        "white": make_instance(parent, "MI_Backlot_White", (0.85, 0.85, 0.85), emissive=0.6, roughness=0.5),
        "bulb": make_instance(parent, "MI_Backlot_Bulb", (1.0, 0.85, 0.55), emissive=14.0),
        "plot": make_instance(parent, "MI_CreatorPlot_Ground", (0.32, 0.28, 0.23), roughness=0.9),
        "bollard": make_instance(parent, "MI_Lamp_Warm", (1.0, 0.82, 0.5), emissive=12.0),
        "foliage": make_instance(parent, "MI_Foliage_Planter", (0.08, 0.32, 0.12), roughness=0.6),
        "crate": make_instance(parent, "MI_MarketRow_Crate", (0.32, 0.22, 0.13), roughness=0.85),
    })
    global TEXT_MAT
    TEXT_MAT = make_text_material()
    realm_mi = {}
    for name, rgb in REALMS:
        realm_mi[name] = make_instance(parent, "MI_Portal_" + name.replace(" ", ""), rgb, emissive=3.0)
    glow_mi = {name: make_instance(parent, "MI_Neon_" + name.replace(" ", ""), rgb, emissive=10.0)
               for name, rgb in REALMS}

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

    # --- Realm: the manifest UNexusZoneRegistry applies at play start -------
    manifest = realm_manifest(MANIFEST_NAME, {
        "realm_id": "Concourse",
        "display_name": "The Concourse",
        "map": eal.load_asset(MAP_PATH),
        "gravity_scale": 1.0,
        "jump_velocity_scale": 1.0,
        "air_control": -1.0,
        "lighting_preset": lighting_presets.ensure("Dusk"),
        "world_mode": unreal.NexusWorldMode.MIXED,
        "max_players_per_zone": 100,
        "max_npcs_per_zone": 200,
        "default_rules": zone_rules(combat=False, building=False),
    })
    info = actors.spawn_actor_from_class(unreal.NexusRealmInfo, unreal.Vector(0, 0, 0))
    info.set_editor_property("manifest", manifest)
    finish(info, "RealmInfo", "Realm")

    # --- Sky and light: dusk, so the neon reads (the Dusk preset) ----------
    manifest.get_editor_property("lighting_preset").apply_to_world(info)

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
        g = Gate(name, ang, radius, realm_mi[name], glow_mi[name])
        g.part((0, 0, 0.15), (6.0, 10.0, 0.3), mi["plaza"])  # step
        sign_z = GATE_BUILDERS[name](g, mi)
        text("Gate_%s_Sign" % g.tag, g.folder, g.world((-0.8, 0, sign_z)), g.yaw + 180.0, name.upper(), rgb,
             size_cm=170.0)
        point_light("Gate_%s_Glow" % g.tag, g.folder, g.world((-3.5, 0, 4.0)), rgb, 250.0, 20.0)
        zone("Zone_Portal_" + g.tag, g.world((0, 0, 5.0)), (1.5, 4.0, 5.0), unreal.NexusZoneKind.PORTAL,
             "Concourse.Gate." + g.tag, realm=name, yaw=g.yaw)
        # Players coming back from this realm spawn in front of its gate,
        # facing the plaza (portal travel tags the URL with the realm left).
        back = g.world((-8.0, 0, 1.2))
        ret = actors.spawn_actor_from_class(unreal.PlayerStart, unreal.Vector(back[0] * M, back[1] * M, back[2] * M),
                                            rot(yaw=g.yaw + 180.0))
        ret.set_editor_property("player_start_tag", name)
        finish(ret, "PlayerStart_From" + g.tag, g.folder)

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
    plot.set_editor_property("material", mi["plot"])
    plot.set_editor_property("persistence_id", "Concourse.CreatorPlot")  # builds survive leaving
    finish(plot, "CreatorPlot_Terrain", f)
    for i, (x0, x1, y0, y1) in enumerate([(px0 - 0.5, px1 + 0.5, py0 - 0.5, py0), (px0 - 0.5, px1 + 0.5, py1, py1 + 0.5),
                                          (px0 - 0.5, px0, py0, py1), (px1, px1 + 0.5, py0, py1)]):
        slab("CreatorPlot_Curb%d" % i, f, x0, x1, y0, y1, 0.3, 0.3, mi["gold"])
    text("Sign_CreatorPlot", f, (px1 + 1.0, (py0 + py1) / 2, 4.0), 0.0, "CREATOR PLOT", (1.0, 0.75, 0.2), size_cm=200.0)
    # The low dusk sun leaves the plot in the shadow of Market Row, so it
    # gets work lights of its own: warm over the corners, cool in the middle.
    cx, cy = (px0 + px1) / 2, (py0 + py1) / 2
    for i, (dx, dy) in enumerate(((-1, -1), (-1, 1), (1, -1), (1, 1))):
        point_light("CreatorPlot_Light%d" % i, f, (cx + dx * 11, cy + dy * 11, 10.0), (1.0, 0.8, 0.55), 160.0, 30.0)
    point_light("CreatorPlot_LightCentre", f, (cx, cy, 14.0), (0.6, 0.85, 1.0), 220.0, 35.0)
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

    # --- Lived-in dressing: lamps, benches, planters, awnings, clutter -----
    build_lived_in_dressing(mi)

    # --- Zones ---------------------------------------------------------------
    zone("Zone_Concourse", (0, 0, 100.0), (G, G, 150.0), unreal.NexusZoneKind.AUTHORED, "Concourse")
    zone("Zone_ArrivalPlaza", (0, 0, 10.0), (32.0, 32.0, 12.0), unreal.NexusZoneKind.AUTHORED, "Concourse.Plaza",
         display_name="Arrival Plaza")

    if not unreal.EditorLoadingAndSavingUtils.save_dirty_packages(True, True):
        raise RuntimeError("saving failed")
    LOG("saved " + MAP_PATH)


build()
