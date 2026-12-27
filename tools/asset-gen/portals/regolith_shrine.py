"""regolith_shrine.py: the Regolith hero portal — an ornate carved-stone
shrine arch, per concourse-planet-scale-and-portal-modelling.md §3/§4.1.
Supersedes the earlier industrial-gantry regolith_portal.py concept; this
is the current reference direction for every future realm's hero portal
(each realm re-themes the same shrine-arch grammar with its own
material/emblem/resource accent).

Built entirely with bpy (headless, no GUI, no DCC paint tool) so the
asset is a script in the repo: re-running it regenerates the mesh,
materials, textures and a concept render deterministically. Dimensions
derive from each other (ring radius -> jamb height/spacing -> threshold
size) so changing one parameter keeps the whole frame self-consistent.

Run:
    pip install --break-system-packages bpy
    python3 generate_textures.py        # bakes the two fixed-pattern tiles
    python3 regolith_shrine.py          # builds, renders, exports

Outputs (next to this script):
    renders/regolith_shrine_concept.png
    exports/RegolithShrine.fbx
    exports/RegolithShrine.glb
"""

import math
import os
import random

import bpy
import bmesh
import mathutils

HERE = os.path.dirname(os.path.abspath(__file__))
TEX_DIR = os.path.join(HERE, "textures")
RENDER_DIR = os.path.join(HERE, "renders")
EXPORT_DIR = os.path.join(HERE, "exports")

rng = random.Random(1234)

# ---------------------------------------------------------------------
# Derived dimensions — ring radius drives everything else (design doc:
# "dimensions should derive from each other ... rather than being
# hand-tuned independently").
# ---------------------------------------------------------------------
RING_RADIUS = 2.4          # the walk-through opening's half-width, metres
JAMB_HEIGHT = RING_RADIUS * 2.3     # straight jamb run before the arch springs
CROSS_SECTION_BASE = RING_RADIUS * 0.22   # stone frame thickness
THRESHOLD_WIDTH = RING_RADIUS * 2.6
THRESHOLD_DEPTH = RING_RADIUS * 1.1
STEP_COUNT = 3
STEP_RISE = 0.12
SIDES = 12  # cross-section polygon (up from an 8-gon, per the "basic
            # and blocky" detail pass)


def clear_scene():
    bpy.ops.wm.read_factory_settings(use_empty=True)


def smoothstep(t):
    t = max(0.0, min(1.0, t))
    return t * t * (3 - 2 * t)


# ---------------------------------------------------------------------
# Swept-frame builder — one continuous frame (jamb -> arch -> jamb),
# not separate pylons/lintel, with a per-ring cross-section scale so a
# flared plinth, flared capital and repeated voussoir necking all come
# from one mechanism instead of extra geometry (the "basic and blocky"
# detail-pass fix).
# ---------------------------------------------------------------------

def arch_path():
    """Centreline of one side of the frame, from the ground up the left
    jamb, around the pointed (equilateral Gothic) arch, and back down
    the right jamb — a single closed-ish sweep path, as a list of
    (position, tangent) pairs."""
    pts = []

    # Left jamb: straight up.
    jamb_x = -RING_RADIUS
    n_jamb = 10
    for i in range(n_jamb + 1):
        t = i / n_jamb
        pts.append(mathutils.Vector((jamb_x, 0.0, t * JAMB_HEIGHT)))

    # Equilateral pointed arch: two circular arcs, each centred on the
    # *opposite* springline point, radius = full span (2*RING_RADIUS),
    # meeting at an apex above the centreline.
    springline_z = JAMB_HEIGHT
    span = 2 * RING_RADIUS
    # Left half of the arch: centre at (+RING_RADIUS, springline_z),
    # sweeping from directly above the left springline point inward to
    # the apex.
    centre = mathutils.Vector((RING_RADIUS, 0.0, springline_z))
    start_angle = math.pi  # pointing at (-RING_RADIUS, springline_z) from centre
    apex_angle = math.pi - math.asin(min(1.0, (RING_RADIUS) / span)) * 0 + (math.pi * 2 / 3)
    # The apex sits where the two arcs of radius `span` from each
    # springline intersect above the centreline.
    apex_height = springline_z + span * math.sin(math.radians(60))
    apex = mathutils.Vector((0.0, 0.0, apex_height))
    n_arc = 16
    ang0 = math.atan2(-RING_RADIUS - 0.0, 0.0)  # unused placeholder
    # Parametrize left arc by angle around `centre` from the jamb-top
    # point to the apex.
    v_start = mathutils.Vector((-RING_RADIUS, 0.0, springline_z)) - centre
    v_end = apex - centre
    a_start = math.atan2(v_start.z, v_start.x)
    a_end = math.atan2(v_end.z, v_end.x)
    for i in range(1, n_arc + 1):
        t = i / n_arc
        a = a_start + (a_end - a_start) * t
        p = centre + mathutils.Vector((math.cos(a), 0.0, math.sin(a))) * span
        pts.append(p)

    # Right half mirrors the left (centre at -RING_RADIUS) from apex
    # back down to the right springline/jamb-top.
    centre2 = mathutils.Vector((-RING_RADIUS, 0.0, springline_z))
    v_start2 = apex - centre2
    v_end2 = mathutils.Vector((RING_RADIUS, 0.0, springline_z)) - centre2
    a_start2 = math.atan2(v_start2.z, v_start2.x)
    a_end2 = math.atan2(v_end2.z, v_end2.x)
    for i in range(1, n_arc + 1):
        t = i / n_arc
        a = a_start2 + (a_end2 - a_start2) * t
        p = centre2 + mathutils.Vector((math.cos(a), 0.0, math.sin(a))) * span
        pts.append(p)

    # Right jamb: straight down.
    for i in range(1, n_jamb + 1):
        t = i / n_jamb
        pts.append(mathutils.Vector((RING_RADIUS, 0.0, JAMB_HEIGHT - t * JAMB_HEIGHT)))

    return pts


