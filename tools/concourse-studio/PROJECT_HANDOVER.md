# Concourse Studio — Project handover and development specification

**Snapshot:** 28 December 2026  
**Latest supplied build:** V9.1 Interactive Viewport  
**Audience:** Claude / Claude Code or another developer continuing the project  
**Project aliases:** Concourse Asset Studio; Concourse Studio; World Workshop; legacy Blender workshop.

## 1. Read this first

The goal is a locally hosted, Windows-first procedural and AI-assisted 3D asset and world-generation studio for a sci-fi game, targeting Unreal Engine 5. The project evolved from generating individual Concourse environment props into a broader desktop modelling and world-generation application. The user wants iterative, working versioned deliverables, not just architecture proposals.

The current V9.1 package is a **source prototype**, not a verified Windows release. It contains a C#/.NET 10 WPF terrain application and a separately launched legacy V8.9 Python/Tk/Blender workshop. The two are not yet a unified application or worker API. V9.1 adds a real interactive 3D terrain viewport, but the terrain engine is still a basic single-tile heightfield generator. Do not describe the roadmap as completed.

### Evidence and confidence

- **Source-inspected:** V9.1 ZIP, its C# source, launcher, README and bundled V8.9 legacy files. V9.0 ZIP also exists in the working artifacts. Source presence does not establish runtime correctness.
- **Historical:** earlier version descriptions and user feedback from prior conversation; not all historical ZIPs are available for inspection. Earlier claims should be checked against actual source before changing code.
- **Planned:** proposed features or roadmap items, not confirmed implemented.
- Windows compilation, Blender execution and Unreal import were not verified in the assistant's build environment. The user previously reported a dependency installation error and later reported an earlier version running; this does not validate V9.1.

## 2. User requirements and environment

- Windows 11; local-first workflow, no paid APIs required.
- NVIDIA RTX 4070 Ti Super; 32 GB system RAM. User stated 12 GB VRAM, while this GPU model is commonly 16 GB; verify actual available VRAM before setting memory budgets. Do not silently assume either value.
- Blender for procedural geometry and asset export; Unreal Engine 5 as game-engine destination.
- Local AI workflows, including optional Ollama and TripoSR, with automated dependency installation where practical.
- Reference-image-guided asset creation and progressively closer visual matching to a sci-fi container reference, while retaining procedural control.
- Expand beyond containers into large-scale environments, terrain and eventually world generation.
- The user wants versioned ZIP updates, clear launch instructions and iterative improvements. Preserve working earlier versions and outputs.

## 3. Creative direction

The Concourse is a sci-fi hub environment, including an arrival plaza and an expandable hall of portals. The portal hall should support adding new destinations as the game develops. A mining dimension is one destination; its vertical stone portal should have an original visual identity rather than resembling Minecraft. Earlier concept work explored multiple portal colour schemes and different views of the hub.

Asset language includes modular sci-fi architecture, cargo containers, industrial ventilation, wall panels, columns and trusses. The container reference is a visual target for layered construction, not a claim of automatic single-image reconstruction. Reference-based work uses estimated dimensions from one view.

## 4. Development history

