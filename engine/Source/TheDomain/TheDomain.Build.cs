using UnrealBuildTool;

public class TheDomain : ModuleRules
{
    public TheDomain(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PublicDependencyModuleNames.AddRange(new string[]
        {
            "Core", "CoreUObject", "Engine", "InputCore",
            "NexusCore",
            "EnhancedInput",
        });

        // Automation tests (Tests/) drive PIE through UnrealEd's latent commands.
        if (Target.bBuildEditor)
        {
            PrivateDependencyModuleNames.AddRange(new string[] { "UnrealEd", "Json" });
        }
    }
}