def ring_scale_profile(pts):
    """One scale multiplier per ring along the whole path: a flared
    plinth near the ground, a flared capital near each springline (both
    via a clamped-cubic smoothstep so the flare blends rather than
    kinks), plus a repeated narrow voussoir-joint necking along the
    whole arc (a cosine lobe raised to a high power so it reads as
    individual carved stone blocks rather than a smooth sine wave)."""
    total = len(pts)
    path_len = 0.0
    cum = [0.0]
    for i in range(1, total):
        path_len += (pts[i] - pts[i - 1]).length
        cum.append(path_len)

    scales = []
    for i, p in enumerate(pts):
        s = 1.0
        # Plinth flare: bottom ~12% of jamb height.
        if p.z < JAMB_HEIGHT * 0.18:
            t = 1.0 - (p.z / (JAMB_HEIGHT * 0.18))
            s *= 1.0 + 0.9 * smoothstep(t)
        # Capital flare: near the springline (top of the straight jamb).
        dz_spring = abs(p.z - JAMB_HEIGHT)
        band = JAMB_HEIGHT * 0.12
        if dz_spring < band and p.z <= JAMB_HEIGHT + 0.001:
            t = 1.0 - (dz_spring / band)
            s *= 1.0 + 0.7 * smoothstep(t)
        # Voussoir necking: a cosine lobe along the whole path length,
        # raised to a high power to narrow it into crisp localized dips.
        joint_period = path_len / 14.0
        lobe = (math.cos(2 * math.pi * cum[i] / joint_period) + 1.0) / 2.0
        necking = 1.0 - 0.14 * (lobe ** 10)
        s *= necking
        scales.append(s)
    return scales


def build_swept_frame(name, pts, ring_scales, radius):
    """Sweeps an SIDES-gon cross section of `radius` (before per-ring
    scaling) along `pts`, producing one continuous watertight tube."""
    bm = bmesh.new()
    rings = []
    up_hint = mathutils.Vector((0, 0, 1))

    for i, p in enumerate(pts):
        if i == 0:
            tangent = (pts[1] - pts[0]).normalized()
        elif i == len(pts) - 1:
            tangent = (pts[-1] - pts[-2]).normalized()
        else:
            tangent = (pts[i + 1] - pts[i - 1]).normalized()
        if abs(tangent.dot(up_hint)) > 0.999:
            ref = mathutils.Vector((1, 0, 0))
        else:
            ref = up_hint
        side = tangent.cross(ref).normalized()
        up = side.cross(tangent).normalized()

        r = radius * ring_scales[i]
        verts = []
        for k in range(SIDES):
            ang = 2 * math.pi * k / SIDES
            offset = side * math.cos(ang) * r + up * math.sin(ang) * r
            v = bm.verts.new(p + offset)
            verts.append(v)
        rings.append(verts)

    for i in range(len(rings) - 1):
        a = rings[i]
        b = rings[i + 1]
        for k in range(SIDES):
            k2 = (k + 1) % SIDES
            bm.faces.new((a[k], a[k2], b[k2], b[k]))

    # Cap the two open ends (jamb bottoms) so the mesh is watertight.
    bm.faces.new(reversed(rings[0]))
    bm.faces.new(rings[-1])

    bm.normal_update()
    mesh = bpy.data.meshes.new(name)
    bm.to_mesh(mesh)
    bm.free()
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(obj)
    bevel = obj.modifiers.new("Bevel", "BEVEL")
    bevel.width = 0.015
    bevel.segments = 2
    return obj


# ---------------------------------------------------------------------
# Threshold, lantern cages, medallion + gear ring, crystal clusters,
# portal surface + vista.
# ---------------------------------------------------------------------

