using UnrealBuildTool;
using System.IO;

public class NexusCore : ModuleRules
{
    public NexusCore(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;

        // Several HUD/panel .cpp files define same-named helpers (HudText,
        // HudShadow, HudLabel, ...) in anonymous namespaces; unity builds merge
        // them into one translation unit and they collide. Compile per-file.
        bUseUnity = false;

        PublicIncludePaths.AddRange(new string[] { });
        PrivateIncludePaths.AddRange(new string[] { });

        PublicDependencyModuleNames.AddRange(new string[]
        {
            "Core",
            "CoreUObject",
            "Engine",
            // ANexusSandboxZone (public header) owns a UProceduralMeshComponent.
            // The plugin itself is enabled via NexusCore.uplugin's "Plugins".
            "ProceduralMeshComponent",
        });

        PrivateDependencyModuleNames.AddRange(new string[]
        {
            "Projects",
            "InputCore",
            "EnhancedInput",
            "Json",
            "Slate",
            "SlateCore",
            // UNexusGatewaySubsystem talks to the gateway over HTTP.
            "HTTP",
        });

        // The UI's fonts and icons are loose files (NexusUIStyle.h): stage them with a packaged game.
        RuntimeDependencies.Add("$(PluginDir)/Resources/UI/...", StagedFileType.NonUFS);

        // Rust FFI library path — built via cargo before UE compilation (see
        // build.bat). The Cargo workspace root is the repo root (one level
        // above plugins/), not core/, so cargo's output lands in
        // <repo-root>/target/release, not <repo-root>/core/target/release.
        // rustc's MSVC target emits "<name>.lib" with no "lib" prefix; its
        // GNU/Unix targets emit "lib<name>.a". UBT only resolves
        // PublicAdditionalLibraries entries as actual files when they're
        // fully qualified (no ".." segments) — GetFullPath collapses the
        // relative traversal so it doesn't fall back to a slow library-path
        // search.
        string RustLibPath = Path.GetFullPath(Path.Combine(ModuleDirectory, "../../../../target/release"));
        string[] RustCrates = { "nexus_ecs", "nexus_world", "nexus_physics", "nexus_net" };
        foreach (string Crate in RustCrates)
        {
            string FileName = Target.Platform == UnrealTargetPlatform.Win64
                ? Crate + ".lib"
                : "lib" + Crate + ".a";
            PublicAdditionalLibraries.Add(Path.Combine(RustLibPath, FileName));
        }

        // rustc's std, on the x86_64-pc-windows-msvc target, calls straight
        // into a handful of Windows APIs that aren't pulled in by default
        // when a .lib built by cargo is consumed directly by link.exe rather
        // than by rustc itself (which passes these automatically). Confirmed
        // via `cargo rustc --release -- --print=native-static-libs` against
        // this toolchain: kernel32.lib (already linked by default) plus the
        // four below.
        if (Target.Platform == UnrealTargetPlatform.Win64)
        {
            PublicSystemLibraries.AddRange(new string[]
            {
                "ntdll.lib",
                "userenv.lib",
                "ws2_32.lib",
                "dbghelp.lib",
                // nexus_net: secure random numbers for connect tickets (getrandom).
                "bcrypt.lib",
            });
        }
    }
}
