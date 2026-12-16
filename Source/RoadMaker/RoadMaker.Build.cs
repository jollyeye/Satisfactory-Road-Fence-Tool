using UnrealBuildTool;

public class RoadMaker : ModuleRules
{
	public RoadMaker(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		CppStandard = CppStandardVersion.Cpp20;
		DefaultBuildSettings = BuildSettingsVersion.Latest;
		bLegacyPublicIncludePaths = false;

		PublicDependencyModuleNames.AddRange(new string[] {
			"Core",
			"CoreUObject",
			"Engine",
			"RenderCore",
			"RHI", // reading the game beam mesh back from the graphics card (curved beam)
			"InputCore",
			"PhysicsCore",
			"NetCore",
			"ReplicationGraph", // the game's replication graph (roads sent to every client)
			"ProceduralMeshComponent",
			"UMG",
			"Slate",
			"SlateCore",
			"EnhancedInput",
			"AkAudio", // the game's sounds (Wwise)
			// Satisfactory + mod loader
			"FactoryGame",
			"AbstractInstance", // the game's lightweight buildables keep their meshes there (curved beam)
			"SML",
			"OnlineIntegration", // the game's sign header (sign wall) includes LocalUserInfo.h
		});
		// The map layer draws roads with Slate instance buffers (GPU map roads, 1.4.0).
		PrivateIncludePathModuleNames.Add("SlateRHIRenderer");
	}
}