def build_threshold():
    objs = []
    for i in range(STEP_COUNT):
        w = THRESHOLD_WIDTH - i * 0.5
        d = THRESHOLD_DEPTH - i * 0.3
        h = STEP_RISE
        bpy.ops.mesh.primitive_cube_add(size=1.0, location=(0, 0, h / 2 + i * h))
        obj = bpy.context.active_object
        obj.scale = (w / 2, d / 2, h / 2)
        obj.name = f"Threshold_Step{i}"
        objs.append(obj)
    return objs


def build_lantern(location, name):
    """An open lattice cage — thin corner posts + thin cap/base plates,
    explicitly not a solid box — around an emissive 'glass' core, so the
    glow is visible through the real gaps (the earlier bug: a solid
    cage fully hides an emissive core inside it)."""
    group = []
    r = 0.09
    h = 0.22
    n_posts = 6
    base = mathutils.Vector(location)

    for k in range(n_posts):
        ang = 2 * math.pi * k / n_posts
        px = base.x + r * math.cos(ang)
        py = base.y + r * math.sin(ang)
        bpy.ops.mesh.primitive_cylinder_add(
            radius=0.008, depth=h, location=(px, py, base.z)
        )
        post = bpy.context.active_object
        post.name = f"{name}_Post{k}"
        group.append(post)

    for z, tag in ((base.z - h / 2, "Base"), (base.z + h / 2, "Cap")):
        bpy.ops.mesh.primitive_cylinder_add(
            radius=r * 1.08, depth=0.018, location=(base.x, base.y, z)
        )
        plate = bpy.context.active_object
        plate.name = f"{name}_{tag}"
        group.append(plate)

    bpy.ops.mesh.primitive_uv_sphere_add(
        radius=r * 0.62, location=(base.x, base.y, base.z), segments=10, ring_count=8
    )
    glass = bpy.context.active_object
    glass.name = f"{name}_Glass"
    group.append(glass)

    # A thin hanging rod up to the lintel.
    bpy.ops.mesh.primitive_cylinder_add(
        radius=0.012, depth=0.3, location=(base.x, base.y, base.z + h / 2 + 0.15)
    )
    rod = bpy.context.active_object
    rod.name = f"{name}_Rod"
    group.append(rod)

    return group, glass


def build_gear_ring(radius, z, teeth=18, name="GearRing"):
    """Flat triangular wedge prisms at evenly-spaced angles around a
    disc, built directly from bmesh verts (not a rotated-cone
    approximation, which pointed the wrong way)."""
    bm = bmesh.new()
    thickness = 0.03
    inner = radius * 0.86
    outer = radius * 1.1
    tooth_half_angle = (2 * math.pi / teeth) * 0.28
    for t in range(teeth):
        centre_ang = 2 * math.pi * t / teeth
        a0 = centre_ang - tooth_half_angle
        a1 = centre_ang + tooth_half_angle
        p_in0 = mathutils.Vector((inner * math.cos(a0), inner * math.sin(a0), 0))
        p_in1 = mathutils.Vector((inner * math.cos(a1), inner * math.sin(a1), 0))
        p_tip = mathutils.Vector((outer * math.cos(centre_ang), outer * math.sin(centre_ang), 0))
        verts_bottom = [bm.verts.new(p + mathutils.Vector((0, 0, -thickness / 2)))
                        for p in (p_in0, p_in1, p_tip)]
        verts_top = [bm.verts.new(p + mathutils.Vector((0, 0, thickness / 2)))
                     for p in (p_in0, p_in1, p_tip)]
        bm.faces.new(verts_bottom)
        bm.faces.new(reversed(verts_top))
        for i in range(3):
            j = (i + 1) % 3
            bm.faces.new((verts_bottom[i], verts_bottom[j], verts_top[j], verts_top[i]))
    bm.normal_update()
    mesh = bpy.data.meshes.new(name)
    bm.to_mesh(mesh)
    bm.free()
    obj = bpy.data.objects.new(name, mesh)
    obj.location = (0, 0, z)
    bpy.context.collection.objects.link(obj)
    return obj


def build_medallion(z):
    bpy.ops.mesh.primitive_cylinder_add(radius=0.42, depth=0.06, location=(0, 0, z))
    disc = bpy.context.active_object
    disc.name = "Medallion_Disc"

    gear = build_gear_ring(0.42, z, teeth=20, name="Medallion_GearRing")

    # Crossed pickaxes: two elongated prisms at +/-45 degrees.
    picks = []
    for sign in (1, -1):
        bpy.ops.mesh.primitive_cube_add(size=1.0, location=(0, 0, z + 0.04))
        shaft = bpy.context.active_object
        shaft.scale = (0.03, 0.34, 0.03)
        shaft.rotation_euler = (0, 0, sign * math.radians(45))
        shaft.name = f"Pick_Shaft_{sign}"
        picks.append(shaft)
        for end in (-1, 1):
            bpy.ops.mesh.primitive_cone_add(
                radius1=0.045, radius2=0.01, depth=0.14,
                location=(0, 0, z + 0.04),
            )
            head = bpy.context.active_object
            head.rotation_euler = (math.radians(90), 0, sign * math.radians(45))
            along = mathutils.Vector((math.cos(sign * math.radians(45) + math.radians(90)),
                                       math.sin(sign * math.radians(45) + math.radians(90)), 0))
            head.location = (along.x * end * 0.37, along.y * end * 0.37, z + 0.04)
            head.name = f"Pick_Head_{sign}_{end}"
            picks.append(head)
    return [disc] + gear_list(gear) + picks


