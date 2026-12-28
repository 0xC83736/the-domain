# Concourse Studio

Local, Windows-first procedural + AI-assisted 3D asset and terrain-generation
tool, used for authoring Concourse-style sci-fi props and terrain content —
separate from this repo's live `nexus_*` Rust engine and `nexus_worldgen`'s
in-game procedural terrain. Output (Blender meshes, heightfield exports) is
hand-imported into realm content the same way `realms/Regolith.worldgen.json`
and `realms/Cinderreach.worldgen.json` were hand-authored.

Added 28 Dec 2026 from the externally-supplied **V9.1 Interactive Viewport**
drop. See `PROJECT_HANDOVER.md` in this folder for the full development
history, current implementation status and roadmap — including which claims
are source-confirmed versus historical/proposed, and known issues (notably:
no verified Windows/.NET build or execution yet, and V8.9's new armour-plate
meshes are missing UVs).

Two pieces, launched separately and not yet a unified app:

- `Studio/` — C#/.NET 10 WPF terrain application (V9.0/V9.1). Run via
  `Launch_Studio_V9_1.bat` (requires the .NET 10 SDK on Windows 11).
- `Legacy/` — the bundled V8.9 Python/Tk/Blender asset workshop, launched
  as a separate process from the Studio app or directly via
  `Legacy/Launch_Workshop_V8_9.bat` (requires the Windows Python launcher,
  Python 3 + Tk, and Blender).

Not yet wired into this repo's CI, asset-validation gate, or build scripts.
See the "Asset Generation" page of the Master Build Reference for the
fuller write-up.
