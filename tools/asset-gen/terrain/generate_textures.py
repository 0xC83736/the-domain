"""generate_textures.py: bakes the tileable terrain textures Cinderreach's
`BiomeMaterialRule` names as material slots
(`cinderreach-terrain-texture-generation.md` §5/§6) — obsidian at caldera
floors, fine ash on the mid slopes, scorched/cooled volcanic rock, and loose
scree for the slope override. Same track as
`tools/asset-gen/portals/generate_textures.py`: a plain numpy/PIL script,
no DCC paint tool, no downloaded texture, mapped via Generated/Object
(triplanar) coordinates in the eventual master terrain material — so these
only need to tile cleanly, not match any one mesh's UVs.

`scorched_rock` and `cooled_crust` (two of `BiomeMaterialRule::cinderreach`'s
four height bands) deliberately share one baked tile, `volcanic_rock.png`:
the same cracked-basalt pattern reads as either slot depending on how the
master material tints/darkens it per height band — "the same graph,
different textures/thresholds" (§7), applied one level down to the textures
themselves rather than inventing a fourth near-identical rock bake.

Every pattern here is built to tile exactly at the image edge: periodic
noise uses frequencies that are whole multiples of one cycle per image, and
every scattered feature (voronoi cells, speckle, fissure lines) is
evaluated against 9 periodic copies of its scatter points so a feature
near one edge wraps correctly into the opposite edge instead of being cut
off — unlike `portals/generate_textures.py`'s grime blotches and rivets,
which were placed without that wraparound and so aren't actually seamless
at a tile boundary (harmless there, since the portal's hero mesh doesn't
repeat a tile across a large open ground plane the way terrain does).

Run: python3 generate_textures.py
Writes PNGs next to this script, under textures/.
"""

import os

import numpy as np
from PIL import Image

OUT_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "textures")
SIZE = 512


def save(name, rgb_u8):
    Image.fromarray(rgb_u8, mode="RGB").save(os.path.join(OUT_DIR, name))
    print("wrote", name)


def _grid():
    ys, xs = np.mgrid[0:SIZE, 0:SIZE].astype(np.float32)
    return xs, ys


def _periodic_sine_fbm(xs, ys, seed, octaves, base_cycles):
    """Sum of sine-wave octaves whose frequencies are whole numbers of
    cycles per image edge, so the result tiles exactly regardless of
    phase — the sine equivalent of `nexus_world::noise::fbm`'s doubling
    octaves, but periodic by construction instead of by a hash lattice."""
    rng = np.random.default_rng(seed)
    out = np.zeros_like(xs)
    amp = 1.0
    total = 0.0
    for o in range(octaves):
        kx = base_cycles * (2**o)
        ky = base_cycles * (2**o)
        phase_x = rng.uniform(0, 2 * np.pi)
        phase_y = rng.uniform(0, 2 * np.pi)
        out += amp * np.sin(2 * np.pi * kx * xs / SIZE + phase_x) * np.sin(
            2 * np.pi * ky * ys / SIZE + phase_y
        )
        total += amp
        amp *= 0.5
    return out / total


def _toroidal_voronoi(xs, ys, n_cells, seed, jitter=0.85):
    """Distance (and nearest-cell id) to the closest of `n_cells` points
    scattered on a jittered grid, with each point's 8 periodic neighbour
    copies also considered — so cells crossing the tile edge are whole,
    not cut off. Returns (dist_to_nearest, dist_to_second_nearest, cell_id)."""
    rng = np.random.default_rng(seed)
    cols = int(np.ceil(np.sqrt(n_cells)))
    cell = SIZE / cols
    pts = []
    for cy in range(cols):
        for cx in range(cols):
            jx = (rng.uniform(-jitter, jitter) + 0.5) * cell
            jy = (rng.uniform(-jitter, jitter) + 0.5) * cell
            pts.append((cx * cell + jx, cy * cell + jy))
    pts = np.array(pts, dtype=np.float32)

    best = np.full(xs.shape, np.inf, dtype=np.float32)
    second = np.full(xs.shape, np.inf, dtype=np.float32)
    best_id = np.zeros(xs.shape, dtype=np.int32)
    for i, (px, py) in enumerate(pts):
        for ox in (-SIZE, 0, SIZE):
            for oy in (-SIZE, 0, SIZE):
                d = np.sqrt((xs - (px + ox)) ** 2 + (ys - (py + oy)) ** 2)
                closer = d < best
                second = np.where(closer, best, np.minimum(second, d))
                best_id = np.where(closer, i, best_id)
                best = np.minimum(best, d)
    return best, second, best_id