def gear_list(obj):
    return [obj]


def build_crystal_cluster(location, name, scale=1.0):
    """A jittered icosphere 'rock host' with a mix of a couple large
    hero shards plus several small ones, each cone's rim vertices
    jittered independently in radius for an irregular cut-gem facet
    look, anchored into the host so they read as embedded rather than
    floating."""
    objs = []
    bpy.ops.mesh.primitive_ico_sphere_add(
        subdivisions=2, radius=0.16 * scale, location=location
    )
    host = bpy.context.active_object
    host.name = f"{name}_Host"
    bm = bmesh.new()
    bm.from_mesh(host.data)
    for v in bm.verts:
        jitter = mathutils.Vector((rng.uniform(-1, 1), rng.uniform(-1, 1), rng.uniform(-1, 1)))
        v.co += jitter.normalized() * rng.uniform(0.0, 0.025) * scale
    bm.to_mesh(host.data)
    bm.free()
    objs.append(host)

    shard_specs = [
        (0.10, 0.34, 2),  # two hero shards
        (0.045, 0.16, 5),
    ]
    base = mathutils.Vector(location)
    for radius1, depth, count in shard_specs:
        for i in range(count):
            ang = rng.uniform(0, 2 * math.pi)
            tilt = rng.uniform(0.15, 0.55)
            dirv = mathutils.Vector((math.cos(ang) * tilt, math.sin(ang) * tilt, 1.0)).normalized()
            pos = base + dirv * 0.08 * scale
            bpy.ops.mesh.primitive_cone_add(
                radius1=radius1 * scale, radius2=0.0, depth=depth * scale,
                vertices=6, location=pos,
            )
            shard = bpy.context.active_object
            rot_to_dir = dirv.to_track_quat("Z", "Y")
            shard.rotation_euler = rot_to_dir.to_euler()
            bm2 = bmesh.new()
            bm2.from_mesh(shard.data)
            bm2.verts.ensure_lookup_table()
            for v in bm2.verts:
                if abs(v.co.z) < depth * scale * 0.4:  # the rim ring, not apex/base
                    r_jitter = rng.uniform(0.75, 1.25)
                    v.co.x *= r_jitter
                    v.co.y *= r_jitter
            bm2.to_mesh(shard.data)
            bm2.free()
            shard.name = f"{name}_Shard{i}_{radius1:.2f}"
            objs.append(shard)
    return objs


def build_portal_surface_and_vista():
    """A mostly-transparent, Fresnel-rimmed alpha-blend plane (bright at
    the rim, transparent toward the centre) with a small low-poly
    'vista' placed a short distance behind it, never walked to. The
    fill plane uses a deep, flare-safe inset so it clears the worst-case
    jamb/capital flare (the earlier seam/poke-through bug) rather than
    tracking the frame's per-ring scale point by point."""
    inset = CROSS_SECTION_BASE * 2.2  # flare-safe, generous inset
    w = (RING_RADIUS - inset) * 2
    h = JAMB_HEIGHT * 0.92
    bpy.ops.mesh.primitive_plane_add(size=1.0, location=(0, 0.02, h / 2 + 0.05))
    surface = bpy.context.active_object
    surface.scale = (w / 2, h / 2, 1)
    surface.rotation_euler = (math.radians(90), 0, 0)
    surface.name = "PortalSurface"

    vista_objs = []
    rng2 = random.Random(99)
    for i in range(5):
        tx = rng2.uniform(-w * 0.35, w * 0.35)
        th = rng2.uniform(h * 0.25, h * 0.75)
        bpy.ops.mesh.primitive_cube_add(size=1.0, location=(tx, 0.6, th / 2))
        tower = bpy.context.active_object
        tower.scale = (rng2.uniform(0.08, 0.16), 0.05, th / 2)
        tower.name = f"Vista_Tower{i}"
        vista_objs.append(tower)
    bpy.ops.mesh.primitive_cube_add(size=1.0, location=(0, 0.6, h * 0.22))
    bridge = bpy.context.active_object
    bridge.scale = (w * 0.4, 0.03, 0.015)
    bridge.name = "Vista_Bridge"
    vista_objs.append(bridge)

    return surface, vista_objs


# ---------------------------------------------------------------------
# Materials
# ---------------------------------------------------------------------

def load_image(path):
    return bpy.data.images.load(path)


def new_material(name):
    mat = bpy.data.materials.new(name)
    mat.use_nodes = True
    nt = mat.node_tree
    for n in list(nt.nodes):
        nt.nodes.remove(n)
    return mat, nt


