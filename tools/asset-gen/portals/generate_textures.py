"""generate_textures.py: bakes the two fixed-pattern tiles the Regolith
hero portal needs, per concourse-planet-scale-and-portal-modelling.md
§4.1 — "small bespoke baked PNG textures, generated with a plain
numpy/PIL script (no DCC paint tool, no downloaded texture) for the two
patterns that *do* have a fixed look": a worn hazard-stripe tile and a
panelled/riveted/rust-streaked hull tile. Both are mapped via
Generated/Object coordinates in the shader (not UV-unwrapped), so they
only need to tile cleanly — no seam-matching to a specific mesh.

Run: python3 generate_textures.py
Writes PNGs next to this script, under textures/.
"""

import math
import os

import numpy as np
from PIL import Image

OUT_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "textures")
SIZE = 512


def save(name, rgb_u8):
    Image.fromarray(rgb_u8, mode="RGB").save(os.path.join(OUT_DIR, name))
    print("wrote", name)


def hazard_stripe_tile():
    """45-degree black/amber warning stripes, worn: edge noise on the
    stripe boundary plus low-frequency grime blotches so it reads as
    aged hazard tape, not a fresh print."""
    n = SIZE
    ys, xs = np.mgrid[0:n, 0:n].astype(np.float32)

    # Diagonal stripe phase, period ~64px.
    period = 64.0
    phase = (xs + ys) / period

    # Edge-noise: perturb the phase with a couple of sine octaves so
    # the stripe boundary isn't a perfectly straight 45-degree line.
    edge_noise = (
        0.06 * np.sin(xs * 0.11 + ys * 0.03)
        + 0.03 * np.sin(xs * 0.37 - ys * 0.19)
    )
    stripe = np.mod(phase + edge_noise, 1.0) < 0.5

    amber = np.array([214, 150, 42], dtype=np.float32)
    black = np.array([18, 16, 14], dtype=np.float32)
    rgb = np.where(stripe[..., None], amber, black)

    # Low-frequency grime: a soft blotchy multiplier darkening patches.
    rng = np.random.default_rng(7)
    blotch = np.zeros((n, n), dtype=np.float32)
    for _ in range(14):
        cx, cy = rng.uniform(0, n, size=2)
        r = rng.uniform(n * 0.05, n * 0.18)
        strength = rng.uniform(0.15, 0.4)
        d = np.sqrt((xs - cx) ** 2 + (ys - cy) ** 2)
        blotch += strength * np.clip(1.0 - d / r, 0.0, 1.0) ** 2
    grime = np.clip(1.0 - blotch, 0.45, 1.0)
    rgb = rgb * grime[..., None]

    # Fine grain.
    grain = rng.normal(0, 6.0, size=(n, n, 1))
    rgb = np.clip(rgb + grain, 0, 255).astype(np.uint8)
    save("hazard_stripe.png", rgb)


def riveted_hull_tile():
    """Panelled plates with a visible seam grid, rivets at panel
    corners, and rust streaks running down from a few rivets — the
    worn industrial-hull look the hazard tile's amber reads against."""
    n = SIZE
    ys, xs = np.mgrid[0:n, 0:n].astype(np.float32)

    panel = 128.0
    panel_x = np.mod(xs, panel)
    panel_y = np.mod(ys, panel)
    seam = (panel_x < 2.5) | (panel_x > panel - 2.5) | (panel_y < 2.5) | (panel_y > panel - 2.5)

    base_grey = np.array([92, 95, 99], dtype=np.float32)
    seam_grey = np.array([40, 42, 45], dtype=np.float32)
    rgb = np.where(seam[..., None], seam_grey, base_grey)

    # Per-panel slight tone variance so panels don't read as one
    # uniform plate.
    panel_id_x = (xs // panel).astype(np.int32)
    panel_id_y = (ys // panel).astype(np.int32)
    rng = np.random.default_rng(3)
    tone_table = rng.uniform(-10, 10, size=(int(n // panel) + 2, int(n // panel) + 2))
    tone = tone_table[panel_id_y % tone_table.shape[0], panel_id_x % tone_table.shape[1]]
    rgb = rgb + tone[..., None]

    # Rivets at each panel's four corners, with a rust streak running
    # downward from about a third of them.
    rivet_positions = []
    for py in range(int(n // panel) + 1):
        for px in range(int(n // panel) + 1):
            rivet_positions.append((px * panel, py * panel))

    rust = np.array([120, 58, 28], dtype=np.float32)
    for i, (rx, ry) in enumerate(rivet_positions):
        d = np.sqrt((xs - rx) ** 2 + (ys - ry) ** 2)
        rivet_mask = d < 6.0
        highlight = np.clip(1.0 - d / 6.0, 0, 1) ** 2
        rgb = np.where(
            rivet_mask[..., None],
            np.array([150, 152, 156], dtype=np.float32) * (0.6 + 0.4 * highlight[..., None]),
            rgb,
        )
        if i % 3 == 0:
            streak_len = rng.uniform(40, 90)
            dx = xs - rx
            dy = ys - ry
            along = np.clip(dy / streak_len, 0, 1)
            near_line = np.abs(dx) < (3.0 + 4.0 * along)
            below = dy > 0
            streak = near_line & below & (dy < streak_len)
            fade = (1.0 - along) ** 1.5
            rgb = rgb * (1 - 0.6 * (streak & (dy >= 0))[..., None] * fade[..., None]) + (
                rust[None, None, :] * 0.6 * (streak[..., None] * fade[..., None])
            )

    grain = rng.normal(0, 4.0, size=(n, n, 1))
    rgb = np.clip(rgb + grain, 0, 255).astype(np.uint8)
    save("riveted_hull.png", rgb)


if __name__ == "__main__":
    os.makedirs(OUT_DIR, exist_ok=True)
    hazard_stripe_tile()
    riveted_hull_tile()
