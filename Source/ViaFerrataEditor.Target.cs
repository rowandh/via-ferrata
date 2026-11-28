using UnrealBuildTool;
using System.Collections.Generic;

public class ViaFerrataEditorTarget : TargetRules
{
    public ViaFerrataEditorTarget(TargetInfo Target) : base(Target)
    {
        Type = TargetType.Editor;
        DefaultBuildSettings = BuildSettingsVersion.V7;
        IncludeOrderVersion = EngineIncludeOrderVersion.Latest;
        ExtraModuleNames.Add("ViaFerrata");
    }
}