def add_pointiness_grime(nt, base_color_socket, bsdf):
    """Pointiness-driven crevice grime: ShaderNodeNewGeometry's
    Pointiness output, remapped/clamped, blended into the base colour,
    plus an independent high-frequency roughness-variation noise — added
    so specular response breaks up instead of reading as uniform
    plastic."""
    geo = nt.nodes.new("ShaderNodeNewGeometry")
    ramp = nt.nodes.new("ShaderNodeValToRGB")
    ramp.color_ramp.elements[0].position = 0.4
    ramp.color_ramp.elements[1].position = 0.75
    nt.links.new(geo.outputs["Pointiness"], ramp.inputs["Fac"])

    grime_color = nt.nodes.new("ShaderNodeRGB")
    grime_color.outputs[0].default_value = (0.05, 0.045, 0.04, 1.0)

    mix = nt.nodes.new("ShaderNodeMixRGB")
    mix.inputs["Color1"].default_value = (1, 1, 1, 1)
    nt.links.new(ramp.outputs["Color"], mix.inputs["Fac"])
    nt.links.new(grime_color.outputs[0], mix.inputs["Color2"])
    if base_color_socket is not None:
        nt.links.new(base_color_socket, mix.inputs["Color1"])
    nt.links.new(mix.outputs["Color"], bsdf.inputs["Base Color"])

    rough_noise = nt.nodes.new("ShaderNodeTexNoise")
    rough_noise.inputs["Scale"].default_value = 60.0
    map_rough = nt.nodes.new("ShaderNodeMapRange")
    map_rough.inputs["To Min"].default_value = 0.35
    map_rough.inputs["To Max"].default_value = 0.75
    nt.links.new(rough_noise.outputs["Fac"], map_rough.inputs["Value"])
    nt.links.new(map_rough.outputs["Result"], bsdf.inputs["Roughness"])


def build_stone_material():
    mat, nt = new_material("M_ShrineStone")
    out = nt.nodes.new("ShaderNodeOutputMaterial")
    bsdf = nt.nodes.new("ShaderNodeBsdfPrincipled")

    noise = nt.nodes.new("ShaderNodeTexNoise")
    noise.inputs["Scale"].default_value = 8.0
    noise.inputs["Detail"].default_value = 6.0
    ramp = nt.nodes.new("ShaderNodeValToRGB")
    ramp.color_ramp.elements[0].color = (0.33, 0.30, 0.27, 1)
    ramp.color_ramp.elements[1].color = (0.52, 0.47, 0.42, 1)
    nt.links.new(noise.outputs["Fac"], ramp.inputs["Fac"])

    bump = nt.nodes.new("ShaderNodeBump")
    bump.inputs["Strength"].default_value = 0.35
    nt.links.new(noise.outputs["Fac"], bump.inputs["Height"])
    nt.links.new(bump.outputs["Normal"], bsdf.inputs["Normal"])

    add_pointiness_grime(nt, ramp.outputs["Color"], bsdf)
    nt.links.new(bsdf.outputs["BSDF"], out.inputs["Surface"])
    return mat


def build_crystal_material():
    mat, nt = new_material("M_Helium3Crystal")
    out = nt.nodes.new("ShaderNodeOutputMaterial")
    bsdf = nt.nodes.new("ShaderNodeBsdfPrincipled")
    bsdf.inputs["Roughness"].default_value = 0.08
    bsdf.inputs["Base Color"].default_value = (0.05, 0.25, 0.26, 1)

    voronoi = nt.nodes.new("ShaderNodeTexVoronoi")
    voronoi.inputs["Scale"].default_value = 18.0
    bump = nt.nodes.new("ShaderNodeBump")
    bump.inputs["Strength"].default_value = 0.6
    nt.links.new(voronoi.outputs["Distance"], bump.inputs["Height"])
    nt.links.new(bump.outputs["Normal"], bsdf.inputs["Normal"])

    fresnel = nt.nodes.new("ShaderNodeFresnel")
    fresnel.inputs["IOR"].default_value = 1.6
    emit_color = nt.nodes.new("ShaderNodeRGB")
    emit_color.outputs[0].default_value = (0.25, 1.0, 0.95, 1.0)
    emission = nt.nodes.new("ShaderNodeEmission")
    emission.inputs["Strength"].default_value = 4.0
    nt.links.new(emit_color.outputs[0], emission.inputs["Color"])

    mix_shader = nt.nodes.new("ShaderNodeMixShader")
    nt.links.new(fresnel.outputs["Fac"], mix_shader.inputs["Fac"])
    nt.links.new(bsdf.outputs["BSDF"], mix_shader.inputs[1])
    nt.links.new(emission.outputs["Emission"], mix_shader.inputs[2])
    nt.links.new(mix_shader.outputs["Shader"], out.inputs["Surface"])
    return mat


