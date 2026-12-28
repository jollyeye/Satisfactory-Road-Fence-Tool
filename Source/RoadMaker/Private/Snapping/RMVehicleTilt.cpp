#include "Snapping/RMVehicleTilt.h"
#include "RoadMakerModule.h"
#include "Buildables/RMBuildableRoad.h"
#include "Buildables/RMBuildableIntersection.h"
#include "Buildables/RMBuildableFill.h"
#include "Buildables/RMBuildableMarking.h"
#include "Hologram/FGWheeledVehicleHologram.h"
#include "WheeledVehicles/FGVehiclePathNode.h"
#include "WheeledVehicles/FGVehiclePathSegment.h"
#include "HAL/IConsoleManager.h"
#include "Patching/NativeHookManager.h"

#if !WITH_EDITOR
namespace
{
	TAutoConsoleVariable<int32> CVarVehicleTilt(TEXT("RM.VehicleTilt"), 1,
		TEXT("Vehicle holograms on Road Maker roads lie along the slope (1) or stay as the game places them (0)."));

	bool IsVehicleGround(const AActor* Actor)
	{
		return Actor && (Actor->IsA<ARMBuildableRoad>() || Actor->IsA<ARMBuildableIntersection>()
			|| Actor->IsA<ARMBuildableFill>() || Actor->IsA<ARMBuildableMarking>());
	}
}

/** Names the hologram's protected members (as FRMHologramAccess). Never instantiated. */
struct FRMVehicleTiltAccess : public AFGWheeledVehicleHologram
{
	static void Tilt(AFGWheeledVehicleHologram* Hologram, const FHitResult& Hit)
	{
		if (!Hologram || CVarVehicleTilt.GetValueOnGameThread() == 0 || !IsVehicleGround(Hit.GetActor()))
		{
			return;
		}
		const FRMVehicleTiltAccess* Self = static_cast<const FRMVehicleTiltAccess*>(Hologram);
		if (Self->mSnappedPathSegment || Self->mSnappedPathNode)
		{
			return; // placed on a vehicle path: the game lines it up with the path
		}
		const FVector Up = Hit.ImpactNormal.GetSafeNormal();
		if (Up.Z < 0.5f || Up.Z > 0.9999f)
		{
			return; // a side or the underside, or level
		}
		// Turned about the aimed point: same heading, same distance off the road.
		const FVector Offset = Hologram->GetActorLocation() - Hit.ImpactPoint;
		const double Height = FMath::Sign(Offset.Z) * Offset.Size();
		const FQuat Rotation = FRotationMatrix::MakeFromZX(Up, Hologram->GetActorForwardVector()).ToQuat();
		Hologram->SetActorLocationAndRotation(Hit.ImpactPoint + Up * Height, Rotation);
	}

	static void Install()
	{
		SUBSCRIBE_METHOD_VIRTUAL_AFTER(FRMVehicleTiltAccess::SetHologramLocationAndRotation, GetMutableDefault<AFGWheeledVehicleHologram>(),
			[](AFGWheeledVehicleHologram* Hologram, const FHitResult& Hit)
			{
				Tilt(Hologram, Hit);
			});
	}
};
#endif

void RMVehicleTilt::InstallHooks()
{
#if !WITH_EDITOR
	FRMVehicleTiltAccess::Install();
#endif
}
