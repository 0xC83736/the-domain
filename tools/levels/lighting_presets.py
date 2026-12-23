"""Shared realm lighting presets (UNexusLightingPreset assets).

Each preset is a data asset under /Game/Realms/Lighting. A realm manifest
names one in its lighting_preset, the level scripts apply it to the level
when they build it, and UNexusZoneRegistry applies it again when play
starts. Add a preset here to share a look between realms instead of copying
lights from one level script to the next.

Usage from a level script:

    import lighting_presets
    preset = lighting_presets.ensure("HardSun")
    manifest = realm_manifest(..., {"lighting_preset": preset, ...})
    preset.apply_to_world(some_actor_in_the_level)
"""

import unreal

LIGHTING_DIR = "/Game/Realms/Lighting"

# Property values per preset, by UNexusLightingPreset's Python names.
PRESETS = {
    # The Concourse: a low sun behind the skyline, so the neon reads. Exposure
    # is pinned so the engine does not brighten the dusk back up to daylight.
    "Dusk": {
        "sun_pitch": 7.0,
        "sun_yaw": -150.0,
        "sun_illuminance": 4.0,
        "sun_color": (1.0, 0.62, 0.42),
        "sky_atmosphere": True,
        "sky_light_intensity": 2.0,
        "solid_lower_hemisphere": False,
        "height_fog": True,
        "fog_density": 0.02,
        "fog_color": (0.10, 0.12, 0.25),
        "volumetric_fog": True,
        "exposure_ev100": 2.0,
        "bloom_intensity": 1.2,
    },
    # Regolith: no atmosphere, so the sky is black; a hard, low sun. A dim sky
    # light with a solid lower hemisphere stands in for light bounced off the
    # ground, so shadows are dark but not pitch black.
    "HardSun": {
        "sun_pitch": 22.0,
        "sun_yaw": -35.0,
        "sun_illuminance": 10.0,
        "sun_color": (1.0, 0.98, 0.95),
        "sky_atmosphere": False,
        "sky_light_intensity": 0.6,
        "solid_lower_hemisphere": True,
        "lower_hemisphere_color": (0.25, 0.25, 0.26),
        "height_fog": False,
        "exposure_ev100": 3.0,
        "bloom_intensity": 0.8,
    },
}


def ensure(name):
    """Creates or updates LIGHTING_DIR/LP_<name> from PRESETS and returns it."""
    eal = unreal.EditorAssetLibrary
    eal.make_directory(LIGHTING_DIR)
    asset_name = "LP_" + name
    path = LIGHTING_DIR + "/" + asset_name
    preset = eal.load_asset(path) if eal.does_asset_exist(path) else None
    if preset is None:
        factory = unreal.DataAssetFactory()
        factory.set_editor_property("data_asset_class", unreal.NexusLightingPreset)
        preset = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
            asset_name, LIGHTING_DIR, unreal.NexusLightingPreset, factory)
    for prop, value in PRESETS[name].items():
        if isinstance(value, tuple):
            value = unreal.LinearColor(value[0], value[1], value[2], 1.0)
        preset.set_editor_property(prop, value)
    eal.save_loaded_asset(preset, False)
    return preset
