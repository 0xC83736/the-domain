CONCOURSE STUDIO V9.1 - INTERACTIVE TERRAIN VIEWPORT

Windows 11, .NET 10 SDK required. Extract the entire ZIP to a new folder.
Run Launch_Studio_V9_1.bat. The first run builds the WPF application.
No extra NuGet graphics package is required. Internet may be needed for SDK
restore of Windows desktop targeting components.

Generate terrain preview to populate the viewport. Left drag orbits, right
or middle drag pans, mouse wheel zooms. Top switches to near-overhead view;
Perspective and Reset restore the default camera. Save/open project stores
settings; generate again after opening. Export writes the last generated
snapshot as unsigned little-endian 16-bit RAW plus JSON metadata.

The viewport is a single WPF 3D mesh with a generated colour texture. It is
not a full game engine, streaming system, or editable asset scene. Large
world dimensions change scale, not sample count (256 x 256). No erosion or
physics yet. The legacy V8.9 workshop remains separate; it requires its
original Python/Blender setup. The launcher is not a JSON worker bridge.

This is a source build. Windows compilation and interactive execution have
not been verified in the build environment. If it fails, copy the console
output and include the first error and any subsequent errors.