def obsidian_flat_tile():
    """Glossy near-black volcanic glass: angular conchoidal-fracture
    facets (voronoi cell edges catching a little highlight) and a few
    thin reddish cooling-crack fissures, since this is the caldera
    floor — recently cooled, not ancient rock."""
    xs, ys = _grid()
    base = np.array([14, 12, 16], dtype=np.float32)
    rgb = np.tile(base, (SIZE, SIZE, 1))

    d1, d2, _ = _toroidal_voronoi(xs, ys, n_cells=40, seed=101, jitter=0.9)
    edge = np.clip(1.0 - (d2 - d1) / 6.0, 0.0, 1.0)  # bright near cell edges
    glass_highlight = np.array([70, 66, 78], dtype=np.float32)
    rgb = rgb + edge[..., None] * glass_highlight * 0.6

    # A handful of thin glowing fissure lines (toroidal-safe: each is a
    # short segment, offset-checked in 9 periodic copies).
    rng = np.random.default_rng(11)
    crack_glow = np.array([150, 60, 20], dtype=np.float32)
    for _ in range(5):
        x0, y0 = rng.uniform(0, SIZE, size=2)
        ang = rng.uniform(0, 2 * np.pi)
        length = rng.uniform(60, 160)
        dirx, diry = np.cos(ang), np.sin(ang)
        best_perp = np.full(xs.shape, np.inf, dtype=np.float32)
        for ox in (-SIZE, 0, SIZE):
            for oy in (-SIZE, 0, SIZE):
                dx, dy = xs - (x0 + ox), ys - (y0 + oy)
                along = dx * dirx + dy * diry
                perp = np.abs(-dx * diry + dy * dirx)
                in_segment = (along >= 0) & (along <= length)
                perp_or_inf = np.where(in_segment, perp, np.inf)
                best_perp = np.minimum(best_perp, perp_or_inf)
        glow = np.clip(1.0 - best_perp / 2.5, 0.0, 1.0) ** 2
        rgb = rgb + glow[..., None] * crack_glow

    grain = rng.normal(0, 3.0, size=(SIZE, SIZE, 1))
    rgb = np.clip(rgb + grain, 0, 255).astype(np.uint8)
    save("obsidian_flat.png", rgb)


def ash_tile():
    """Fine grey ash dust: low-contrast periodic mottling plus sparse
    bright ember speckle, for the mid-slope band between the caldera
    floor and the scorched upper rock."""
    xs, ys = _grid()
    mottle = _periodic_sine_fbm(xs, ys, seed=23, octaves=5, base_cycles=3)
    grey = 150 + 22 * mottle
    rgb = np.repeat(grey[..., None], 3, axis=2)
    rgb[..., 2] -= 4  # a touch cooler than pure grey

    _, _, cell_id = _toroidal_voronoi(xs, ys, n_cells=90, seed=29, jitter=1.0)
    rng = np.random.default_rng(31)
    ember_cells = rng.random(cell_id.max() + 1) < 0.06
    is_ember = ember_cells[cell_id]
    ember_color = np.array([196, 92, 34], dtype=np.float32)
    rgb = np.where(is_ember[..., None], ember_color, rgb)

    grain = rng.normal(0, 5.0, size=(SIZE, SIZE, 1))
    rgb = np.clip(rgb + grain, 0, 255).astype(np.uint8)
    save("ash.png", rgb)


def volcanic_rock_tile():
    """Cracked basalt plates with warm soot discoloration — shared by
    the `scorched_rock` and `cooled_crust` material slots (§5/§6): the
    master material tints this one bake differently for each band
    rather than baking a near-identical fourth rock texture."""
    xs, ys = _grid()
    d1, d2, cell_id = _toroidal_voronoi(xs, ys, n_cells=24, seed=41, jitter=0.8)
    crack = (d2 - d1) < 3.0

    rng = np.random.default_rng(43)
    tone_table = rng.uniform(-14, 14, size=cell_id.max() + 1)
    base_grey = np.array([78, 72, 68], dtype=np.float32)
    rgb = np.tile(base_grey, (SIZE, SIZE, 1)) + tone_table[cell_id][..., None]

    crack_dark = np.array([28, 24, 22], dtype=np.float32)
    rgb = np.where(crack[..., None], crack_dark, rgb)

    # Soft warm soot wash, periodic so it tiles.
    soot = _periodic_sine_fbm(xs, ys, seed=47, octaves=3, base_cycles=2)
    soot_tint = np.array([18, 6, 2], dtype=np.float32)
    rgb = rgb + np.clip(soot, 0.0, 1.0)[..., None] * soot_tint

    grain = rng.normal(0, 4.0, size=(SIZE, SIZE, 1))
    rgb = np.clip(rgb + grain, 0, 255).astype(np.uint8)
    save("volcanic_rock.png", rgb)


def volcanic_scree_tile():
    """Loose angular rock chips (the slope-override material: too
    steep for ash to have settled, so bare broken rubble shows
    through), with ambient-occlusion-like darkening in the gaps."""
    xs, ys = _grid()
    d1, d2, cell_id = _toroidal_voronoi(xs, ys, n_cells=140, seed=53, jitter=1.0)
    gap = np.clip((d2 - d1) / 4.0, 0.0, 1.0)  # near 0 right at a cell edge

    rng = np.random.default_rng(59)
    tone_table = rng.uniform(55, 105, size=cell_id.max() + 1)
    chip_grey = tone_table[cell_id]
    warm = rng.uniform(-6, 10, size=cell_id.max() + 1)[cell_id]
    rgb = np.stack([chip_grey + warm, chip_grey, chip_grey - warm * 0.5], axis=-1)

    ao = 0.25 + 0.75 * gap  # darker toward the gaps between chips
    rgb = rgb * ao[..., None]

    grain = rng.normal(0, 5.0, size=(SIZE, SIZE, 1))
    rgb = np.clip(rgb + grain, 0, 255).astype(np.uint8)
    save("volcanic_scree.png", rgb)


if __name__ == "__main__":
    os.makedirs(OUT_DIR, exist_ok=True)
    obsidian_flat_tile()
    ash_tile()
    volcanic_rock_tile()
    volcanic_scree_tile()