def build_metal_material(base_color, name="M_ShrineMetal"):
    mat, nt = new_material(name)
    out = nt.nodes.new("ShaderNodeOutputMaterial")
    bsdf = nt.nodes.new("ShaderNodeBsdfPrincipled")
    bsdf.inputs["Metallic"].default_value = 1.0
    bsdf.inputs["Roughness"].default_value = 0.35
    color_node = nt.nodes.new("ShaderNodeRGB")
    color_node.outputs[0].default_value = base_color
    add_pointiness_grime(nt, color_node.outputs[0], bsdf)
    nt.links.new(bsdf.outputs["BSDF"], out.inputs["Surface"])
    return mat


def build_lantern_glass_material():
    mat, nt = new_material("M_LanternGlass")
    out = nt.nodes.new("ShaderNodeOutputMaterial")
    emission = nt.nodes.new("ShaderNodeEmission")
    emission.inputs["Color"].default_value = (1.0, 0.76, 0.45, 1.0)
    emission.inputs["Strength"].default_value = 18.0
    nt.links.new(emission.outputs["Emission"], out.inputs["Surface"])
    return mat


def build_baked_tile_material(name, image_path, thin_plaque=False):
    """Mapped via Generated/Object coordinates (not UV-unwrapped). For a
    thin flat plaque (near-zero extent on one axis), the Mapping node's
    rotation must swap out the barely-varying axis, or the sampled UV
    collapses the whole texture into one near-constant strip — the
    earlier 'carved-rune panel rendered as a flat slab' bug."""
    mat, nt = new_material(name)
    out = nt.nodes.new("ShaderNodeOutputMaterial")
    bsdf = nt.nodes.new("ShaderNodeBsdfPrincipled")
    bsdf.inputs["Roughness"].default_value = 0.55

    tex_coord = nt.nodes.new("ShaderNodeTexCoord")
    mapping = nt.nodes.new("ShaderNodeMapping")
    if thin_plaque:
        mapping.inputs["Rotation"].default_value = (math.radians(90), 0, 0)
    mapping.inputs["Scale"].default_value = (2.0, 2.0, 2.0)
    nt.links.new(tex_coord.outputs["Generated"], mapping.inputs["Vector"])

    img_node = nt.nodes.new("ShaderNodeTexImage")
    img_node.image = load_image(image_path)
    nt.links.new(mapping.outputs["Vector"], img_node.inputs["Vector"])
    nt.links.new(img_node.outputs["Color"], bsdf.inputs["Base Color"])

    add_pointiness_grime(nt, img_node.outputs["Color"], bsdf)
    nt.links.new(bsdf.outputs["BSDF"], out.inputs["Surface"])
    return mat


def build_portal_surface_material():
    mat, nt = new_material("M_PortalEnergyFilm")
    mat.blend_method = "BLEND"
    out = nt.nodes.new("ShaderNodeOutputMaterial")
    fresnel = nt.nodes.new("ShaderNodeFresnel")
    fresnel.inputs["IOR"].default_value = 1.2
    color = nt.nodes.new("ShaderNodeRGB")
    color.outputs[0].default_value = (0.3, 0.95, 0.9, 1.0)
    emission = nt.nodes.new("ShaderNodeEmission")
    emission.inputs["Strength"].default_value = 3.0
    nt.links.new(color.outputs[0], emission.inputs["Color"])
    transparent = nt.nodes.new("ShaderNodeBsdfTransparent")
    mix = nt.nodes.new("ShaderNodeMixShader")
    nt.links.new(fresnel.outputs["Fac"], mix.inputs["Fac"])
    nt.links.new(transparent.outputs["BSDF"], mix.inputs[1])
    nt.links.new(emission.outputs["Emission"], mix.inputs[2])
    nt.links.new(mix.outputs["Shader"], out.inputs["Surface"])
    return mat


def build_vista_material():
    mat, nt = new_material("M_VistaSilhouette")
    out = nt.nodes.new("ShaderNodeOutputMaterial")
    emission = nt.nodes.new("ShaderNodeEmission")
    emission.inputs["Color"].default_value = (0.08, 0.5, 0.55, 1.0)
    emission.inputs["Strength"].default_value = 1.4
    nt.links.new(emission.outputs["Emission"], out.inputs["Surface"])
    return mat


# ---------------------------------------------------------------------
# World background: procedural starfield (thresholded Voronoi) + a
# banded planet disc (dot-product angular mask, noise-banded) — airless
# vacuum-realm backdrop, replacing a flat background colour.
# ---------------------------------------------------------------------