| Version | Status | Scope |
|---|---|---|
| V1 | Historical implementation | Windows launcher, browser UI, Blender background generation, optional Ollama, four style presets, dimension controls, BLEND/FBX export, library and logs; ventilation units, cargo crates and wall panels. Syntax checked; Blender/Unreal execution untested. |
| V1.1 | Historical implementation | Integrated interactive 3D viewer with orbit, zoom and reset; previews and Blender/open-export-folder actions; V1 compatibility. Basic geometry and material colours. |
| Environment Expansion V2 | Historical implementation | Blender script for 12 modular Concourse assets, including columns and trusses. Exact full asset list should be recovered from the original package before editing. |
| V7.0 | Historical implementation | Reference-image upload, mesh generation, resolution/colour atlas controls, jobs/library and procedural catalogue. |
| V7.1 / 7.1.1 | Historical implementation | One-click TripoSR setup: Python detection, repository download, isolated environment, CUDA PyTorch 2.2 / CUDA 12.1, dependencies, weights and background-removal models, Windows torchmcubes workaround, logs, CUDA detection and repair. Installation had errors during development; inspect logs and source before relying on it. |
| V7.2–7.7 | Historical iteration | User requested continued development, including meshes based on concept images. Exact feature-to-version mapping is not fully recoverable from the available record; do not invent it. |
| V8.0 | Historical implementation | Desktop foundation based on V7.11: native Windows UI, prompt enhancement, presets, material/weathering controls, GLB pipeline and catalogue; retained V7.11 backend/web interface. Proposed stack included PySide6/Qt, OpenGL, Blender/Python, SQLite and Windows installer. Distinguish proposed stack from verified implementation. |
| V8.1 | Roadmap milestone | Architecture and specification. |
| V8.2 | Historical implementation | Procedural detail workshop: modular cargo-container geometry, corner castings, layered panels, gaskets, fasteners, locking rods, hinges, ribs, seeded materials and organised Blender collections. |
| V8.3 | Roadmap milestone | Intelligent component assembly. |
| V8.4 | Roadmap milestone | Materials. |
| V8.5 | Roadmap milestone | Optimisation and LOD. |
| V8.6 | Roadmap milestone | AI planning. |
| V8.7 | Roadmap milestone | Hybrid AI/procedural workflow; V8.9 bundle contains reference87.py, workshop87.py, pbr86.py and lod87.py, but complete milestone delivery is not independently verified. |
| V8.8 | Source present in V8.9 bundle | CPU-based GLB viewer (viewport88.py). |
| V8.9 | Source-inspected legacy workshop | Reference-inspired container geometry, clipped extruded door armour plates, recessed liners and channel lips; retains PBR and LOD pipeline. New plate meshes lack UVs. CPU inspector is flat colour. |
| V9.0 | Source-inspected foundation | C#/.NET 10 WPF desktop foundation, world settings, generated top-down terrain preview, project save/load and RAW heightmap export; legacy workshop launcher. |
| V9.1 | Latest source-inspected build | WPF 3D terrain viewport with orbit, pan, zoom, top and perspective/reset controls. Single generated mesh with colour texture. |

The user reported an earlier version running and supplied V7.1.1 and V7.7 update archives during development. Do not infer that every later version was tested successfully.

## 5. Current package structure

```text
ConcourseStudio/
  Launch_Studio_V9_1.bat
  README_V9_0.txt
  README_V9_1.txt
  Studio/
    ConcourseStudio.csproj
    App.xaml
    App.xaml.cs
    MainWindow.xaml
    MainWindow.xaml.cs
    Terrain.cs
    TerrainViewport.cs
  Legacy/
    Launch_Workshop_V8_9.bat
    README_V8_9.txt
    studio/
      workshop89.py
      reference89.py
      reference87.py
      workshop87.py
      viewport88.py
      pbr86.py
      lod87.py
      reference_container.jpeg
```

### Entry points

- `Launch_Studio_V9_1.bat`: checks for `dotnet`, then runs `dotnet run --project Studio/ConcourseStudio.csproj --configuration Release`.
- `Studio/MainWindow.xaml`: WPF layout, world settings, generation, save/open/export, viewport and legacy launcher.
- `Studio/MainWindow.xaml.cs`: input validation, asynchronous generation, project serialisation, export, legacy process launch.
- `Studio/Terrain.cs`: world specification, deterministic noise, height generation and shading.
- `Studio/TerrainViewport.cs`: WPF 3D mesh, texture and camera controls.
- `Legacy/studio/workshop89.py`: legacy Tk workshop entry point.
- `Legacy/studio/reference89.py`: Blender-side reference-inspired geometry generation.
- `Legacy/studio/pbr86.py`: procedural map generation; `lod87.py`: LOD generation.
- `Legacy/studio/viewport88.py`: CPU GLB inspection viewer.

## 6. V9.1 — implemented world workshop

### Settings and validation

- World name (default `Mining Dimension`), integer seed (default `48291`), square world width (default 4 km), elevation range (default 600 m), terrain style.
- Width accepted: 0.1–100 km. Elevation: 1–10,000 m. Seed: signed 32-bit integer. Decimal point is invariant-culture.
- Styles: Alien canyon, Mountain range, Rolling hills.
- Fixed 256 × 256 sample grid. Changing world width changes scale and spacing, not resolution.

### Terrain generation

`WorldSpec` is a C# record containing `Name`, `Seed`, `WidthKm`, `ElevationM`, `Style`, `Resolution` (default 256). `Terrain.Generate` returns a flat row-major `float[]` of heights in metres. It uses `Parallel.For` over rows. The height function uses stable integer hashing, smooth interpolated value noise and five-octave fBm. Coordinates are in metres. Alien canyon uses a warped noise-derived cut term, mountains use a ridge-like term, and hills use fBm. These are simple baseline formulas, not physically simulated geology.

