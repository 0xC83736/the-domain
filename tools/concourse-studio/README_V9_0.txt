CONCOURSE STUDIO V9.0 - .NET FOUNDATION (source build)

Windows 11: install the .NET 10 SDK (not just runtime) from
https://dotnet.microsoft.com/download/dotnet/10.0
Extract the entire ZIP to a new folder. Run Launch_Studio_V9_0.bat.
The first build requires internet access to restore Windows desktop targeting packs.
No administrator rights should be needed to run the app after SDK installation.

WORLD WORKSHOP
Enter world name, seed, width in km, elevation range and terrain style.
Generate terrain preview. The 256x256 top-down shaded preview is a heightfield,
not a 3D viewport. Width is square. Save/open stores the settings, not a mesh.
Export writes the last generated snapshot as unsigned 16-bit little-endian
row-major .r16 and a JSON sidecar with scale and spacing. Changes to controls
require regenerating before export. This is a single tile, not streamed terrain.

LEGACY WORKSHOP
Launch V8.9 Blender workshop opens the bundled original workshop separately.
Requires Python 3 with Tk and the Windows py launcher, and Blender installed.
Select Blender executable in that workshop. Its own outputs are under
Legacy/procedural_library. Existing V8.9 installation is not modified.
This is a process launch, not a fully integrated job API. The bundled workshop
is the V8.9 package, not a migration of all previous studio features.

LIMITATIONS
Source prototype; not a precompiled installer. No native 3D viewport, node graph,
chunk streaming, erosion, AI bridge or engine-specific import preset yet.
No Windows/.NET build or Blender execution was possible in the build environment.
Please report any build errors verbatim. Terrain uses deterministic seeded value
noise and simple style formulas; visual quality is an early baseline.