def build_world():
    world = bpy.data.worlds.new("World_Regolith")
    bpy.context.scene.world = world
    world.use_nodes = True
    nt = world.node_tree
    for n in list(nt.nodes):
        nt.nodes.remove(n)

    out = nt.nodes.new("ShaderNodeOutputWorld")
    coord = nt.nodes.new("ShaderNodeTexCoord")

    # Starfield: sparse point-like stars via a thresholded Voronoi F1
    # distance (small near each cell's feature point, large elsewhere),
    # not a dense cellular wash — a low Scale keeps cells large (few,
    # widely-spaced points) and a tight ramp keeps each point tiny.
    voronoi = nt.nodes.new("ShaderNodeTexVoronoi")
    voronoi.inputs["Scale"].default_value = 22.0
    voronoi.feature = "F1"
    star_ramp = nt.nodes.new("ShaderNodeValToRGB")
    star_ramp.color_ramp.elements[0].position = 0.0
    star_ramp.color_ramp.elements[0].color = (1, 1, 1, 1)
    star_ramp.color_ramp.elements[1].position = 0.04
    star_ramp.color_ramp.elements[1].color = (0, 0, 0, 1)
    nt.links.new(coord.outputs["Generated"], voronoi.inputs["Vector"])
    nt.links.new(voronoi.outputs["Distance"], star_ramp.inputs["Fac"])

    # Banded planet disc: angular mask via a dot-product-like separation
    # on the Generated vector's Z, noise-banded, occupying a sky region
    # the stars are then masked out of (a Mix, not an Add, so the two
    # layers don't wash into each other).
    separate = nt.nodes.new("ShaderNodeSeparateXYZ")
    nt.links.new(coord.outputs["Generated"], separate.inputs["Vector"])
    planet_mask = nt.nodes.new("ShaderNodeValToRGB")
    planet_mask.color_ramp.elements[0].position = 0.56
    planet_mask.color_ramp.elements[0].color = (0, 0, 0, 1)
    planet_mask.color_ramp.elements[1].position = 0.60
    planet_mask.color_ramp.elements[1].color = (1, 1, 1, 1)
    nt.links.new(separate.outputs["Z"], planet_mask.inputs["Fac"])

    planet_band = nt.nodes.new("ShaderNodeTexNoise")
    planet_band.inputs["Scale"].default_value = 6.0
    planet_band.inputs["Detail"].default_value = 3.0
    planet_ramp = nt.nodes.new("ShaderNodeValToRGB")
    planet_ramp.color_ramp.elements[0].position = 0.35
    planet_ramp.color_ramp.elements[0].color = (0.42, 0.3, 0.2, 1)
    planet_ramp.color_ramp.elements[1].position = 0.65
    planet_ramp.color_ramp.elements[1].color = (0.62, 0.48, 0.33, 1)
    nt.links.new(planet_band.outputs["Fac"], planet_ramp.inputs["Fac"])

    combine = nt.nodes.new("ShaderNodeMixRGB")
    nt.links.new(planet_mask.outputs["Color"], combine.inputs["Fac"])
    nt.links.new(star_ramp.outputs["Color"], combine.inputs["Color1"])
    nt.links.new(planet_ramp.outputs["Color"], combine.inputs["Color2"])

    bg = nt.nodes.new("ShaderNodeBackground")
    bg.inputs["Strength"].default_value = 1.0
    nt.links.new(combine.outputs["Color"], bg.inputs["Color"])
    nt.links.new(bg.outputs["Background"], out.inputs["Surface"])


# ---------------------------------------------------------------------
# Compositor: Glare (Fog Glow) bloom. Current bpy (5.3.1): node tree is
# scene.compositing_node_group (not scene.node_tree), terminated with a
# NodeGroupOutput after adding an "Image" output socket via the
# interface, not a (removed) CompositorNodeComposite node. Glare's
# type/quality/threshold are input-socket menus, not properties.
# ---------------------------------------------------------------------

def build_compositor():
    scene = bpy.context.scene
    scene.use_nodes = True
    ng = bpy.data.node_groups.new("Compositing", "CompositorNodeTree")
    scene.compositing_node_group = ng
    for n in list(ng.nodes):
        ng.nodes.remove(n)

    ng.interface.new_socket("Image", in_out="INPUT", socket_type="NodeSocketColor")
    ng.interface.new_socket("Image", in_out="OUTPUT", socket_type="NodeSocketColor")

    group_in = ng.nodes.new("NodeGroupInput")
    group_out = ng.nodes.new("NodeGroupOutput")

    render_layers = ng.nodes.new("CompositorNodeRLayers")

    glare = ng.nodes.new("CompositorNodeGlare")
    glare.inputs["Type"].default_value = "Fog Glow"
    glare.inputs["Quality"].default_value = "High"
    glare.inputs["Threshold"].default_value = 1.0

    ng.links.new(render_layers.outputs["Image"], glare.inputs["Image"])
    ng.links.new(glare.outputs["Image"], group_out.inputs["Image"])
    _ = group_in  # the group's own Image input socket is unused here;
    # Render Layers feeds the graph directly, same as a normal comp tree.


# ---------------------------------------------------------------------
# Assembly
# ---------------------------------------------------------------------