`Terrain.Shade` produces BGRA32 colour pixels using elevation and approximate slopes. Alien canyon uses a purple-toned palette; other styles use a green-grey palette. This is a generated colour texture, not a PBR material system.

### Interactive viewport

- WPF built-in `Viewport3D`, one indexed mesh and generated colour texture; no external graphics package.
- Left drag: orbit. Right/middle drag: pan. Mouse wheel: zoom.
- Top: near-overhead view. Perspective and Reset: default camera.
- Camera target is centred on the tile at average elevation. Terrain is normalised to a unit-width mesh for display.
- Terrain generation runs off the UI thread; mesh construction and display occur on the UI thread.
- The viewport is a terrain viewer, not a general editable scene or game engine.

### Persistence and export

- Save/open writes a `.cworld.json` world specification, not the mesh or generated heights. Opening clears the preview; regenerate before export.
- Export writes the **last generated snapshot**, not necessarily the current UI settings. Regenerate after changing settings.
- `.r16`: unsigned 16-bit little-endian, row-major, normalised against the configured elevation range.
- JSON sidecar: specification, format, origin (`top-left; x east, y south`), height scale in metres and sample spacing in metres.
- Spacing = width in metres / (resolution − 1). Height conversion: `height_m = sample / 65535 * heightScaleM`.
- This is a generic heightfield export, not a validated Unreal Landscape import preset. Check Unreal's supported landscape dimensions, axis orientation, scale and import settings before use.

### Legacy integration

The V9.1 button launches the bundled V8.9 workshop in a separate process. It requires the Windows Python launcher, Python 3 with Tk, and installed Blender; select Blender's executable in the legacy workshop. Its outputs are under `Legacy/procedural_library`. It is not a shared job queue, JSON worker bridge or embedded viewport. Existing installations are not modified by this launcher.

## 7. Legacy asset workshop — capabilities and limitations

The V8.9 reference workshop builds a container from procedural Blender geometry. It includes a hull and frame, recessed side beds with raised fins, paired front doors and rods, roof plate and frame, rear closure, and secondary hardware. V8.9 adds clipped extruded armour plates, gaps with recessed liners and channel lips. It reports evaluated bounds and counts with modifiers included. Reference dimensions are estimated from a single view.

- `reference89.py` and `reference87.py`: Blender generation scripts, material and primitive helpers; inspect actual code for precise export behaviour.
- `pbr86.py`: generated texture-map pipeline; `lod87.py`: LOD builder.
- `viewport88.py`: CPU GLB inspection, flat colour rather than a fully shaded PBR renderer.
- V8.9 README explicitly notes new plate meshes lack UVs; texture maps may not display correctly on those plates. Procedural Blender noise is Blender-only unless baked; do not assume exported GLB preserves it.
- V8.9 is not automatic image reconstruction. Reference-image AI generation and procedural reference-inspired modelling are distinct workflows.

## 8. AI and procedural pipeline direction

Earlier work introduced optional local Ollama assistance and TripoSR image-to-mesh generation. The desired architecture is hybrid: AI interprets prompts or references and proposes structured asset specifications; deterministic procedural builders generate editable, controllable geometry; optional AI meshes can be used as a starting point or reference. Do not assume V9.1 contains an AI bridge: it does not.

Planned pipeline:

1. Prompt/reference input and optional local AI interpretation.
2. Structured asset specification with dimensions, style, seed and component graph.
3. Procedural component assembly and detail generation.
4. Optional AI mesh generation or refinement.
5. UVs, material assignment, PBR baking and weathering.
6. Geometry validation, LOD generation, collision and export.
7. Preview, catalogue, job history and Unreal import handoff.

Dependency installation should be isolated and logged, with clear failure reporting and repair. GPU memory usage and CUDA compatibility need verification on the actual machine; avoid assuming a particular CUDA/PyTorch combination works with all current drivers.

## 9. Roadmap

### Immediate next step: V9.2 advanced terrain engine (proposed)

- Improve deterministic terrain noise and add domain warping.
- Hydraulic and thermal erosion, with bounded iteration counts and reproducible seeds.
- Craters, alien geology and terrain-style blending.
- Higher-resolution generation and parallel processing, with explicit memory budgets.
- Retain V9.1 interactive viewport, project format and export compatibility where possible.
- Add progress/cancellation and compare generated outputs against baseline seeds.

### Subsequent world-generation work (proposed)

- Tiled/chunked terrain, streaming and LOD; seamless boundaries and deterministic world coordinates.
- Biomes, masks, splat maps, slope/elevation-based materials and procedural scattering.
- Rivers, lakes, drainage and terrain-aware placement.
- Modular environment placement, roads, paths, hubs and portal destinations.
- Large-scale world composition, editable layers, seed controls and repeatable generation.
- Unreal-oriented export and validation, including landscape-compatible dimensions, material masks and placement metadata.

