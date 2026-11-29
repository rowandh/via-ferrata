using UnrealBuildTool;

public class ViaFerrata : ModuleRules
{
    public ViaFerrata(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        CppStandard = CppStandardVersion.Cpp20;
        PublicDependencyModuleNames.AddRange(new string[] {
            "Core", "CoreUObject", "Engine", "InputCore", "ProceduralMeshComponent"
        });
        PrivateDependencyModuleNames.AddRange(new string[] { "Slate", "SlateCore", "Json", "GeometryCore", "AudioMixer" });
    }
}