def assemble():
    clear_scene()
    scene = bpy.context.scene
    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    scene.cycles.samples = 96
    scene.cycles.use_denoising = True
    scene.render.resolution_x = 960
    scene.render.resolution_y = 720
    scene.render.film_transparent = False

    pts = arch_path()
    scales = ring_scale_profile(pts)
    frame = build_swept_frame("ShrineFrame", pts, scales, CROSS_SECTION_BASE)

    stone_mat = build_stone_material()
    frame.data.materials.append(stone_mat)

    threshold_objs = build_threshold()
    hazard_mat = build_baked_tile_material(
        "M_HazardTrim", os.path.join(TEX_DIR, "hazard_stripe.png"), thin_plaque=True
    )
    threshold_objs[0].data.materials.append(hazard_mat)
    for o in threshold_objs[1:]:
        o.data.materials.append(stone_mat)

    springline_z = JAMB_HEIGHT
    apex_height = springline_z + 2 * RING_RADIUS * math.sin(math.radians(60))

    medallion_parts = build_medallion(apex_height - 0.1)
    bronze_mat = build_metal_material((0.42, 0.28, 0.12, 1.0), "M_MedallionBronze")
    for o in medallion_parts:
        o.data.materials.append(bronze_mat)

    crystal_mat = build_crystal_material()
    for side in (-1, 1):
        cluster = build_crystal_cluster(
            (side * (RING_RADIUS + CROSS_SECTION_BASE * 2.0), 0.0, 0.18),
            f"Crystal_{side}",
            scale=1.1,
        )
        for o in cluster:
            o.data.materials.append(crystal_mat)

    rivet_mat = build_baked_tile_material(
        "M_LanternHull", os.path.join(TEX_DIR, "riveted_hull.png"), thin_plaque=False
    )
    glass_mat = build_lantern_glass_material()
    for side in (-1, 1):
        lantern_objs, glass_obj = build_lantern(
            (side * (RING_RADIUS + CROSS_SECTION_BASE * 1.4), 0.0, JAMB_HEIGHT * 0.65),
            f"Lantern_{side}",
        )
        for o in lantern_objs:
            if o is glass_obj:
                o.data.materials.append(glass_mat)
            else:
                o.data.materials.append(rivet_mat)

    portal_mat = build_portal_surface_material()
    vista_mat = build_vista_material()
    surface, vista_objs = build_portal_surface_and_vista()
    surface.data.materials.append(portal_mat)
    for o in vista_objs:
        o.data.materials.append(vista_mat)

    build_world()
    build_compositor()

    # Camera, framed on the frame's full height with a touch of DoF.
    cam_data = bpy.data.cameras.new("ShrineCam")
    cam_data.lens = 22
    cam_data.dof.use_dof = True
    cam_data.dof.aperture_fstop = 2.8
    cam_obj = bpy.data.objects.new("ShrineCam", cam_data)
    cam_obj.location = (0.0, -(RING_RADIUS * 6.2), apex_height * 0.5)
    cam_obj.rotation_euler = (math.radians(90), 0, 0)
    cam_data.dof.focus_distance = (mathutils.Vector(cam_obj.location) -
                                   mathutils.Vector((0, 0, JAMB_HEIGHT * 0.5))).length
    bpy.context.collection.objects.link(cam_obj)
    scene.camera = cam_obj

    sun_data = bpy.data.lights.new("KeySun", "SUN")
    sun_data.energy = 1.4
    sun_data.angle = math.radians(2.0)
    sun_obj = bpy.data.objects.new("KeySun", sun_data)
    sun_obj.rotation_euler = (math.radians(55), 0, math.radians(35))
    bpy.context.collection.objects.link(sun_obj)

    fill_data = bpy.data.lights.new("FillPoint", "POINT")
    fill_data.energy = 80.0
    fill_data.color = (0.5, 0.75, 1.0)
    fill_obj = bpy.data.objects.new("FillPoint", fill_data)
    fill_obj.location = (-2.0, -3.0, JAMB_HEIGHT * 0.6)
    bpy.context.collection.objects.link(fill_obj)


def render(path):
    scene = bpy.context.scene
    scene.render.filepath = path
    scene.render.image_settings.file_format = "PNG"
    bpy.ops.render.render(write_still=True)
    print("rendered", path)


def export(fbx_path, glb_path):
    bpy.ops.object.select_all(action="SELECT")
    bpy.ops.export_scene.fbx(filepath=fbx_path, use_selection=True)
    print("exported", fbx_path)
    try:
        bpy.ops.export_scene.gltf(filepath=glb_path, export_format="GLB", use_selection=True)
        print("exported", glb_path)
    except Exception as exc:  # glTF add-on may not be enabled in a bare bpy wheel
        print("glTF export skipped:", exc)


if __name__ == "__main__":
    os.makedirs(RENDER_DIR, exist_ok=True)
    os.makedirs(EXPORT_DIR, exist_ok=True)
    assemble()
    render(os.path.join(RENDER_DIR, "regolith_shrine_concept.png"))
    export(
        os.path.join(EXPORT_DIR, "RegolithShrine.fbx"),
        os.path.join(EXPORT_DIR, "RegolithShrine.glb"),
    )