### Asset Studio continuation (proposed)

- Finish intelligent component assembly and reusable component libraries.
- Improve reference matching with measurable silhouette, proportions and side-by-side comparisons.
- UV unwrap and bake PBR maps for all generated parts, including V8.9 plates.
- Robust LODs, collision, pivots, naming, scale and export validation.
- Integrate AI planning and image-to-mesh jobs into the desktop workspace.
- Replace the legacy process launcher with a versioned worker/job interface.
- Unify asset catalogue, preview, job status and world placement.

### Longer-term product vision (proposed)

A local, Meshy-like asset-generation workflow combined with a procedural world editor: prompt or reference to editable asset, asset to reusable library, library to populated large-scale world, then export to Unreal. A native node graph, scene editing, streamed worlds and production-ready packaging remain future work, not current features.

## 10. Known issues and risks

- No verified Windows/.NET build or interactive execution of V9.1 in the build environment.
- .NET 10 SDK required, not just runtime; first build may need internet for Windows desktop targeting packs.
- V9.1 is a source build, not a precompiled installer.
- Fixed 256 × 256 terrain; large world widths become coarse. No erosion, physics, streaming, terrain editing or chunking yet.
- Export uses the last generated snapshot; UI edits can leave a stale preview/export.
- World project stores settings only. Opening a project requires regeneration.
- Legacy workshop is separate; its outputs and dependencies are not fully integrated with the C# app.
- V8.9 plate UVs missing; procedural Blender materials may not survive export without baking.
- Single-view reference geometry is approximate. CPU viewer does not provide a faithful PBR preview.
- Historical version descriptions are not a substitute for inspecting the relevant archives.
- Earlier AI installation failures occurred; obtain the actual `ai_install.log` or fresh logs before diagnosing.

## 11. Run and test V9.1

1. Extract the entire ZIP to a new folder; retain a backup of working versions and generated assets.
2. Install the .NET 10 SDK from https://dotnet.microsoft.com/download/dotnet/10.0 if absent.
3. Run `Launch_Studio_V9_1.bat`. Capture the first compiler error and subsequent errors if it fails.
4. Generate the default terrain; test orbit, pan, zoom, top and reset.
5. Test all three styles with the same seed; repeat a seed and compare results.
6. Save and reopen a project, regenerate, export `.r16` and JSON. Confirm expected size: 256 × 256 × 2 = 131,072 bytes for the RAW file.
7. Launch V8.9 separately; verify Python/Tk, Blender path, geometry generation, exports and viewer.
8. Test import in Unreal separately; do not claim import compatibility until validated.

## 12. Development guidance for Claude

- Start from the actual latest ZIP, inspect source and preserve existing functionality. Do not reconstruct missing versions from memory when source is available.
- Maintain clear version numbers, changelog, launch script and README for each update.
- Keep the Windows 11 / local-first / Unreal 5 constraints. Avoid mandatory paid services.
- Prefer incremental, testable changes and a runnable ZIP over a speculative rewrite.
- Keep deterministic seeds and stable project/export formats; version any schema changes.
- Distinguish implemented, source-inspected, runtime-tested and planned features in release notes.
- Include useful error messages and logs; test on the user's Windows machine when platform execution is unavailable elsewhere.
- Do not overwrite legacy outputs or existing installations without explicit permission.
- When extending world generation, keep terrain algorithms separate from UI and viewport code; preserve physical units and document export metadata.

## 13. Suggested next task prompt

> Read this handover and inspect the attached V9.1 ZIP. Continue from its actual source, preserving the WPF viewport and legacy workshop. Implement the V9.2 terrain-engine milestone incrementally, with deterministic generation, erosion, domain warping and improved alien terrain. Include a versioned ZIP, launch instructions, tests and an honest list of unverified Windows runtime behaviour. Do not claim features are complete unless implemented.

## 14. Handover checklist

- [ ] Obtain latest V9.1 ZIP and any newer user changes.
- [ ] Compile and run on Windows 11; record errors and environment versions.
- [ ] Verify V9.1 terrain, save/load and RAW export.
- [ ] Verify legacy Blender workshop and missing UV issue.
- [ ] Recover older archives if exact historical feature mapping is required.
- [ ] Implement and validate V9.2 terrain improvements.
- [ ] Plan unified worker bridge and world/asset integration after baseline stability.
