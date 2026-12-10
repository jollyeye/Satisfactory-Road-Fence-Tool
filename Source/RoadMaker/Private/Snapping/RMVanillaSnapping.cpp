#include "Snapping/RMVanillaSnapping.h"

#if !WITH_EDITOR

#include "RoadMakerModule.h"
#include "RMRoadUtils.h"
#include "ProceduralMeshComponent.h"
#include "Equipment/FGBuildGun.h"
#include "Camera/PlayerCameraManager.h"
#include "GameFramework/PlayerController.h"
#include "Buildables/RMBuildableRoad.h"
#include "Buildables/RMBuildableFence.h"
#include "Buildables/RMBuildableGantry.h"
#include "Buildables/RMBuildableCurvedBeam.h"
#include "Holograms/RMBeamSnap.h"
#include "FGBuildableBeam.h"
#include "Buildables/FGBuildablePowerPole.h"
#include "Hologram/FGHologram.h"
#include "Hologram/FGBuildableHologram.h"
#include "Hologram/FGPowerPoleHologram.h"
#include "Hologram/FGFloodlightHologram.h"
#include "Hologram/FGRailroadTrackHologram.h"
#include "Hologram/FGVehiclePathSegmentHologram.h"
#include "Patching/NativeHookManager.h"
#include "Components/SplineComponent.h"
#include "Components/SplineMeshComponent.h"
#include "Engine/World.h"
#include "Engine/OverlapResult.h"
#include "EngineUtils.h"
#include "FGInventoryComponent.h"
#include "FGCharacterPlayer.h"
#include "FGConstructDisqualifier.h"
#include "FGRailroadTrackConnectionComponent.h"
#include "FGRailroadSubsystem.h"
#include "Buildables/FGBuildableRailroadTrack.h"
#include "Algo/Reverse.h"
#include "UObject/UnrealType.h"
#include "WheeledVehicles/FGVehiclePathSegment.h"
#include "WheeledVehicles/FGVehiclePathNode.h"
#include "Buildables/RMBuildableTunnel.h"
#include "Buildables/RMBuildableIntersection.h"
#include "Buildables/FGBuildableFoundation.h"
#include "Hologram/FGFoundationHologram.h"
#include "Hologram/FGWallHologram.h"
#include "Hologram/FGStackablePoleHologram.h"
#include "Hologram/FGPipelinePoleHologram.h"
#include "Buildables/FGBuildableWall.h"
#include "Hologram/FGStandaloneSignHologram.h"
#include "Hologram/FGSignPoleHologram.h"
#include "Hologram/FGBeamHologram.h"
#include "Hologram/FGWallAttachmentHologram.h"
#include "Hologram/FGCeilingLightHologram.h"
#include "Hologram/FGPowerPoleWallHologram.h"
#include "Hologram/FGPoleHologram.h"
#include "Hologram/FGPillarHologram.h"
#include "FGBuildablePillar.h"
#include "Hologram/FGConveyorBeltHologram.h"
#include "Hologram/FGWireHologram.h"
#include "FGFactoryConnectionComponent.h"
#include "HAL/IConsoleManager.h"
#include "Buildables/RMBuildableFence.h"
#include "Components/StaticMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "HAL/PlatformTime.h"
#include "Containers/Ticker.h"
#include "HAL/IConsoleManager.h"
#include "TimerManager.h"

namespace
{
	/** Reads the protected snap-to-guidelines flag (set while the snap key is held). */
	struct FRMSnapAccess : public AFGHologram
	{
		/** Adds a surface class the hologram takes (protected in the game). */
		static void AddHitClass(AFGHologram* Hologram, UClass* Class)
		{
			static_cast<FRMSnapAccess*>(Hologram)->AddValidHitClass(Class);
		}
		static bool IsSnapHeld(const AFGHologram* Hologram)
		{
			return static_cast<const FRMSnapAccess*>(Hologram)->mSnapToGuideLines;
		}
		/** The player's scroll turn in degrees (protected in the game). */
		static float ScrollDegrees(const AFGHologram* Hologram)
		{
			return static_cast<const FRMSnapAccess*>(Hologram)->ApplyScrollRotationTo(0.f);
		}
	};

	enum class ESnapKind : uint8 { None, PowerPole, StreetLight, PathStart, Foundation, Sign, Wall };

	/** Correction between "facing" and the street light model's own forward axis (was 90 off in game). */
	constexpr float StreetLightYawOffset = -90.f;

	ESnapKind KindOf(const AFGHologram* Hologram)
	{
		const UClass* Build = Hologram ? Hologram->GetBuildClass().Get() : nullptr;
		if (!Build)
		{
			return ESnapKind::None;
		}
		if (Hologram->IsA<AFGStandaloneSignHologram>())
		{
			return ESnapKind::Sign;
		}
		if (Build->IsChildOf(AFGBuildablePowerPole::StaticClass()))
		{
			return ESnapKind::PowerPole;
		}
		if (Build->GetName().Contains(TEXT("StreetLight")))
		{
			return ESnapKind::StreetLight;
		}
		if (Hologram->IsA<AFGRailroadTrackHologram>() || Hologram->IsA<AFGVehiclePathSegmentHologram>())
		{
			return ESnapKind::PathStart;
		}
		if (Hologram->IsA<AFGFoundationHologram>() && Build->IsChildOf(AFGBuildableFoundation::StaticClass()))
		{
			return ESnapKind::Foundation; // foundations, frames and ramps (normal and inverted)
		}
		if (Hologram->IsA<AFGWallHologram>() && Build->IsChildOf(AFGBuildableWall::StaticClass()))
		{
			// Every wall (1.7.0): plain, ramp, inverted ramp, tilted, window, door, gate, conveyor and frame walls.
			const AFGBuildableWall* Wall = Cast<AFGBuildableWall>(Build->GetDefaultObject());
			if (Wall
				&& Wall->mWidth >= 100.f && Wall->mHeight >= 50.f)
			{
				return ESnapKind::Wall;
			}
		}
		return ESnapKind::None;
	}

	struct FFenceLinePoint
	{
		FVector Location;
		FVector Inward; // horizontal, towards the road centre
		float Distance = TNumericLimits<float>::Max();
	};

	/**
	 * Closest point on the edge of any nearby road (both sides), like the game's own edge snapping. Two roads
	 * side by side share an edge: both give the same point, facing opposite ways. Then the road you aim at
	 * wins (its edges count 1 m closer), and between near-equal points the one facing like last time stays,
	 * so a street light on a shared edge does not flicker between the two roads.
	 */
	bool FindFenceLinePoint(UWorld* World, const FVector& Aim, float MaxDistance, FFenceLinePoint& Out,
		const AActor* AimedRoad = nullptr, const FVector* PrevInward = nullptr)
	{
		TArray<ARMBuildableRoad*> Roads;
		TArray<ARMBuildableIntersection*> Intersections;
		RMRoadUtils::GatherNearby(World, Aim, MaxDistance + RM::FoundationSize * 2.f, Roads, &Intersections);
		bool bFound = false;
		float BestScore = TNumericLimits<float>::Max();
		auto Consider = [&](const FVector& P, const FVector& Inward, float Bias)
		{
			const float D = FVector::Dist(P, Aim);
			if (D > MaxDistance)
			{
				return;
			}
			float Score = D + Bias;
			if (PrevInward && !PrevInward->IsNearlyZero() && FVector::DotProduct(Inward, *PrevInward) > 0.f)
			{
				Score -= 10.f; // keep facing the same road unless another is clearly closer
			}
			if (Score < BestScore)
			{
				BestScore = Score;
				Out.Location = P;
				Out.Inward = Inward;
				Out.Distance = D;
				bFound = true;
			}
		};
		// Intersection curbs too (1.7.0): every 25 cm along each curb edge (not the road mouths), facing into the junction.
		for (ARMBuildableIntersection* X : Intersections)
		{
			TArray<FVector> Ring;
			TArray<bool> IsMouth;
			if (!X->GetWorldOutline(Ring, IsMouth))
			{
				continue;
			}
			const int32 N = Ring.Num();
			float Area = 0.f;
			for (int32 K = 0; K < N; ++K)
			{
				Area += Ring[K].X * Ring[(K + 1) % N].Y - Ring[(K + 1) % N].X * Ring[K].Y;
			}
			const float OutSign = Area >= 0.f ? 1.f : -1.f;
			const float Bias = X == AimedRoad ? -100.f : 0.f;
			for (int32 K = 0; K < N; ++K)
			{
				if (IsMouth.IsValidIndex(K) && IsMouth[K])
				{
					continue;
				}
				const FVector A = Ring[K];
				const FVector B = Ring[(K + 1) % N];
				const FVector Edge = B - A;
				const FVector Inward = -(FVector(Edge.Y, -Edge.X, 0.f) * OutSign).GetSafeNormal();
				if (Inward.IsNearlyZero())
				{
					continue;
				}
				const int32 Steps = FMath::Max(1, FMath::CeilToInt(float(Edge.Size()) / 25.f));
				for (int32 I = 0; I < Steps; ++I)
				{
					Consider(FMath::Lerp(A, B, float(I) / Steps), Inward, Bias);
				}
			}
		}
		for (ARMBuildableRoad* Road : Roads)
		{
			TArray<FRMFrame> Frames;
			Road->GetWorldFrames(Frames, 25.f);
			const float Offset = Road->GetRoadWidth() * 0.5f; // exactly on the road edge
			const float Bias = Road == AimedRoad ? -100.f : 0.f;
			for (const FRMFrame& F : Frames)
			{
				for (float Side : { 1.f, -1.f })
				{
					const FVector P = F.Pos + F.Right * (Offset * Side);
					const float D = FVector::Dist(P, Aim);
					if (D > MaxDistance)
					{
						continue;
					}
					const FVector Inward = -F.Right * Side;
					float Score = D + Bias;
					if (PrevInward && !PrevInward->IsNearlyZero() && FVector::DotProduct(Inward, *PrevInward) > 0.f)
					{
						Score -= 10.f; // keep facing the same road unless another is clearly closer
					}
					if (Score < BestScore)
					{
						BestScore = Score;
						Out.Location = P;
						Out.Inward = Inward;
						Out.Distance = D;
						bFound = true;
					}
				}
			}
		}
		return bFound;
	}

	/** Street light facing; scrolling flips it. Per hologram, reset when the hologram goes away. */
	struct FLightState
	{
		int32 LastScroll = 0;
		bool bFacingAway = false;
		FVector LastInward = FVector::ZeroVector; // the road edge it faced last time (no flicker on shared edges)
	};
	TMap<TWeakObjectPtr<const AFGHologram>, FLightState> GLightStates;


	// --- Path / track alignment at road ends ------------------------------------------------------

	FHitResult MoveHit(const FHitResult& Hit, const FVector& Location);

	/**
	 * Vehicle paths snapped to a road-end point run along the road, like they do when snapping to
	 * another path's node: the hologram keeps its start and end directions in mStartPointExitDirection
	 * and mEndPointEntryDirection (with mUseCustomEndRotation), so those are written directly.
	 * Scrolling while snapped flips the direction 180 instead of turning it.
	 */
	struct FPathState
	{
		TWeakObjectPtr<const UObject> Owner; // road or intersection of the snapped end
		int32 EndIndex = -1;
		bool bStartStep = true;
		bool bFlipped = false;
		bool bSetCustomEnd = false;
		FVector StartDir = FVector::ZeroVector; // last aligned start direction, kept through the click
		int32 SavedScroll = 0;                  // the player's scroll before we steered the end
		float EndYawOffset = 0.f;               // learned: 0 or 180 between scroll heading and travel
		bool bEndOffsetLearned = false;
		int32 EndTrim = 0;                      // learned: whole degrees the game's heading is off
		bool bLaneMode = false;                 // one-click lane path: we put the hologram in its end step
		// One-click lane path / track last laid out (road section, flip, when): unchanged = nothing to redo.
		int32 LaneSection = -1;
		bool bLaneFlipDone = false;
		double LaneTime = 0.0;
	};

	/**
	 * The section of a road a distance along it falls in (long roads: equal sections of at most 100 m,
	 * the same as ARMBuildableSpline::GetSectionRange). Length: the road's length from its frames.
	 */
	int32 LaneSectionAt(float Length, float Along, float& OutFrom, float& OutTo)
	{
		const int32 Sections = Length > ARMBuildableSpline::SingleSectionMax ? FMath::CeilToInt(Length / ARMBuildableSpline::SectionLength) : 1;
		const float Each = Length / Sections;
		const int32 Section = FMath::Clamp(FMath::FloorToInt(Along / FMath::Max(Each, 1.f)), 0, Sections - 1);
		OutFrom = Section * Each;
		OutTo = Section == Sections - 1 ? Length : OutFrom + Each;
		return Section;
	}

	/** A road frame at a distance along it (interpolated between the sampled frames). */
	FRMFrame LaneFrameAt(const TArray<FRMFrame>& Frames, float D)
	{
		int32 Seg = 0;
		while (Seg + 2 < Frames.Num() && Frames[Seg + 1].Dist < D)
		{
			++Seg;
		}
		const FRMFrame& Fa = Frames[Seg];
		const FRMFrame& Fb = Frames[Seg + 1];
		const float T = Fb.Dist > Fa.Dist ? FMath::Clamp((D - Fa.Dist) / (Fb.Dist - Fa.Dist), 0.f, 1.f) : 0.f;
		FRMFrame F = Fa;
		F.Pos = FMath::Lerp(Fa.Pos, Fb.Pos, T);
		F.Fwd = FMath::Lerp(Fa.Fwd, Fb.Fwd, T).GetSafeNormal();
		F.Right = FMath::Lerp(Fa.Right, Fb.Right, T).GetSafeNormal();
		F.Up = FMath::Lerp(Fa.Up, Fb.Up, T).GetSafeNormal();
		F.Dist = D;
		return F;
	}

	/** Forgets the long-road lane sections set up for a hologram (defined with them below). */
	void LaneSectionsRelease(const AFGHologram* H);

	/** Set while we place the hologram again ourselves, so our hook lets the game's code run. */
	bool GInPathReplace = false;
	TMap<TWeakObjectPtr<const AFGHologram>, FPathState> GPathStates;

	bool IsStartStep(AFGHologram* Hologram)
	{
		if (AFGRailroadTrackHologram* Rail = Cast<AFGRailroadTrackHologram>(Hologram))
		{
			return Rail->GetCurrentBuildStep() == ESplineHologramBuildStep::SHBS_FindStart;
		}
		FProperty* Prop = FindFProperty<FProperty>(Hologram->GetClass(), TEXT("mBuildStep"));
		if (FEnumProperty* Enum = CastField<FEnumProperty>(Prop))
		{
			return Enum->GetUnderlyingProperty()->GetUnsignedIntPropertyValue(Enum->ContainerPtrToValuePtr<void>(Hologram)) == 0;
		}
		if (FByteProperty* Byte = CastField<FByteProperty>(Prop))
		{
			return Byte->GetPropertyValue_InContainer(Hologram) == 0;
		}
		return true;
	}

	/** Vehicle path hologram build step (0 = start point, 1 = end point). */
	void SetBuildStep(AFGHologram* Hologram, uint8 Step)
	{
		FProperty* Prop = FindFProperty<FProperty>(Hologram->GetClass(), TEXT("mBuildStep"));
		if (FEnumProperty* Enum = CastField<FEnumProperty>(Prop))
		{
			Enum->GetUnderlyingProperty()->SetIntPropertyValue(Enum->ContainerPtrToValuePtr<void>(Hologram), static_cast<int64>(Step));
		}
		else if (FByteProperty* Byte = CastField<FByteProperty>(Prop))
		{
			Byte->SetPropertyValue_InContainer(Hologram, Step);
		}
	}

	void SetBoolField(UObject* Object, const TCHAR* Name, bool bValue)
	{
		if (FBoolProperty* Prop = FindFProperty<FBoolProperty>(Object->GetClass(), Name))
		{
			Prop->SetPropertyValue_InContainer(Object, bValue);
		}
	}

	FVector* VectorField(UObject* Object, const TCHAR* Name)
	{
		FStructProperty* Prop = FindFProperty<FStructProperty>(Object->GetClass(), Name);
		return Prop && Prop->Struct == TBaseStructure<FVector>::Get() ? Prop->ContainerPtrToValuePtr<FVector>(Object) : nullptr;
	}

	/** Protected vehicle path hologram functions that rebuild its spline and redraw it. */
	struct FRMPathAccess : public AFGVehiclePathSegmentHologram
	{
		static void Redraw(AFGVehiclePathSegmentHologram* Path)
		{
			FRMPathAccess* Self = static_cast<FRMPathAccess*>(Path);
			Self->RouteHologramSpline();
			Self->UpdateHologramVisualState();
			Self->UpdatePathVisualizationHandle();
		}

		/** The game's own "snap this end to that node": joins the new path to the existing network. */
		static bool SnapToNode(AFGVehiclePathSegmentHologram* Path, AFGVehiclePathNode* Node)
		{
			return Node && static_cast<FRMPathAccess*>(Path)->TrySnapToPathNode(Node);
		}

		/** Removes the path meshes drawn in the end step (the start step never touches them). */
		static void RemovePathMeshes(AFGVehiclePathSegmentHologram* Path)
		{
			FRMPathAccess* Self = static_cast<FRMPathAccess*>(Path);
			for (USplineMeshComponent* Mesh : Self->mSplineMeshComponents)
			{
				if (Mesh)
				{
					Mesh->DestroyComponent();
				}
			}
			Self->mSplineMeshComponents.Empty();
		}
	};

	/** Writes a vehicle path hologram's spline points (world space in) and has the game redraw it. */
	void SetPathSplineWorld(AFGHologram* Hologram, const TArray<FVector>& Points, const TArray<FVector>& Tangents)
	{
		FArrayProperty* Data = FindFProperty<FArrayProperty>(Hologram->GetClass(), TEXT("mSplineData"));
		if (!Data)
		{
			return;
		}
		TArray<FSplinePointData>* Array = Data->ContainerPtrToValuePtr<TArray<FSplinePointData>>(Hologram);
		const FTransform T = Hologram->GetActorTransform();
		Array->Reset();
		for (int32 I = 0; I < Points.Num(); ++I)
		{
			FSplinePointData P;
			P.Location = T.InverseTransformPosition(Points[I]);
			P.ArriveTangent = T.InverseTransformVector(Tangents[I]);
			P.LeaveTangent = P.ArriveTangent;
			Array->Add(P);
		}
		// Protected UFUNCTION: called through reflection; rebuilds the spline and its visuals.
		if (UFunction* Rebuild = Hologram->FindFunction(TEXT("OnRep_SplineData")))
		{
			Hologram->ProcessEvent(Rebuild, nullptr);
		}
	}

	/** Protected rail hologram members: its spline points and the update that rebuilds the preview. */
	struct FRMRailAccess : public AFGRailroadTrackHologram
	{
		/**
		 * Gives the spline point at the start (or end) the road's slope: the horizontal direction the
		 * game chose stays, only the height part of the tangents changes. Then the preview, spline and
		 * clearance are rebuilt from the edited points (the built track uses the same points).
		 */
		static void ApplySlope(AFGRailroadTrackHologram* Rail, bool bAtStart, float Slope)
		{
			FRMRailAccess* Self = static_cast<FRMRailAccess*>(Rail);
			if (Self->mSplineData.Num() < 2)
			{
				return;
			}
			FSplinePointData& P = bAtStart ? Self->mSplineData[0] : Self->mSplineData.Last();
			auto Tilt = [Slope](FVector& T)
			{
				const float Flat = FVector(T.X, T.Y, 0.f).Size();
				T.Z = Flat * Slope;
			};
			Tilt(P.ArriveTangent);
			Tilt(P.LeaveTangent);
			Self->UpdateSplineComponent();
			Self->UpdateClearanceData();
			Redraw(Rail);
		}

		/** Replaces the track's spline points (world space in) and rebuilds preview and clearance. */
		static void SetSplineWorld(AFGRailroadTrackHologram* Rail, const TArray<FVector>& Points, const TArray<FVector>& Tangents)
		{
			FRMRailAccess* Self = static_cast<FRMRailAccess*>(Rail);
			const FTransform T = Rail->GetActorTransform();
			Self->mSplineData.Reset();
			for (int32 I = 0; I < Points.Num(); ++I)
			{
				FSplinePointData P;
				P.Location = T.InverseTransformPosition(Points[I]);
				P.ArriveTangent = T.InverseTransformVector(Tangents[I]);
				P.LeaveTangent = P.ArriveTangent;
				Self->mSplineData.Add(P);
			}
			// The game's track meshes are laid along the spline component by distance; a closed loop
			// or a stale distance table would wrap them back around like a ring.
			if (USplineComponent* Spline = Self->mSplineComponent)
			{
				Spline->SetClosedLoop(false, false);
			}
			Self->UpdateSplineComponent();
			if (USplineComponent* Spline = Self->mSplineComponent)
			{
				Spline->SetClosedLoop(false, false);
				Spline->UpdateSpline();
			}
			Self->UpdateClearanceData();
			Redraw(Rail);
		}

		/** Rebuilds what is drawn from the spline points (protected UFUNCTION, through reflection). */
		static void Redraw(AFGRailroadTrackHologram* Rail)
		{
			if (UFunction* Rebuild = Rail->FindFunction(TEXT("OnRep_SplineData")))
			{
				Rail->ProcessEvent(Rebuild, nullptr);
			}
		}

		/** Back to the start step: drop the lane track's snapped connections. */
		static void ResetToStart(AFGRailroadTrackHologram* Rail)
		{
			FRMRailAccess* Self = static_cast<FRMRailAccess*>(Rail);
			Self->mBuildStep = ESplineHologramBuildStep::SHBS_FindStart;
		}
	};


	/** Sets one of the rail hologram's snapped connection slots (0 = start, 1 = end); private, by reflection. */
	void SetRailSnappedConnection(AFGHologram* Hologram, int32 Index, UFGRailroadTrackConnectionComponent* Connection)
	{
		FObjectPropertyBase* Prop = FindFProperty<FObjectPropertyBase>(Hologram->GetClass(), TEXT("mSnappedConnectionComponents"));
		if (Prop && Index < Prop->ArrayDim)
		{
			Prop->SetObjectPropertyValue(Prop->ContainerPtrToValuePtr<void>(Hologram, Index), Connection);
		}
	}

	/** Left the road-end snap points: give the end direction back to the game. */
	void ReleasePathSnap(AFGHologram* Hologram)
	{
		if (FPathState* State = GPathStates.Find(Hologram))
		{
			if (State->bSetCustomEnd)
			{
				SetBoolField(Hologram, TEXT("mUseCustomEndRotation"), false);
				Hologram->SetScrollRotateValue(State->SavedScroll);
			}
			if (State->bLaneMode)
			{
				// The player never clicked a start: back to the start step, and drop the lane path the
				// game is still drawing (otherwise it stays on screen next to the normal hologram).
				SetBuildStep(Hologram, 0);
				SetBoolField(Hologram, TEXT("mUseCustomEndRotation"), false);
				if (AFGRailroadTrackHologram* Rail = Cast<AFGRailroadTrackHologram>(Hologram))
				{
					FRMRailAccess::ResetToStart(Rail);
					SetRailSnappedConnection(Hologram, 0, nullptr);
					SetRailSnappedConnection(Hologram, 1, nullptr);
					// Replace the lane track with a short stub so nothing of it stays on screen.
					const FVector P = Rail->GetActorLocation();
					const FVector F = Rail->GetActorForwardVector() * 100.f;
					FRMRailAccess::SetSplineWorld(Rail, { P, P + F }, { F, F });
				}
				if (AFGVehiclePathSegmentHologram* Path = Cast<AFGVehiclePathSegmentHologram>(Hologram))
				{
					// Remove the lane path's meshes, then let the game redraw its start-step look.
					FRMPathAccess::RemovePathMeshes(Path);
					FRMPathAccess::Redraw(Path);
				}
			}
			GPathStates.Remove(Hologram);
		}
	}

	/** Height (cm) path/rail snap points sit above the asphalt. */
	constexpr float PathSnapLift = 10.f;

	/** How far (cm) snap points move onto the road at a free end that drops off. */
	constexpr float PathEndInset = 500.f;

	/** True if there is something to drive on just beyond a road end (within 1.5 m below its top). */
	bool HasFloorBeyond(UWorld* World, const FVector& EndPoint, const FVector& Outward)
	{
		if (!World)
		{
			return false;
		}
		const FVector Flat = FVector(Outward.X, Outward.Y, 0.f).GetSafeNormal();
		for (const float Ahead : { 150.f, 400.f })
		{
			const FVector From = EndPoint + Flat * Ahead + FVector(0.f, 0.f, 100.f);
			const FVector To = From - FVector(0.f, 0.f, 250.f);
			FHitResult Hit;
			if (!World->LineTraceSingleByChannel(Hit, From, To, ECC_Visibility))
			{
				return false;
			}
		}
		return true;
	}

	/**
	 * True if an existing vehicle path (for path holograms) or railway track (for track holograms)
	 * is within 4 m: then the game's own snapping to it takes priority over road snap points.
	 */
	bool HasVanillaSnapNear(AFGHologram* Hologram, const FVector& Location)
	{
		UWorld* World = Hologram ? Hologram->GetWorld() : nullptr;
		if (!World)
		{
			return false;
		}
		const bool bRail = Hologram->IsA<AFGRailroadTrackHologram>();
		TArray<FOverlapResult> Overlaps;
		FCollisionQueryParams Params(SCENE_QUERY_STAT(RMVanillaSnapNear), false, Hologram);
		World->OverlapMultiByObjectType(Overlaps, Location, FQuat::Identity,
			FCollisionObjectQueryParams(FCollisionObjectQueryParams::AllObjects), FCollisionShape::MakeSphere(400.f), Params);
		for (const FOverlapResult& O : Overlaps)
		{
			const AActor* A = O.GetActor();
			if (!A || A->IsA<AFGHologram>())
			{
				continue;
			}
			if (bRail ? A->IsA<AFGBuildableRailroadTrack>() : (A->IsA<AFGVehiclePathSegment>() || A->IsA<AFGVehiclePathNode>()))
			{
				return true;
			}
		}
		return false;
	}

	/** Rise per horizontal distance of a road end, in its outward direction (0 for intersection mouths). */
	float RoadSlope(const FRMRoadEndRef& End)
	{
		const float Flat = FVector(End.Outward.X, End.Outward.Y, 0.f).Size();
		return Flat > KINDA_SMALL_NUMBER ? End.Outward.Z / Flat : 0.f;
	}


	/**
	 * Rail track on a road-end snap point. The track's start direction (and its end direction once
	 * custom end rotation is on) is the scroll value used as a world heading, rounded to the rotation
	 * step (seen in the log), so the scroll is set to the road's heading; the step is 1 degree here
	 * (GetRotationStep hook). Start: along the road the way you look. End: the way the track travels.
	 */
	template <typename TScope, typename THologram>
	void PlaceRail(TScope& Scope, THologram* Hologram, const FHitResult& Hit, const FHitResult& Placed, const FRMRoadEndRef& End, const FVector& Axis)
	{
		const UObject* Owner = End.Road ? static_cast<const UObject*>(End.Road) : static_cast<const UObject*>(End.Intersection);
		const bool bStart = IsStartStep(Hologram);
		FPathState& State = GPathStates.FindOrAdd(Hologram);
		if (State.Owner.Get() != Owner || State.EndIndex != End.EndIndex || State.bStartStep != bStart)
		{
			State.bFlipped = false;
		}
		State.Owner = Owner;
		State.EndIndex = End.EndIndex;
		State.bStartStep = bStart;
		if (!State.bSetCustomEnd)
		{
			State.SavedScroll = Hologram->GetScrollRotateValue();
			State.bSetCustomEnd = true; // "we changed the scroll"; undone in ReleasePathSnap
		}

		FVector Dir;
		if (bStart)
		{
			const FVector View = Hit.TraceEnd - Hit.TraceStart;
			Dir = FVector::DotProduct(View, Axis) >= 0.f ? Axis : -Axis;
		}
		else
		{
			const FVector* StartField = VectorField(Hologram, TEXT("mSnappedStartLocation"));
			const FVector Start = StartField && !StartField->IsNearlyZero() ? *StartField : Hologram->GetActorLocation();
			Dir = FVector::DotProduct(Placed.Location - Start, Axis) >= 0.f ? Axis : -Axis;
			SetBoolField(Hologram, TEXT("mUseCustomEndRotation"), true);
		}
		if (State.bFlipped)
		{
			Dir = -Dir;
		}
		Hologram->SetScrollRotateValue(FMath::RoundToInt(Dir.Rotation().Yaw));
		Scope(Hologram, Placed);

		// The road's slope at this end, along the direction the track travels: the game only turns
		// the track by heading, so the height part is added to its spline point afterwards. At the
		// start it is also kept in mHitTangent, which the game copies when the start is clicked.
		const float Slope = RoadSlope(End) * (FVector::DotProduct(Dir, Axis) >= 0.f ? 1.f : -1.f);
		if (AFGRailroadTrackHologram* Rail = Cast<AFGRailroadTrackHologram>(Hologram))
		{
			FRMRailAccess::ApplySlope(Rail, bStart, Slope);
			if (bStart)
			{
				if (FVector* HitTangent = VectorField(Hologram, TEXT("mHitTangent")))
				{
					const FVector Flat = FVector(HitTangent->X, HitTangent->Y, 0.f);
					*HitTangent = (Flat + FVector(0.f, 0.f, Flat.Size() * Slope)).GetSafeNormal() * FMath::Max(HitTangent->Size(), 1.f);
				}
			}
		}
	}

	/** Travel direction at the end of the path hologram's own (unprojected) spline. */
	bool GetPathEndDirection(AFGHologram* Hologram, FVector& OutDir)
	{
		TInlineComponentArray<USplineComponent*> Splines(Hologram);
		USplineComponent* Use = nullptr;
		for (USplineComponent* S : Splines)
		{
			if (S && S->GetNumberOfSplinePoints() >= 2 && (!Use || S->GetName().Contains(TEXT("Temp"))))
			{
				Use = S;
			}
		}
		if (!Use)
		{
			return false;
		}
		OutDir = Use->GetDirectionAtSplinePoint(Use->GetNumberOfSplinePoints() - 1, ESplineCoordinateSpace::World);
		OutDir.Z = 0.f;
		return OutDir.Normalize();
	}

	/**
	 * Path end on a road-end snap point. With the game's custom end rotation on, the end direction is
	 * the scroll value used as a world heading (seen in the log: scroll 0 = +X), so the scroll is set
	 * to the road's heading; the result is checked and turned 180 once if it arrives backwards.
	 */
	template <typename TPlace, typename THologram>
	void PlacePathEnd(TPlace&& Place, THologram* Hologram, const FHitResult& Placed, const FVector& Start, const FVector& Axis, FPathState& State)
	{
		if (!State.bSetCustomEnd)
		{
			State.SavedScroll = Hologram->GetScrollRotateValue();
			State.bSetCustomEnd = true;
		}
		FVector Travel = FVector::DotProduct(Placed.Location - Start, Axis) >= 0.f ? Axis : -Axis;
		if (State.bFlipped)
		{
			Travel = -Travel;
		}
		const float WantYaw = Travel.Rotation().Yaw;
		SetBoolField(Hologram, TEXT("mUseCustomEndRotation"), true);
		const float Heading = FRotator::NormalizeAxis(WantYaw + State.EndYawOffset);
		Hologram->SetScrollRotateValue(FMath::RoundToInt(Heading) + State.EndTrim);
		Place(Placed);

		// Fine trim: compare the heading the game actually used with the one wanted (whole degrees,
		// the rotation step is 1 here, see the GetRotationStep hook).
		if (const FVector* Entry = VectorField(Hologram, TEXT("mEndPointEntryDirection")))
		{
			const float Err = FMath::FindDeltaAngleDegrees(Heading, Entry->Rotation().Yaw);
			if (FMath::Abs(Err) > 0.6f && FMath::Abs(Err) < 30.f)
			{
				State.EndTrim -= FMath::RoundToInt(Err);
				State.EndTrim = FMath::Clamp(State.EndTrim, -20, 20);
			}
		}

		FVector Have;
		if (!State.bEndOffsetLearned && GetPathEndDirection(Hologram, Have))
		{
			State.bEndOffsetLearned = true;
		}
		else
		{
			return;
		}
		if (FVector::DotProduct(Have, Travel) < 0.f)
		{
			// Arrives backwards: the game's heading is the other way round. Learn it and redo.
			State.EndYawOffset = State.EndYawOffset == 0.f ? 180.f : 0.f;
			Hologram->SetScrollRotateValue(FMath::RoundToInt(FRotator::NormalizeAxis(WantYaw + State.EndYawOffset)));
			TGuardValue<bool> Guard(GInPathReplace, true);
			Hologram->SetHologramLocationAndRotation(Placed);
			UE_LOG(LogRoadMaker, Verbose, TEXT("Path end: heading offset now %.0f"), State.EndYawOffset);
		}
	}

	/** Turns the path's start arrow to the direction we set (it is only a visual). */
	void PointStartArrow(AFGHologram* Hologram, const FVector& Dir)
	{
		FObjectPropertyBase* Prop = FindFProperty<FObjectPropertyBase>(Hologram->GetClass(), TEXT("mDirectionalArrowComponent"));
		USceneComponent* Arrow = Prop ? Cast<USceneComponent>(Prop->GetObjectPropertyValue_InContainer(Hologram)) : nullptr;
		if (Arrow)
		{
			Arrow->SetWorldRotation(FRotator(0.f, Dir.Rotation().Yaw, 0.f));
		}
	}

	FHitResult MoveHit(const FHitResult& Hit, const FVector& Location)
	{
		FHitResult Moved = Hit;
		Moved.Location = Location;
		Moved.ImpactPoint = Location;
		Moved.Normal = FVector::UpVector;
		Moved.ImpactNormal = FVector::UpVector;
		return Moved;
	}

	/**
	 * Like MoveHit, but the trace itself also runs straight down through the point: the rail tool
	 * traces again from the hit's trace (seen in the log: its end landed under the crosshair, not on
	 * the point given), so the trace must lead to the point too.
	 */
	FHitResult MoveHitVertical(const FHitResult& Hit, const FVector& Location)
	{
		FHitResult Moved = MoveHit(Hit, Location);
		Moved.TraceStart = Location + FVector(0.f, 0.f, 300.f);
		Moved.TraceEnd = Location - FVector(0.f, 0.f, 300.f);
		Moved.Distance = 300.f;
		Moved.Time = 0.5f;
		return Moved;
	}

	/** Shared before-hook body; THologram is the hooked class, which the scope must be called with. */
	/**
	 * One-click lane path: holding the vehicle path and aiming at a lane of a road (before the first
	 * click), the hologram is placed along the whole lane, end to end, and one click builds it.
	 *  - Lane: 2-3 lane roads use the lane centre (between the edge lines), 1-lane roads the nearest
	 *    2 m point, the same points the road-end snapping uses.
	 *  - Direction: the road's build direction, unless a path on a neighbouring road already ends or
	 *    starts at one of the lane points: then this one continues that flow and joins its node.
	 *    Scroll flips it.
	 *  - Ends that drop off move 5 m onto the road (the game needs floor under the whole vehicle).
	 * The start is placed by the game's own code in its start step, then the hologram is switched to
	 * its end step and the end is placed like a road-end snap (heading through the scroll value).
	 */
	template <typename TScope, typename THologram>
	bool PlaceLanePath(TScope& Scope, THologram* Hologram, const FHitResult& Hit, ARMBuildableRoad* Road)
	{
		UWorld* World = Hologram->GetWorld();
		TArray<FRMFrame> Frames;
		Road->GetWorldFrames(Frames, 100.f);
		if (!World || Frames.Num() < 2)
		{
			return false;
		}

		// Lane under the cursor.
		int32 NearIdx = 0;
		float NearDist = TNumericLimits<float>::Max();
		for (int32 I = 0; I < Frames.Num(); ++I)
		{
			const float D = FVector::DistSquared(Frames[I].Pos, Hit.Location);
			if (D < NearDist)
			{
				NearDist = D;
				NearIdx = I;
			}
		}
		const float U = FVector::DotProduct(Hit.Location - Frames[NearIdx].Pos, Frames[NearIdx].Right);
		const float Width = Road->GetRoadWidth();
		const int32 Lanes = FMath::Clamp<int32>(Road->GetMarkings().Lanes, 1, 4);
		TArray<float> Offsets;
		if (Lanes <= 1)
		{
			const int32 Count = FMath::FloorToInt(Width * 0.5f / 200.f);
			for (int32 K = -Count; K <= Count; ++K)
			{
				Offsets.Add(K * 200.f);
			}
		}
		else
		{
			const float Inset = Road->GetMarkings().bEdgeLines ? Road->mEdgeLineInset : 0.f; // no side lines: full width
			const float Inner = FMath::Max(Width - 2.f * Inset, 1.f);
			for (int32 I = 0; I < Lanes; ++I)
			{
				Offsets.Add(-Width * 0.5f + Inset + Inner * (I + 0.5f) / Lanes);
			}
		}
		int32 Lane = 0;
		for (int32 I = 1; I < Offsets.Num(); ++I)
		{
			if (FMath::Abs(Offsets[I] - U) < FMath::Abs(Offsets[Lane] - U))
			{
				Lane = I;
			}
		}
		const float Off = Offsets[Lane];

		// Long roads: only the section under the aim (sections of at most 100 m, the same as the mesh);
		// each section's path ends where the next one starts, so they join section by section.
		float From = 0.f, To = Frames.Last().Dist;
		const int32 Section = LaneSectionAt(Frames.Last().Dist, Frames[NearIdx].Dist, From, To);
		To = FMath::Min(To, Frames.Last().Dist);

		// Laid out recently for this road, lane, section and direction: leave it (no work per frame).
		{
			const FPathState* Done = GPathStates.Find(Hologram);
			if (Done && Done->bLaneMode && Done->Owner.Get() == Road && Done->EndIndex == Lane && Done->LaneSection == Section
				&& Done->bLaneFlipDone == Done->bFlipped && FPlatformTime::Seconds() - Done->LaneTime < 0.5)
			{
				Scope.Cancel();
				return true;
			}
		}

		const FRMFrame F0 = LaneFrameAt(Frames, From);
		const FRMFrame FN = LaneFrameAt(Frames, To);
		FVector A = F0.Pos + F0.Right * Off;   // at the section start (road end 0 for the first)
		FVector B = FN.Pos + FN.Right * Off;   // at the section end (road end 1 for the last)
		bool bJoinedA = false, bJoinedB = false;

		// Existing paths at the lane points: continue their flow and use their nodes.
		int32 Suggest = 0; // +1: start->end of the road, -1: the other way
		AFGVehiclePathNode* NodeA = nullptr;
		AFGVehiclePathNode* NodeB = nullptr;
		auto NodeNear = [](AFGVehiclePathNode* Node, const FVector& P, FVector& Out, AFGVehiclePathNode*& OutNode)
		{
			if (Node && FVector::Dist(Node->GetActorLocation(), P) < 150.f)
			{
				Out = Node->GetActorLocation();
				OutNode = Node;
				return true;
			}
			return false;
		};
		for (TActorIterator<AFGVehiclePathSegment> It(World); It; ++It)
		{
			FVector Snap;
			if (!bJoinedA && NodeNear(It->GetEndNode(), A, Snap, NodeA))        { Suggest = Suggest ? Suggest : 1;  A = Snap; bJoinedA = true; }
			else if (!bJoinedA && NodeNear(It->GetStartNode(), A, Snap, NodeA)) { Suggest = Suggest ? Suggest : -1; A = Snap; bJoinedA = true; }
			if (!bJoinedB && NodeNear(It->GetStartNode(), B, Snap, NodeB))      { Suggest = Suggest ? Suggest : 1;  B = Snap; bJoinedB = true; }
			else if (!bJoinedB && NodeNear(It->GetEndNode(), B, Snap, NodeB))   { Suggest = Suggest ? Suggest : -1; B = Snap; bJoinedB = true; }
		}

		FPathState& State = GPathStates.FindOrAdd(Hologram);
		if (!State.bLaneMode || State.Owner.Get() != Road || State.EndIndex != Lane)
		{
			State.bFlipped = false; // new road or lane: start from the suggested direction
		}
		State.bLaneMode = true;
		State.Owner = Road;
		State.EndIndex = Lane;
		State.bStartStep = false;
		State.StartDir = FVector::ZeroVector;

		bool bForward = Suggest >= 0;
		if (State.bFlipped)
		{
			bForward = !bForward;
		}

		// The lane as road distance range: ends without a road or path joined and nothing to drive
		// on beyond them start 5 m onto the road (the game needs floor under the whole vehicle).
		const float Total = To - From;
		const bool bInset0 = From <= 1.f && !bJoinedA && !RMRoadUtils::IsEndOccupied(World, Road, 0) && !HasFloorBeyond(World, A, -F0.Fwd);
		const bool bInset1 = To >= Frames.Last().Dist - 1.f && !bJoinedB && !RMRoadUtils::IsEndOccupied(World, Road, 1) && !HasFloorBeyond(World, B, FN.Fwd);
		const float S0 = From + (bInset0 ? FMath::Min(PathEndInset, Total * 0.3f) : 0.f);
		const float S1 = To - (bInset1 ? FMath::Min(PathEndInset, Total * 0.3f) : 0.f);

		// Lane points every ~4 m along the road, following its curve exactly (the game's own path
		// would be a single curve between the ends and leave the lane on bends).
		int32 LaneSeg = 0; // the points go forward along the road: the search carries on from the last one
		auto LaneAt = [&Frames, Off, &LaneSeg](float D, FVector& OutPos, FVector& OutDir)
		{
			if (LaneSeg >= Frames.Num() - 1 || Frames[LaneSeg].Dist > D)
			{
				LaneSeg = 0;
			}
			int32& Seg = LaneSeg;
			while (Seg + 2 < Frames.Num() && Frames[Seg + 1].Dist < D)
			{
				++Seg;
			}
			const FRMFrame& Fa = Frames[Seg];
			const FRMFrame& Fb = Frames[Seg + 1];
			const float T = Fb.Dist > Fa.Dist ? FMath::Clamp((D - Fa.Dist) / (Fb.Dist - Fa.Dist), 0.f, 1.f) : 0.f;
			const FVector Right = FMath::Lerp(Fa.Right, Fb.Right, T).GetSafeNormal();
			OutPos = FMath::Lerp(Fa.Pos, Fb.Pos, T) + Right * Off;
			OutDir = FMath::Lerp(Fa.Fwd, Fb.Fwd, T).GetSafeNormal();
		};
		const int32 Keys = FMath::Max(1, FMath::CeilToInt((S1 - S0) / 400.f));
		TArray<FVector> Points, Dirs;
		for (int32 K = 0; K <= Keys; ++K)
		{
			FVector P, D;
			LaneAt(S0 + (S1 - S0) * K / Keys, P, D);
			Points.Add(P + FVector::UpVector * PathSnapLift);
			Dirs.Add(D);
		}
		if (bJoinedA)
		{
			Points[0] = A; // exactly on the existing path's node
		}
		if (bJoinedB)
		{
			Points.Last() = B;
		}
		TArray<FVector> Tangents;
		for (int32 K = 0; K < Points.Num(); ++K)
		{
			const FVector& Prev = Points[FMath::Max(K - 1, 0)];
			const FVector& Next = Points[FMath::Min(K + 1, Points.Num() - 1)];
			const float Span = FVector::Dist(Prev, Next) / (K == 0 || K == Points.Num() - 1 ? 1.f : 2.f);
			Tangents.Add(Dirs[K] * Span);
		}
		if (!bForward)
		{
			Algo::Reverse(Points);
			Algo::Reverse(Tangents);
			for (FVector& T : Tangents)
			{
				T = -T;
			}
		}
		const FVector StartP = Points[0];
		const FVector EndP = Points.Last();
		AFGVehiclePathNode* StartNode = bForward ? NodeA : NodeB;
		AFGVehiclePathNode* EndNode = bForward ? NodeB : NodeA;
		AFGVehiclePathSegmentHologram* Path = Cast<AFGVehiclePathSegmentHologram>(Hologram);
		const FVector StartDir = Tangents[0].GetSafeNormal();
		const FVector EndDir = Tangents.Last().GetSafeNormal();

		// Start: the game's own start step (so it can join an existing node there), then the end
		// step; finally the lane points replace the game's single curve, which is what gets built.
		SetBuildStep(Hologram, 0);
		Scope(Hologram, MoveHit(Hit, StartP));
		if (Path && StartNode)
		{
			FRMPathAccess::SnapToNode(Path, StartNode); // joins the existing path there
		}
		if (FVector* Exit = VectorField(Hologram, TEXT("mStartPointExitDirection")))
		{
			*Exit = StartDir;
		}
		SetBuildStep(Hologram, 1);
		const FVector AxisB = FVector(EndDir.X, EndDir.Y, 0.f).GetSafeNormal();
		const bool bWasFlipped = State.bFlipped;
		State.bFlipped = false; // the direction is already decided above
		PlacePathEnd([Hologram](const FHitResult& H)
			{
				TGuardValue<bool> Guard(GInPathReplace, true);
				Hologram->SetHologramLocationAndRotation(H);
			}, Hologram, MoveHit(Hit, EndP), EndP - AxisB * 100.f, AxisB, State);
		State.bFlipped = bWasFlipped;
		if (Path && EndNode)
		{
			FRMPathAccess::SnapToNode(Path, EndNode); // joins the existing path there
		}
		SetPathSplineWorld(Hologram, Points, Tangents);
		if (FPathState* Done = GPathStates.Find(Hologram))
		{
			Done->LaneSection = Section;
			Done->bLaneFlipDone = Done->bFlipped;
			Done->LaneTime = FPlatformTime::Seconds();
		}
		return true;
	}

	/**
	 * One-click lane tracks are switched off for now: the game's rail tool rebuilds its curve from its
	 * own rules every frame (end point and heading included), so the lane track looped or went off in
	 * another direction. Road-end snapping for tracks (alignment and slope) is unaffected.
	 */
	constexpr bool bEnableLaneTracks = true;

	/** Rail hologram spline step (ESplineHologramBuildStep: 0 = find start, 2 = place end). */
	void SetRailStep(AFGHologram* Hologram, uint8 Step)
	{
		SetBuildStep(Hologram, Step); // same property name (mBuildStep) on the spline hologram
	}


	/** A free track end (connection with nothing attached) within 1.5 m of a point. */
	UFGRailroadTrackConnectionComponent* FindFreeTrackEnd(UWorld* World, const FVector& Point)
	{
		for (TActorIterator<AFGBuildableRailroadTrack> It(World); It; ++It)
		{
			for (int32 C = 0; C < 2; ++C)
			{
				UFGRailroadTrackConnectionComponent* Conn = It->GetConnection(C);
				if (Conn && !Conn->IsConnected() && FVector::Dist(Conn->GetConnectorLocation(), Point) < 150.f)
				{
					return Conn;
				}
			}
		}
		return nullptr;
	}

	/**
	 * Sets a rail hologram up directly in its end step with the given track points. The rail tool's
	 * own placement is not run: each frame it writes its curve into only the first two spline points
	 * and leaves the rest (loops, invalid), and its post-placement re-route is skipped in this mode.
	 */
	void SetupRailDirect(AFGRailroadTrackHologram* Rail, const TArray<FVector>& Points, const TArray<FVector>& Tangents,
		UFGRailroadTrackConnectionComponent* StartConn, UFGRailroadTrackConnectionComponent* EndConn)
	{
		const FVector StartDir = Tangents[0].GetSafeNormal();
		const FVector EndDir = Tangents.Last().GetSafeNormal();
		Rail->SetActorLocationAndRotation(Points[0], FRotator::ZeroRotator);
		SetRailStep(Rail, 2);
		if (FVector* SnappedLoc = VectorField(Rail, TEXT("mSnappedStartLocation")))
		{
			*SnappedLoc = Points[0];
		}
		if (FVector* SnappedTan = VectorField(Rail, TEXT("mSnappedStartTangent")))
		{
			*SnappedTan = StartDir;
		}
		if (FVector* HitLoc = VectorField(Rail, TEXT("mHitLocation")))
		{
			*HitLoc = Points.Last();
		}
		// The rail tool's end tangent points out of the track end, against the travel direction.
		if (FVector* HitTan = VectorField(Rail, TEXT("mHitTangent")))
		{
			*HitTan = -EndDir;
		}
		SetBoolField(Rail, TEXT("mUseCustomEndRotation"), true);
		SetRailSnappedConnection(Rail, 0, StartConn);
		SetRailSnappedConnection(Rail, 1, EndConn);
		FRMRailAccess::SetSplineWorld(Rail, Points, Tangents);
	}

	/**
	 * One-click lane track (snap key held, before the first click): the rail hologram is laid along
	 * the whole lane, end to end, and one click builds it. Same lanes as vehicle paths; rails run both
	 * ways, so the direction only follows the road (scroll flips it). Free track ends at the lane ends
	 * are connected to. The start is placed by the game's own start step, then the hologram is put
	 * in its end step, the end placed, and the lane points replace the game's single curve.
	 */
	template <typename TScope, typename THologram>
	bool PlaceLaneTrack(TScope& Scope, THologram* Hologram, const FHitResult& Hit, ARMBuildableRoad* Road)
	{
		UWorld* World = Hologram->GetWorld();
		AFGRailroadTrackHologram* Rail = Cast<AFGRailroadTrackHologram>(Hologram);
		TArray<FRMFrame> Frames;
		Road->GetWorldFrames(Frames, 100.f);
		if (!World || !Rail || Frames.Num() < 2)
		{
			return false;
		}

		// Lane under the cursor (same rules as vehicle paths).
		int32 NearIdx = 0;
		float NearDist = TNumericLimits<float>::Max();
		for (int32 I = 0; I < Frames.Num(); ++I)
		{
			const float D = FVector::DistSquared(Frames[I].Pos, Hit.Location);
			if (D < NearDist)
			{
				NearDist = D;
				NearIdx = I;
			}
		}
		const float U = FVector::DotProduct(Hit.Location - Frames[NearIdx].Pos, Frames[NearIdx].Right);
		const float Width = Road->GetRoadWidth();
		const int32 Lanes = FMath::Clamp<int32>(Road->GetMarkings().Lanes, 1, 4);
		TArray<float> Offsets;
		if (Lanes <= 1)
		{
			const int32 Count = FMath::FloorToInt(Width * 0.5f / 200.f);
			for (int32 K = -Count; K <= Count; ++K)
			{
				Offsets.Add(K * 200.f);
			}
		}
		else
		{
			const float Inset = Road->GetMarkings().bEdgeLines ? Road->mEdgeLineInset : 0.f;
			const float Inner = FMath::Max(Width - 2.f * Inset, 1.f);
			for (int32 I = 0; I < Lanes; ++I)
			{
				Offsets.Add(-Width * 0.5f + Inset + Inner * (I + 0.5f) / Lanes);
			}
		}
		int32 Lane = 0;
		for (int32 I = 1; I < Offsets.Num(); ++I)
		{
			if (FMath::Abs(Offsets[I] - U) < FMath::Abs(Offsets[Lane] - U))
			{
				Lane = I;
			}
		}
		const float Off = Offsets[Lane];

		// Long roads: only the section under the aim (see PlaceLanePath).
		float From = 0.f, To = Frames.Last().Dist;
		const int32 Section = LaneSectionAt(Frames.Last().Dist, Frames[NearIdx].Dist, From, To);
		To = FMath::Min(To, Frames.Last().Dist);
		{
			const FPathState* Done = GPathStates.Find(Hologram);
			if (Done && Done->bLaneMode && Done->Owner.Get() == Road && Done->EndIndex == Lane && Done->LaneSection == Section
				&& Done->bLaneFlipDone == Done->bFlipped && FPlatformTime::Seconds() - Done->LaneTime < 0.5)
			{
				Scope.Cancel();
				return true;
			}
		}

		FPathState& State = GPathStates.FindOrAdd(Hologram);
		if (!State.bLaneMode || State.Owner.Get() != Road || State.EndIndex != Lane)
		{
			State.bFlipped = false;
		}
		if (!State.bLaneMode)
		{
			State.SavedScroll = Hologram->GetScrollRotateValue();
		}
		State.bLaneMode = true;
		State.bSetCustomEnd = true; // 1 degree rotation steps, scroll restored on leaving
		State.Owner = Road;
		State.EndIndex = Lane;
		State.bStartStep = false;

		// Lane points every ~4 m, right on the asphalt.
		const float Total = To - From;
		const int32 Keys = FMath::Max(1, FMath::CeilToInt(Total / 400.f));
		TArray<FVector> Points, Tangents;
		int32 Seg = 0; // the points go forward along the road: the search carries on from the last one
		for (int32 K = 0; K <= Keys; ++K)
		{
			const float D = From + Total * K / Keys;
			while (Seg + 2 < Frames.Num() && Frames[Seg + 1].Dist < D)
			{
				++Seg;
			}
			const FRMFrame& Fa = Frames[Seg];
			const FRMFrame& Fb = Frames[Seg + 1];
			const float T = Fb.Dist > Fa.Dist ? FMath::Clamp((D - Fa.Dist) / (Fb.Dist - Fa.Dist), 0.f, 1.f) : 0.f;
			const FVector Right = FMath::Lerp(Fa.Right, Fb.Right, T).GetSafeNormal();
			Points.Add(FMath::Lerp(Fa.Pos, Fb.Pos, T) + Right * Off);
			Tangents.Add(FMath::Lerp(Fa.Fwd, Fb.Fwd, T).GetSafeNormal());
		}
		for (int32 K = 0; K < Points.Num(); ++K)
		{
			const FVector& Prev = Points[FMath::Max(K - 1, 0)];
			const FVector& Next = Points[FMath::Min(K + 1, Points.Num() - 1)];
			Tangents[K] *= FVector::Dist(Prev, Next) / (K == 0 || K == Points.Num() - 1 ? 1.f : 2.f);
		}
		if (State.bFlipped)
		{
			Algo::Reverse(Points);
			Algo::Reverse(Tangents);
			for (FVector& T : Tangents)
			{
				T = -T;
			}
		}

		// Existing free track ends at the lane ends: start/end exactly there and connect.
		UFGRailroadTrackConnectionComponent* StartConn = FindFreeTrackEnd(World, Points[0]);
		UFGRailroadTrackConnectionComponent* EndConn = FindFreeTrackEnd(World, Points.Last());
		if (StartConn)
		{
			Points[0] = StartConn->GetConnectorLocation();
		}
		if (EndConn)
		{
			Points.Last() = EndConn->GetConnectorLocation();
		}
		Scope.Cancel(); // the rail tool's own placement is not run (see SetupRailDirect)
		SetupRailDirect(Rail, Points, Tangents, StartConn, EndConn);
		State.LaneSection = Section;
		State.bLaneFlipDone = State.bFlipped;
		State.LaneTime = FPlatformTime::Seconds();
		return true;
	}

	// --- Intersection connections (vehicle path / rail track + snap key, aiming at an intersection) ---

	/** Main and child holograms currently showing intersection connections. */
	TSet<TWeakObjectPtr<const AFGHologram>> GJunctionHolograms;

	/** A path end at an intersection end: arriving (a path ends there) or leaving (a path starts there). */
	struct FJunctionNode
	{
		AFGVehiclePathNode* Node = nullptr;
		FVector Location = FVector::ZeroVector;
		FVector Dir = FVector::ForwardVector; // travel direction, horizontal
		int32 Mouth = -1;
	};

	struct FJunctionLink
	{
		FJunctionNode In;
		FJunctionNode Out;
	};

	/** Child holograms used for the connections beyond the first, per parent hologram. */
	TMap<TWeakObjectPtr<const AFGHologram>, TArray<TWeakObjectPtr<AFGHologram>>> GJunctionChildren;

	/** Which connection the main hologram shows (moved to a valid one when it is not). */
	TMap<TWeakObjectPtr<const AFGHologram>, int32> GJunctionParentLink;

	/**
	 * The game checks every hologram's placement every frame; for 24 connection holograms that cost about
	 * 180 ms per frame (measured 2026-11-14). The connections beyond the main one do their real check once every
	 * JunctionCheckEvery frames (at most JunctionChecksPerFrame of them per frame); in between, their check is skipped
	 * (ValidatePlacementAndCost), so they keep their last result. They stay shown, so the click builds them as usual.
	 */
	struct FJunctionCheckMemo
	{
		uint64 Frame = 0;
		bool bChecked = false;
	};
	TMap<TWeakObjectPtr<const AFGHologram>, FJunctionCheckMemo> GJunctionCheckMemo;
	constexpr uint64 JunctionCheckEvery = 12;
	constexpr int32 JunctionChecksPerFrame = 2;

	/** Every sensible connection through an intersection: each arriving path to each leaving path on another end. */
	void FindJunctionLinks(UWorld* World, const ARMBuildableIntersection* X, TArray<FJunctionLink>& OutLinks)
	{
		OutLinks.Reset();
		TArray<FRMRoadEnd> Mouths;
		X->GetWorldEnds(Mouths);
		TArray<FJunctionNode> Ins, Outs;
		TSet<TPair<const AFGVehiclePathNode*, const AFGVehiclePathNode*>> Existing;

		auto MouthOf = [&Mouths](const FVector& P) -> int32
		{
			for (int32 M = 0; M < Mouths.Num(); ++M)
			{
				const FVector In = FVector(Mouths[M].Inward.X, Mouths[M].Inward.Y, 0.f).GetSafeNormal();
				const FVector Across = FVector::CrossProduct(FVector::UpVector, In);
				const FVector D = P - Mouths[M].Center;
				if (FMath::Abs(FVector::DotProduct(D, In)) < 300.f && FMath::Abs(FVector::DotProduct(D, Across)) < Mouths[M].Width * 0.5f + 100.f
					&& FMath::Abs(D.Z) < 400.f)
				{
					return M;
				}
			}
			return -1;
		};

		// Only paths with an end near the intersection matter (a cheap distance test before anything else).
		FVector Centre = FVector::ZeroVector;
		for (const FRMRoadEnd& M : Mouths)
		{
			Centre += M.Center;
		}
		Centre /= FMath::Max(1, Mouths.Num());
		float Reach = 0.f;
		for (const FRMRoadEnd& M : Mouths)
		{
			Reach = FMath::Max(Reach, FVector::Dist(Centre, M.Center) + M.Width * 0.5f);
		}
		const float ReachSq = FMath::Square(Reach + 600.f);

		for (TActorIterator<AFGVehiclePathSegment> It(World); It; ++It)
		{
			AFGVehiclePathNode* StartNode = It->GetStartNode();
			AFGVehiclePathNode* EndNode = It->GetEndNode();
			if (!StartNode || !EndNode
				|| (FVector::DistSquared(StartNode->GetActorLocation(), Centre) > ReachSq && FVector::DistSquared(EndNode->GetActorLocation(), Centre) > ReachSq))
			{
				continue;
			}
			USplineComponent* Spline = It->GetSplineComponent();
			if (!Spline || Spline->GetNumberOfSplinePoints() < 2)
			{
				continue;
			}
			Existing.Add(TPair<const AFGVehiclePathNode*, const AFGVehiclePathNode*>(StartNode, EndNode));
			const int32 Last = Spline->GetNumberOfSplinePoints() - 1;
			const FVector EndDir = Spline->GetDirectionAtSplinePoint(Last, ESplineCoordinateSpace::World).GetSafeNormal2D();
			const FVector StartDir = Spline->GetDirectionAtSplinePoint(0, ESplineCoordinateSpace::World).GetSafeNormal2D();
			const int32 EndMouth = MouthOf(EndNode->GetActorLocation());
			if (EndMouth >= 0 && FVector::DotProduct(EndDir, Mouths[EndMouth].Inward.GetSafeNormal2D()) > 0.5f)
			{
				Ins.Add({ EndNode, EndNode->GetActorLocation(), EndDir, EndMouth });   // arrives into the intersection
			}
			const int32 StartMouth = MouthOf(StartNode->GetActorLocation());
			if (StartMouth >= 0 && FVector::DotProduct(StartDir, Mouths[StartMouth].Inward.GetSafeNormal2D()) < -0.5f)
			{
				Outs.Add({ StartNode, StartNode->GetActorLocation(), StartDir, StartMouth }); // leaves the intersection
			}
		}
		for (const FJunctionNode& In : Ins)
		{
			for (const FJunctionNode& Out : Outs)
			{
				if (In.Mouth == Out.Mouth || In.Node == Out.Node
					|| Existing.Contains(TPair<const AFGVehiclePathNode*, const AFGVehiclePathNode*>(In.Node, Out.Node)))
				{
					continue; // no U-turns, no connection that is already built
				}
				OutLinks.Add({ In, Out });
				if (OutLinks.Num() >= 24)
				{
					return;
				}
			}
		}
	}

	/**
	 * Sets up a vehicle path hologram (main or child) for one connection, without its own placement
	 * input: start step at the arriving node, join it, end step at the leaving node, join it, and a
	 * smooth curve between them as the path's points. Placement calls go through the guard so our
	 * hook lets the game's code run.
	 */
	/**
	 * The connection's course over the intersection: the smooth curve between the two path ends, cut into
	 * points about every 4 m that are put back on the intersection's surface (keeping the paths' own height
	 * above it at the two ends), so a connection over a sloped or uneven intersection follows it instead of
	 * cutting through it.
	 */
	void FollowIntersectionSurface(const ARMBuildableIntersection* X, const TArray<FRMSplinePoint>& Curve,
		TArray<FVector>& OutPoints, TArray<FVector>& OutTangents)
	{
		OutPoints.Reset();
		OutTangents.Reset();
		const FVector P0 = Curve[0].Location, T0 = Curve[0].Tangent;
		const FVector P1 = Curve[1].Location, T1 = Curve[1].Tangent;
		UProceduralMeshComponent* SurfMesh = X ? X->GetProceduralMesh() : nullptr;
		auto SurfaceZ = [SurfMesh](const FVector& P, float& OutZ) -> bool
		{
			FHitResult H;
			FCollisionQueryParams Params(SCENE_QUERY_STAT(RMJunctionSurface), true);
			if (SurfMesh && SurfMesh->LineTraceComponent(H, P + FVector(0.f, 0.f, 600.f), P - FVector(0.f, 0.f, 600.f), Params))
			{
				OutZ = H.ImpactPoint.Z;
				return true;
			}
			return false;
		};
		const float LinkLength = FVector::Dist(P0, P1);
		const int32 SampleCount = FMath::Clamp(FMath::CeilToInt(LinkLength / 400.f), 1, 16);
		float StartSurfZ = P0.Z, EndSurfZ = P1.Z;
		const bool bStartOnSurface = SurfaceZ(P0, StartSurfZ);
		const bool bEndOnSurface = SurfaceZ(P1, EndSurfZ);
		const float StartAbove = bStartOnSurface ? P0.Z - StartSurfZ : 0.f;
		const float EndAbove = bEndOnSurface ? P1.Z - EndSurfZ : 0.f;
		for (int32 I = 0; I <= SampleCount; ++I)
		{
			const float A = static_cast<float>(I) / SampleCount;
			FVector P = FMath::CubicInterp(P0, T0, P1, T1, A);
			float Z;
			if (I > 0 && I < SampleCount && SurfaceZ(P, Z))
			{
				P.Z = Z + FMath::Lerp(StartAbove, EndAbove, A);
			}
			OutPoints.Add(I == 0 ? P0 : (I == SampleCount ? P1 : P));
		}
		// Tangents: the ends keep the curve's directions; inside, along the neighbours (Catmull-Rom).
		for (int32 I = 0; I <= SampleCount; ++I)
		{
			const float SegLen = I < SampleCount ? FVector::Dist(OutPoints[I], OutPoints[I + 1]) : FVector::Dist(OutPoints[I - 1], OutPoints[I]);
			if (I == 0)
			{
				OutTangents.Add(T0.GetSafeNormal() * SegLen);
			}
			else if (I == SampleCount)
			{
				OutTangents.Add(T1.GetSafeNormal() * SegLen);
			}
			else
			{
				OutTangents.Add((OutPoints[I + 1] - OutPoints[I - 1]) * 0.5f);
			}
		}
	}

	void SetupJunctionHologram(AFGVehiclePathSegmentHologram* H, const FHitResult& BaseHit, const FJunctionLink& Link, const ARMBuildableIntersection* X,
		TArray<FVector>* OutCourse = nullptr)
	{
		GJunctionCheckMemo.Remove(H); // moved: check it for real next time
		GJunctionHolograms.Add(H);
		FPathState& State = GPathStates.FindOrAdd(H);
		State.bLaneMode = true;
		State.bStartStep = false;
		State.StartDir = FVector::ZeroVector;

		TArray<FRMSplinePoint> Curve;
		RMGeometry::MakeFixedEnds(Link.In.Location, Link.In.Dir, Link.Out.Location, Link.Out.Dir, Curve);
		if (Curve.Num() < 2)
		{
			return;
		}
		auto PlaceGuarded = [H](const FHitResult& Hit)
		{
			TGuardValue<bool> Guard(GInPathReplace, true);
			H->SetHologramLocationAndRotation(Hit);
		};
		SetBuildStep(H, 0);
		PlaceGuarded(MoveHit(BaseHit, Link.In.Location));
		FRMPathAccess::SnapToNode(H, Link.In.Node);
		if (FVector* Exit = VectorField(H, TEXT("mStartPointExitDirection")))
		{
			*Exit = Link.In.Dir;
		}
		SetBuildStep(H, 1);
		const bool bWasFlipped = State.bFlipped;
		State.bFlipped = false;
		PlacePathEnd(PlaceGuarded, H, MoveHit(BaseHit, Link.Out.Location), Link.Out.Location - Link.Out.Dir * 100.f, Link.Out.Dir, State);
		State.bFlipped = bWasFlipped;
		FRMPathAccess::SnapToNode(H, Link.Out.Node);
		TArray<FVector> Points;
		TArray<FVector> Tangents;
		FollowIntersectionSurface(X, Curve, Points, Tangents);
		SetPathSplineWorld(H, Points, Tangents);
		if (OutCourse)
		{
			// The course drawn by the overlay: the same curve, finer (about every 1 m).
			OutCourse->Reset();
			for (int32 I = 0; I + 1 < Points.Num(); ++I)
			{
				const int32 Steps = FMath::Clamp(FMath::CeilToInt(FVector::Dist(Points[I], Points[I + 1]) / 100.f), 1, 16);
				for (int32 K = 0; K < Steps; ++K)
				{
					OutCourse->Add(FMath::CubicInterp(Points[I], Tangents[I], Points[I + 1], Tangents[I + 1], static_cast<float>(K) / Steps));
				}
			}
			OutCourse->Add(Points.Last());
		}
	}

	/** Protected hologram child lists: detaching a child so the main hologram no longer checks or builds it. */
	struct FRMChildAccess : public AFGHologram
	{
		static void Detach(AFGHologram* Parent, AFGHologram* Child)
		{
			FRMChildAccess* Self = static_cast<FRMChildAccess*>(Parent);
			Self->mChildren.Remove(Child);
			for (auto It = Self->mChildrenNameLookupMap.CreateIterator(); It; ++It)
			{
				if (It.Value() == Child)
				{
					It.RemoveCurrent();
				}
			}
			static_cast<FRMChildAccess*>(Child)->mParent = nullptr;
		}
	};


	/** Detaches and deletes one connection child. */
	void RemoveJunctionChild(AFGHologram* Parent, TWeakObjectPtr<AFGHologram>& Slot)
	{
		if (AFGHologram* Child = Slot.Get())
		{
			GJunctionHolograms.Remove(Child);
			FRMChildAccess::Detach(Parent, Child);
			GPathStates.Remove(Child);
			Child->Destroy();
		}
		Slot.Reset();
	}

	/** What the junction holograms were last set up for, so unchanged frames cost nothing. */
	struct FJunctionCache
	{
		TWeakObjectPtr<const ARMBuildableIntersection> Intersection;
		TArray<TPair<const void*, const void*>> Signature;
		double LastScan = 0.0;
		/** Per connection: its course and its (hidden) hologram, for the overlay. */
		TArray<TArray<FVector>> Courses;
		TArray<TWeakObjectPtr<AFGHologram>> LinkHolograms;
		/** Whether each connection could be built, from the last check of it (checked a few per frame). */
		TArray<bool> LinkOk;
		int32 NextCheck = 1;
	};
	TMap<TWeakObjectPtr<const AFGHologram>, FJunctionCache> GJunctionCache;

	/**
	 * The connections are drawn as thin lines (4 px, green = can be built, red = not), all in one light mesh,
	 * instead of showing 24 overlapping path holograms (measured 2026-11-14: about 5 fps with them shown, 40 with
	 * them hidden). The holograms stay, hidden, and still check and build the connections; the main one stays shown.
	 */
	TAutoConsoleVariable<int32> CVarJunctionHideChildren(TEXT("rm.JunctionHideChildren"), 0,
		TEXT("Unused (the connections must stay shown to be built); kept for the perf log line."));
	TAutoConsoleVariable<int32> CVarJunctionLines(TEXT("rm.JunctionLines"), 0,
		TEXT("Draw the intersection connections as thin green / red lines on top of their holograms."));
	TMap<TWeakObjectPtr<const AFGHologram>, TWeakObjectPtr<UProceduralMeshComponent>> GJunctionOverlays;

	/** True for a connection hologram that is not the main one (those are throttled). */
	bool IsJunctionChild(const AFGHologram* H)
	{
		if (!H || !GJunctionHolograms.Contains(H))
		{
			return false;
		}
		for (const auto& Pair : GJunctionChildren)
		{
			for (const TWeakObjectPtr<AFGHologram>& C : Pair.Value)
			{
				if (C.Get() == H)
				{
					return true;
				}
			}
		}
		return false;
	}

	/** When each overlay was last drawn: one not drawn for a moment (aim moved away, build gun put away) is removed. */
	TMap<TWeakObjectPtr<const AFGHologram>, double> GJunctionOverlayTime;

	void EnsureJunctionOverlaySweeper()
	{
		static bool bStarted = false;
		if (bStarted)
		{
			return;
		}
		bStarted = true;
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([](float)
		{
			const double Now = FPlatformTime::Seconds();
			for (auto It = GJunctionOverlays.CreateIterator(); It; ++It)
			{
				const double* Last = GJunctionOverlayTime.Find(It.Key());
				if (It.Key().IsValid() && Last && Now - *Last < 0.25)
				{
					continue;
				}
				if (UProceduralMeshComponent* Mesh = It.Value().Get())
				{
					AActor* Holder = Mesh->GetOwner();
					if (Holder && Holder->GetWorld() && !Holder->GetWorld()->bIsTearingDown)
					{
						Holder->Destroy();
					}
				}
				GJunctionOverlayTime.Remove(It.Key());
				It.RemoveCurrent();
			}
			return true;
		}));
	}


	void UpdateJunctionOverlay(AFGHologram* Parent, FJunctionCache& Cache)
	{
		UWorld* World = Parent ? Parent->GetWorld() : nullptr;
		APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
		if (!PC || !PC->PlayerCameraManager)
		{
			return;
		}
		if (!CVarJunctionLines.GetValueOnGameThread())
		{
			return; // lines off (2026-11-14: the holograms show the connections already)
		}
		EnsureJunctionOverlaySweeper();
		GJunctionOverlayTime.Add(Parent, FPlatformTime::Seconds());
		// On an actor of its own: a hologram paints all its meshes with the hologram material.
		UProceduralMeshComponent* Mesh = GJunctionOverlays.FindRef(Parent).Get();
		if (!Mesh)
		{
			FActorSpawnParameters Params;
			Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			Params.ObjectFlags |= RF_Transient;
			AActor* Holder = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, Params);
			if (!Holder)
			{
				return;
			}
			Mesh = NewObject<UProceduralMeshComponent>(Holder, TEXT("RMJunctionOverlay"));
			Holder->SetRootComponent(Mesh);
			Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Mesh->SetCastShadow(false);
			Mesh->RegisterComponent();
			GJunctionOverlays.Add(Parent, Mesh);
		}
		int32 ViewW = 0, ViewH = 0;
		PC->GetViewportSize(ViewW, ViewH);
		const FVector Camera = PC->PlayerCameraManager->GetCameraLocation();
		const float WorldPerPixel = 2.f * FMath::Tan(FMath::DegreesToRadians(PC->PlayerCameraManager->GetFOVAngle()) * 0.5f) / FMath::Max(ViewW, 1);
		const FVector Base = Camera; // vertices near the origin of the mesh: precise
		TArray<FVector> Vertices;
		TArray<int32> Triangles;
		TArray<FLinearColor> Colors;
		const FLinearColor Green(0.f, 1.f, 0.f);
		const FLinearColor Red(1.f, 0.05f, 0.05f);
		constexpr float Pixels = 4.f;
		// Log (on change) which connections cannot be built and why: the click is refused while any of them cannot.
		{
			static TMap<TWeakObjectPtr<const AFGHologram>, FString> GLastState;
			FString State = FString::Printf(TEXT("main can build %d;"), Parent->CanConstruct() ? 1 : 0);
			for (int32 L = 0; L < Cache.LinkHolograms.Num(); ++L)
			{
				const AFGHologram* H = Cache.LinkHolograms[L].Get();
				if (!H)
				{
					State += FString::Printf(TEXT(" %d gone;"), L);
					continue;
				}
				if (!Cache.LinkOk.IsValidIndex(L) || Cache.LinkOk[L])
				{
					continue;
				}
				TArray<TSubclassOf<UFGConstructDisqualifier>> Why;
				H->GetConstructDisqualifiers(Why);
				TArray<FString> Names;
				for (const TSubclassOf<UFGConstructDisqualifier>& D : Why)
				{
					Names.Add(D ? D->GetName() : TEXT("?"));
				}
				State += FString::Printf(TEXT(" %d red (%s%s%s);"), L, *FString::Join(Names, TEXT(", ")), H->IsHidden() ? TEXT(", hidden") : TEXT(""),
					H->IsDisabled() ? TEXT(", disabled") : TEXT(""));
			}
			FString& Last = GLastState.FindOrAdd(Parent);
			if (Last != State)
			{
				Last = State;
				UE_LOG(LogRoadMaker, Verbose, TEXT("RMJunctionState %d connections: %s"), Cache.LinkHolograms.Num(), *State);
			}
		}
		Cache.LinkOk.SetNum(Cache.LinkHolograms.Num());
		for (int32 L = 0; L < Cache.LinkHolograms.Num(); ++L)
		{
			const AFGHologram* H = Cache.LinkHolograms[L].Get();
			Cache.LinkOk[L] = H && H->CanConstruct();
		}
		for (int32 L = 0; L < Cache.Courses.Num(); ++L)
		{
			const AFGHologram* H = Cache.LinkHolograms.IsValidIndex(L) ? Cache.LinkHolograms[L].Get() : nullptr;
			const FLinearColor Color = H && Cache.LinkOk.IsValidIndex(L) && Cache.LinkOk[L] ? Green : Red;
			const TArray<FVector>& C = Cache.Courses[L];
			for (int32 I = 0; I + 1 < C.Num(); ++I)
			{
				FVector A = C[I] + FVector(0.f, 0.f, 15.f);
				FVector B = C[I + 1] + FVector(0.f, 0.f, 15.f);
				const FVector Dir = (B - A).GetSafeNormal();
				const float HA = Pixels * WorldPerPixel * FMath::Max(FVector::Dist(A, Camera), 10.f) * 0.5f;
				const float HB = Pixels * WorldPerPixel * FMath::Max(FVector::Dist(B, Camera), 10.f) * 0.5f;
				const FVector SA = FVector::CrossProduct(Dir, Camera - A).GetSafeNormal();
				const FVector SB = FVector::CrossProduct(Dir, Camera - B).GetSafeNormal();
				const int32 V = Vertices.Num();
				for (const FVector& P : { A - SA * HA, A + SA * HA, B + SB * HB, B - SB * HB })
				{
					Vertices.Add(P - Base);
					Colors.Add(Color);
				}
				Triangles.Append({ V, V + 1, V + 2, V, V + 2, V + 3 });
			}
		}
		Mesh->SetWorldLocation(Base);
		Mesh->CreateMeshSection_LinearColor(0, Vertices, Triangles, TArray<FVector>(), TArray<FVector2D>(), Colors, TArray<FProcMeshTangent>(), false);
		static UMaterialInterface* Material = [] { UMaterialInterface* M = LoadObject<UMaterialInterface>(nullptr, TEXT("/RoadMaker/Materials/M_RM_Overlay.M_RM_Overlay")); if (M) { M->AddToRoot(); } return M; }();
		if (Material)
		{
			Mesh->SetMaterial(0, Material);
		}
		Mesh->SetRenderCustomDepth(false);
		Mesh->SetVisibility(true);
	}

	void ClearJunctionOverlay(AFGHologram* Parent)
	{
		if (UProceduralMeshComponent* Mesh = GJunctionOverlays.FindRef(Parent).Get())
		{
			if (AActor* Holder = Mesh->GetOwner())
			{
				Holder->Destroy();
			}
		}
		GJunctionOverlays.Remove(Parent);
		GJunctionOverlayTime.Remove(Parent);
	}

	/** Hides and switches off the connection children (leaving junction mode). */
	void ReleaseJunction(AFGHologram* Parent)
	{
		if (TArray<TWeakObjectPtr<AFGHologram>>* Children = GJunctionChildren.Find(Parent))
		{
			for (TWeakObjectPtr<AFGHologram>& C : *Children)
			{
				RemoveJunctionChild(Parent, C);
			}
			Children->Reset();
		}
		GJunctionParentLink.Remove(Parent);
		GJunctionCache.Remove(Parent);
		GJunctionHolograms.Remove(Parent);
		ClearJunctionOverlay(Parent);
		LaneSectionsRelease(Parent);
	}

	/**
	 * Vehicle path + snap key aiming at an intersection: every connection between the paths at its
	 * ends is shown at once (main hologram + child holograms) and one click builds the valid ones.
	 */

	// ---- Measuring the intersection connections (log prefix "RMJunctionPerf", every 3 s while they are shown) ----
	struct FJunctionPerf
	{
		double OursSeconds = 0.0;   // time spent in PlaceJunction / PlaceRailJunction
		double ScanSeconds = 0.0;   // of which: finding the connections
		double SetupSeconds = 0.0;  // of which: placing the holograms
		int32 Calls = 0, Scans = 0, Setups = 0, Links = 0;
		double LastJunctionTime = 0.0;
	};
	FJunctionPerf GJunctionPerf;
	struct FJunctionTimer
	{
		double& Into;
		double Start;
		explicit FJunctionTimer(double& InInto) : Into(InInto), Start(FPlatformTime::Seconds()) {}
		~FJunctionTimer() { Into += FPlatformTime::Seconds() - Start; }
	};
	TAutoConsoleVariable<int32> CVarJunctionPerf(TEXT("rm.JunctionPerf"), 0, TEXT("Log how long the intersection connections take (RMJunctionPerf lines)."));
	/** Every frame: frame times while the connections are shown and around it, logged every 3 s (started on first use). */
	void EnsureJunctionPerfTicker()
	{
		static bool bStarted = false;
		if (bStarted)
		{
			return;
		}
		bStarted = true;
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([](float Delta)
	{
		static double WindowStart = 0.0;
		static double ActiveDelta = 0.0, IdleDelta = 0.0;
		static int32 ActiveFrames = 0, IdleFrames = 0;
		const double Now = FPlatformTime::Seconds();
		const bool bActive = Now - GJunctionPerf.LastJunctionTime < 0.2;
		(bActive ? ActiveDelta : IdleDelta) += Delta;
		(bActive ? ActiveFrames : IdleFrames) += 1;
		if (WindowStart == 0.0)
		{
			WindowStart = Now;
		}
		if (Now - WindowStart >= 3.0)
		{
			if (ActiveFrames > 0 && CVarJunctionPerf.GetValueOnGameThread())
			{
				UE_LOG(LogRoadMaker, Verbose,
					TEXT("RMJunctionPerf showing: %.1f fps (%.1f ms/frame) over %d frames; not showing in the same 3 s: %.1f fps over %d frames; "
						 "ours %.2f ms/frame (finding %.2f, placing %.2f), %d scans, %d set-ups, %d connections, %d holograms, extra ones hidden %d"),
					ActiveFrames / FMath::Max(ActiveDelta, 0.001), 1000.0 * ActiveDelta / ActiveFrames, ActiveFrames,
					IdleFrames ? IdleFrames / FMath::Max(IdleDelta, 0.001) : 0.0, IdleFrames,
					1000.0 * GJunctionPerf.OursSeconds / ActiveFrames, 1000.0 * GJunctionPerf.ScanSeconds / ActiveFrames,
					1000.0 * GJunctionPerf.SetupSeconds / ActiveFrames, GJunctionPerf.Scans, GJunctionPerf.Setups, GJunctionPerf.Links,
					GJunctionHolograms.Num(), CVarJunctionHideChildren.GetValueOnGameThread());
			}
			const double Last = GJunctionPerf.LastJunctionTime;
			GJunctionPerf = FJunctionPerf();
			GJunctionPerf.LastJunctionTime = Last;
			ActiveDelta = IdleDelta = 0.0;
			ActiveFrames = IdleFrames = 0;
			WindowStart = Now;
		}
		return true;
	}));
	}

	template <typename TScope, typename THologram>
	bool PlaceJunction(TScope& Scope, THologram* Hologram, const FHitResult& Hit, ARMBuildableIntersection* X)
	{
		EnsureJunctionPerfTicker();
		FJunctionTimer TimeOurs(GJunctionPerf.OursSeconds);
		GJunctionPerf.LastJunctionTime = FPlatformTime::Seconds();
		AFGVehiclePathSegmentHologram* Parent = Cast<AFGVehiclePathSegmentHologram>(Hologram);
		UWorld* World = Hologram->GetWorld();
		if (!Parent || !World)
		{
			return false;
		}

		// Unchanged since last set up (same intersection, scanned recently): leave everything in place.
		FJunctionCache& Cache = GJunctionCache.FindOrAdd(Parent);
		const double Now = FPlatformTime::Seconds();
		const FPathState* Existing = GPathStates.Find(Parent);
		if (Cache.Intersection.Get() == X && Existing && Existing->bLaneMode && Now - Cache.LastScan < 0.5)
		{
			Scope.Cancel();
			UpdateJunctionOverlay(Parent, Cache);
			return true;
		}

		TArray<FJunctionLink> Links;
		{
			FJunctionTimer TimeScan(GJunctionPerf.ScanSeconds);
			FindJunctionLinks(World, X, Links);
		}
		++GJunctionPerf.Scans;
		GJunctionPerf.Links = Links.Num();
		if (Links.Num() == 0)
		{
			Cache = FJunctionCache();
			ClearJunctionOverlay(Parent);
			return false;
		}
		TArray<TPair<const void*, const void*>> Signature;
		for (const FJunctionLink& L : Links)
		{
			Signature.Add(TPair<const void*, const void*>(L.In.Node, L.Out.Node));
		}
		Scope.Cancel(); // everything is placed below, through the game's code
		Cache.LastScan = Now;
		if (Cache.Intersection.Get() == X && Cache.Signature == Signature && Existing && Existing->bLaneMode)
		{
			UpdateJunctionOverlay(Parent, Cache);
			return true; // same connections as before: already placed and checked
		}
		Cache.Intersection = X;
		Cache.Signature = Signature;
		FJunctionTimer TimeSetup(GJunctionPerf.SetupSeconds);
		++GJunctionPerf.Setups;

		// Place every connection (main hologram takes link 0 for now, children the rest).
		TArray<TWeakObjectPtr<AFGHologram>>& Children = GJunctionChildren.FindOrAdd(Parent);
		TArray<AFGVehiclePathSegmentHologram*> LinkHolograms; // per link
		LinkHolograms.Add(Parent);
		Cache.Courses.Reset();
		Cache.LinkHolograms.Reset();
		Cache.Courses.AddDefaulted();
		Cache.LinkHolograms.Add(Parent);
		SetupJunctionHologram(Parent, Hit, Links[0], X, &Cache.Courses.Last());
		for (int32 L = 1; L < Links.Num(); ++L)
		{
			const int32 ChildIndex = L - 1;
			if (!Children.IsValidIndex(ChildIndex) || !Children[ChildIndex].IsValid())
			{
				const FName Name(*FString::Printf(TEXT("RMJunction%d"), ChildIndex));
				AFGHologram* NewChild = AFGHologram::SpawnChildHologramFromRecipe(Parent, Name, Parent->GetRecipe(), Parent->GetOwner(), Links[L].In.Location);
				if (!NewChild)
				{
					break;
				}
				if (Children.IsValidIndex(ChildIndex))
				{
					Children[ChildIndex] = NewChild;
				}
				else
				{
					Children.Add(NewChild);
				}
			}
			AFGVehiclePathSegmentHologram* Child = Cast<AFGVehiclePathSegmentHologram>(Children[ChildIndex].Get());
			if (!Child)
			{
				break;
			}
			Child->SetDisabled(false);
			// Hidden (still checked and built): drawn by the overlay instead (see GJunctionOverlays).
			Cache.Courses.AddDefaulted();
			Cache.LinkHolograms.Add(Child);
			SetupJunctionHologram(Child, Hit, Links[L], X, &Cache.Courses.Last());
			Child->SetActorHiddenInGame(false); // must stay shown: a hidden hologram is not built (tested 2026-11-14)
			LinkHolograms.Add(Child);
		}
		for (int32 C = LinkHolograms.Num() - 1; C < Children.Num(); ++C)
		{
			RemoveJunctionChild(Parent, Children[C]); // not needed now
		}

		Cache.LinkOk.Init(false, Cache.LinkHolograms.Num());
		Cache.NextCheck = 1;
		UpdateJunctionOverlay(Parent, Cache);
		// Every connection is kept with the game's normal rules: if one is invalid the click is
		// refused, so the intersection can be improved until all connections are valid.
		return true;
	}

	/** Index of the intersection end a point sits at (within 3 m of it, inside its width), or -1. */
	int32 MouthIndexOf(const TArray<FRMRoadEnd>& Mouths, const FVector& P)
	{
		for (int32 M = 0; M < Mouths.Num(); ++M)
		{
			const FVector In = FVector(Mouths[M].Inward.X, Mouths[M].Inward.Y, 0.f).GetSafeNormal();
			const FVector Across = FVector::CrossProduct(FVector::UpVector, In);
			const FVector D = P - Mouths[M].Center;
			if (FMath::Abs(FVector::DotProduct(D, In)) < 300.f && FMath::Abs(FVector::DotProduct(D, Across)) < Mouths[M].Width * 0.5f + 100.f
				&& FMath::Abs(D.Z) < 400.f)
			{
				return M;
			}
		}
		return -1;
	}

	struct FRailJunctionEnd
	{
		UFGRailroadTrackConnectionComponent* Conn = nullptr;
		FVector Location = FVector::ZeroVector;
		FVector Dir = FVector::ForwardVector; // out of its track, into the intersection
		int32 Mouth = -1;
		float Across = 0.f; // sideways position at its intersection end, -1 (one side) .. 1 (other side)
	};

	/**
	 * Free track ends at the intersection's ends, each paired with the track end in the same lane on
	 * every other end. Lanes are counted in the travel direction: a train coming in on the left lane
	 * leaves on the left lane, the middle one on the middle, and so on.
	 */
	void FindRailJunctionLinks(UWorld* World, const ARMBuildableIntersection* X, TArray<TPair<FRailJunctionEnd, FRailJunctionEnd>>& OutLinks)
	{
		OutLinks.Reset();
		TArray<FRMRoadEnd> Mouths;
		X->GetWorldEnds(Mouths);
		TArray<FRailJunctionEnd> Ends;
		for (TActorIterator<AFGBuildableRailroadTrack> It(World); It; ++It)
		{
			for (int32 C = 0; C < 2; ++C)
			{
				UFGRailroadTrackConnectionComponent* Conn = It->GetConnection(C);
				if (!Conn || Conn->IsConnected())
				{
					continue;
				}
				const FVector Loc = Conn->GetConnectorLocation();
				const int32 Mouth = MouthIndexOf(Mouths, Loc);
				const FVector Dir = Conn->GetConnectorNormal();
				if (Mouth >= 0 && FVector::DotProduct(Dir.GetSafeNormal2D(), Mouths[Mouth].Inward.GetSafeNormal2D()) > 0.5f)
				{
					const FVector In = Mouths[Mouth].Inward.GetSafeNormal2D();
					const FVector Right = FVector::CrossProduct(FVector::UpVector, In);
					const float Across = FVector::DotProduct(Loc - Mouths[Mouth].Center, Right) / FMath::Max(Mouths[Mouth].Width * 0.5f, 1.f);
					Ends.Add({ Conn, Loc, Dir.GetSafeNormal(), Mouth, Across });
				}
			}
		}
		// Track ends per intersection end, sorted left to right as seen coming in.
		TArray<TArray<int32>> PerMouth;
		PerMouth.SetNum(Mouths.Num());
		for (int32 I = 0; I < Ends.Num(); ++I)
		{
			PerMouth[Ends[I].Mouth].Add(I);
		}
		for (TArray<int32>& List : PerMouth)
		{
			List.Sort([&Ends](int32 A, int32 B) { return Ends[A].Across < Ends[B].Across; });
		}
		// Coming in at end MA, right is +Across; leaving at end MB the travel direction is reversed,
		// so the same lane (counted from the train's left) is -Across there, i.e. counted from the other side.
		for (int32 MA = 0; MA < Mouths.Num(); ++MA)
		{
			for (int32 MB = MA + 1; MB < Mouths.Num(); ++MB)
			{
				const TArray<int32>& LA = PerMouth[MA];
				const TArray<int32>& LB = PerMouth[MB];
				if (LA.Num() == 0 || LB.Num() == 0)
				{
					continue;
				}
				TArray<TPair<int32, int32>> Pairs;
				if (LA.Num() == LB.Num())
				{
					// Same number of tracks: K-th from the left coming in = K-th from the left going out.
					for (int32 K = 0; K < LA.Num(); ++K)
					{
						Pairs.Add(TPair<int32, int32>(LA[K], LB[LB.Num() - 1 - K]));
					}
				}
				else
				{
					// Different counts: each track on the end with fewer tracks goes to the closest lane position.
					const bool bAFewer = LA.Num() < LB.Num();
					const TArray<int32>& Few = bAFewer ? LA : LB;
					const TArray<int32>& Many = bAFewer ? LB : LA;
					for (int32 F : Few)
					{
						int32 Best = Many[0];
						for (int32 M : Many)
						{
							if (FMath::Abs(Ends[M].Across + Ends[F].Across) < FMath::Abs(Ends[Best].Across + Ends[F].Across))
							{
								Best = M;
							}
						}
						Pairs.Add(bAFewer ? TPair<int32, int32>(F, Best) : TPair<int32, int32>(Best, F));
					}
				}
				for (const TPair<int32, int32>& P : Pairs)
				{
					OutLinks.Add(TPair<FRailJunctionEnd, FRailJunctionEnd>(Ends[P.Key], Ends[P.Value]));
					if (OutLinks.Num() >= 24)
					{
						return;
					}
				}
			}
		}
	}

	/** One rail connection through the intersection: a smooth curve from one track end to the other. */
	void SetupRailJunctionHologram(AFGRailroadTrackHologram* Rail, const FRailJunctionEnd& A, const FRailJunctionEnd& B)
	{
		GJunctionHolograms.Add(Rail);
		FPathState& State = GPathStates.FindOrAdd(Rail);
		State.bLaneMode = true; // skips the rail tool's post-placement re-route
		State.bStartStep = false;
		TArray<FRMSplinePoint> Curve;
		RMGeometry::MakeFixedEnds(A.Location, A.Dir, B.Location, -B.Dir, Curve);
		if (Curve.Num() < 2)
		{
			return;
		}
		SetupRailDirect(Rail, { Curve[0].Location, Curve[1].Location }, { Curve[0].Tangent, Curve[1].Tangent }, A.Conn, B.Conn);
	}

	/** Rail track + snap key aiming at an intersection: all connections between its track ends at once. */
	template <typename TScope, typename THologram>
	bool PlaceRailJunction(TScope& Scope, THologram* Hologram, const FHitResult& Hit, ARMBuildableIntersection* X)
	{
		EnsureJunctionPerfTicker();
		FJunctionTimer TimeOurs(GJunctionPerf.OursSeconds);
		GJunctionPerf.LastJunctionTime = FPlatformTime::Seconds();
		AFGRailroadTrackHologram* Parent = Cast<AFGRailroadTrackHologram>(Hologram);
		UWorld* World = Hologram->GetWorld();
		if (!Parent || !World)
		{
			return false;
		}
		FJunctionCache& Cache = GJunctionCache.FindOrAdd(Parent);
		const double Now = FPlatformTime::Seconds();
		const FPathState* Existing = GPathStates.Find(Parent);
		if (Cache.Intersection.Get() == X && Existing && Existing->bLaneMode && Now - Cache.LastScan < 0.5)
		{
			Scope.Cancel();
			return true;
		}
		TArray<TPair<FRailJunctionEnd, FRailJunctionEnd>> Links;
		FindRailJunctionLinks(World, X, Links);
		if (Links.Num() == 0)
		{
			Cache = FJunctionCache();
			return false;
		}
		TArray<TPair<const void*, const void*>> Signature;
		for (const auto& L : Links)
		{
			Signature.Add(TPair<const void*, const void*>(L.Key.Conn, L.Value.Conn));
		}
		Scope.Cancel();
		Cache.LastScan = Now;
		if (Cache.Intersection.Get() == X && Cache.Signature == Signature && Existing && Existing->bLaneMode)
		{
			return true;
		}
		Cache.Intersection = X;
		Cache.Signature = Signature;

		SetupRailJunctionHologram(Parent, Links[0].Key, Links[0].Value);
		TArray<TWeakObjectPtr<AFGHologram>>& Children = GJunctionChildren.FindOrAdd(Parent);
		int32 Used = 0;
		for (int32 L = 1; L < Links.Num(); ++L)
		{
			const int32 ChildIndex = L - 1;
			if (!Children.IsValidIndex(ChildIndex) || !Children[ChildIndex].IsValid())
			{
				const FName Name(*FString::Printf(TEXT("RMRailJunction%d"), ChildIndex));
				AFGHologram* NewChild = AFGHologram::SpawnChildHologramFromRecipe(Parent, Name, Parent->GetRecipe(), Parent->GetOwner(), Links[L].Key.Location);
				if (!NewChild)
				{
					break;
				}
				if (Children.IsValidIndex(ChildIndex))
				{
					Children[ChildIndex] = NewChild;
				}
				else
				{
					Children.Add(NewChild);
				}
			}
			AFGRailroadTrackHologram* Child = Cast<AFGRailroadTrackHologram>(Children[ChildIndex].Get());
			if (!Child)
			{
				break;
			}
			Child->SetDisabled(false);
			Child->SetActorHiddenInGame(false);
			SetupRailJunctionHologram(Child, Links[L].Key, Links[L].Value);
			Used = ChildIndex + 1;
		}
		for (int32 C = Used; C < Children.Num(); ++C)
		{
			RemoveJunctionChild(Parent, Children[C]);
		}
		return true;
	}

	// ---- Long roads: lane paths / tracks for every section at once ----------------------------------

	/** The lane under the aim (same rules as PlaceLanePath): its sideways offset, and the nearest frame. */
	bool LanePick(const ARMBuildableRoad* Road, const TArray<FRMFrame>& Frames, const FVector& Aim, int32& OutLane, float& OutOff, int32& OutNear)
	{
		if (Frames.Num() < 2)
		{
			return false;
		}
		OutNear = 0;
		float NearDist = TNumericLimits<float>::Max();
		for (int32 I = 0; I < Frames.Num(); ++I)
		{
			const float D = FVector::DistSquared(Frames[I].Pos, Aim);
			if (D < NearDist)
			{
				NearDist = D;
				OutNear = I;
			}
		}
		const float U = FVector::DotProduct(Aim - Frames[OutNear].Pos, Frames[OutNear].Right);
		const float Width = Road->GetRoadWidth();
		const int32 Lanes = FMath::Clamp<int32>(Road->GetMarkings().Lanes, 1, 4);
		TArray<float> Offsets;
		if (Lanes <= 1)
		{
			const int32 Count = FMath::FloorToInt(Width * 0.5f / 200.f);
			for (int32 K = -Count; K <= Count; ++K)
			{
				Offsets.Add(K * 200.f);
			}
		}
		else
		{
			const float Inset = Road->GetMarkings().bEdgeLines ? Road->mEdgeLineInset : 0.f;
			const float Inner = FMath::Max(Width - 2.f * Inset, 1.f);
			for (int32 I = 0; I < Lanes; ++I)
			{
				Offsets.Add(-Width * 0.5f + Inset + Inner * (I + 0.5f) / Lanes);
			}
		}
		OutLane = 0;
		for (int32 I = 1; I < Offsets.Num(); ++I)
		{
			if (FMath::Abs(Offsets[I] - U) < FMath::Abs(Offsets[OutLane] - U))
			{
				OutLane = I;
			}
		}
		OutOff = Offsets[OutLane];
		return true;
	}

	/** Lane points every ~4 m from distance D0 to D1 along the road (any order), with tangents. */
	void LaneCourse(const TArray<FRMFrame>& Frames, float Off, float D0, float D1, float Lift, TArray<FVector>& OutPoints, TArray<FVector>& OutTangents)
	{
		OutPoints.Reset();
		OutTangents.Reset();
		const bool bBack = D1 < D0;
		const float Lo = FMath::Min(D0, D1), Hi = FMath::Max(D0, D1);
		const int32 Keys = FMath::Max(1, FMath::CeilToInt((Hi - Lo) / 400.f));
		TArray<FVector> Dirs;
		int32 Seg = 0;
		for (int32 K = 0; K <= Keys; ++K)
		{
			const float D = Lo + (Hi - Lo) * K / Keys;
			while (Seg + 2 < Frames.Num() && Frames[Seg + 1].Dist < D)
			{
				++Seg;
			}
			const FRMFrame& Fa = Frames[Seg];
			const FRMFrame& Fb = Frames[Seg + 1];
			const float T = Fb.Dist > Fa.Dist ? FMath::Clamp((D - Fa.Dist) / (Fb.Dist - Fa.Dist), 0.f, 1.f) : 0.f;
			const FVector Right = FMath::Lerp(Fa.Right, Fb.Right, T).GetSafeNormal();
			OutPoints.Add(FMath::Lerp(Fa.Pos, Fb.Pos, T) + Right * Off + FVector::UpVector * Lift);
			Dirs.Add(FMath::Lerp(Fa.Fwd, Fb.Fwd, T).GetSafeNormal());
		}
		for (int32 K = 0; K < OutPoints.Num(); ++K)
		{
			const FVector& Prev = OutPoints[FMath::Max(K - 1, 0)];
			const FVector& Next = OutPoints[FMath::Min(K + 1, OutPoints.Num() - 1)];
			const float Span = FVector::Dist(Prev, Next) / (K == 0 || K == OutPoints.Num() - 1 ? 1.f : 2.f);
			OutTangents.Add(Dirs[K] * Span);
		}
		if (bBack)
		{
			Algo::Reverse(OutPoints);
			Algo::Reverse(OutTangents);
			for (FVector& T : OutTangents)
			{
				T = -T;
			}
		}
	}

	/** Most sections laid at once (main hologram + children). */
	constexpr int32 MaxLaneSections = 32;

	/** What the section holograms were last set up for, so unchanged frames cost nothing. */
	struct FLaneSectionsCache
	{
		TWeakObjectPtr<const ARMBuildableRoad> Road;
		int32 Lane = -1;
		bool bFlipped = false;
		TArray<int32> Sections;
		double LastScan = 0.0;
	};
	TMap<TWeakObjectPtr<const AFGHologram>, FLaneSectionsCache> GLaneSectionsCache;

	/** One vehicle path section: start and end placed like a road-end snap, the lane points as its course. */
	void SetupLaneSectionPath(AFGVehiclePathSegmentHologram* H, const FHitResult& BaseHit, const TArray<FVector>& Points, const TArray<FVector>& Tangents,
		AFGVehiclePathNode* StartNode, AFGVehiclePathNode* EndNode)
	{
		GJunctionHolograms.Add(H);
		FPathState& State = GPathStates.FindOrAdd(H);
		State.bLaneMode = true;
		State.bStartStep = false;
		State.StartDir = FVector::ZeroVector;
		auto PlaceGuarded = [H](const FHitResult& Hit)
		{
			TGuardValue<bool> Guard(GInPathReplace, true);
			H->SetHologramLocationAndRotation(Hit);
		};
		const FVector StartDir = Tangents[0].GetSafeNormal();
		const FVector EndDir = Tangents.Last().GetSafeNormal();
		SetBuildStep(H, 0);
		PlaceGuarded(MoveHit(BaseHit, Points[0]));
		if (StartNode)
		{
			FRMPathAccess::SnapToNode(H, StartNode);
		}
		if (FVector* Exit = VectorField(H, TEXT("mStartPointExitDirection")))
		{
			*Exit = StartDir;
		}
		SetBuildStep(H, 1);
		const FVector AxisB = FVector(EndDir.X, EndDir.Y, 0.f).GetSafeNormal();
		const bool bWasFlipped = State.bFlipped;
		State.bFlipped = false;
		PlacePathEnd(PlaceGuarded, H, MoveHit(BaseHit, Points.Last()), Points.Last() - AxisB * 100.f, AxisB, State);
		State.bFlipped = bWasFlipped;
		if (EndNode)
		{
			FRMPathAccess::SnapToNode(H, EndNode);
		}
		SetPathSplineWorld(H, Points, Tangents);
	}

	void LaneSectionsRelease(const AFGHologram* H)
	{
		GLaneSectionsCache.Remove(H);
	}

	/** The child hologram for slot Index (made when missing), shown and switched on. */
	AFGHologram* LaneSectionChild(AFGHologram* Parent, TArray<TWeakObjectPtr<AFGHologram>>& Children, int32 Index, const FVector& At)
	{
		if (!Children.IsValidIndex(Index) || !Children[Index].IsValid())
		{
			const FName Name(*FString::Printf(TEXT("RMLaneSection%d"), Index));
			AFGHologram* NewChild = AFGHologram::SpawnChildHologramFromRecipe(Parent, Name, Parent->GetRecipe(), Parent->GetOwner(), At);
			if (!NewChild)
			{
				return nullptr;
			}
			if (Children.IsValidIndex(Index))
			{
				Children[Index] = NewChild;
			}
			else
			{
				Children.Add(NewChild);
			}
		}
		AFGHologram* Child = Children[Index].Get();
		if (Child)
		{
			Child->SetDisabled(false);
			Child->SetActorHiddenInGame(false);
		}
		return Child;
	}

	/**
	 * Snap key + vehicle path or railway track aiming at a lane of a long road (over 125 m): a path /
	 * track for every section (the road's sections of at most 100 m, at most 32 per
	 * click), each ending where the next starts; sections that already have one are left out. One
	 * click builds them all. Laid out once per road / lane / direction (refreshed every half second).
	 */
	template <typename TScope, typename THologram>
	bool PlaceLaneSections(TScope& Scope, THologram* Hologram, const FHitResult& Hit, ARMBuildableRoad* Road)
	{
		UWorld* World = Hologram->GetWorld();
		AFGVehiclePathSegmentHologram* PathParent = Cast<AFGVehiclePathSegmentHologram>(Hologram);
		AFGRailroadTrackHologram* RailParent = Cast<AFGRailroadTrackHologram>(Hologram);
		if (!World || !Road || (!PathParent && !RailParent))
		{
			return false;
		}
		TArray<FRMFrame> Frames;
		Road->GetWorldFrames(Frames, 100.f);
		int32 Lane = 0, NearIdx = 0;
		float Off = 0.f;
		if (!LanePick(Road, Frames, Hit.Location, Lane, Off, NearIdx))
		{
			return false;
		}
		const float Length = Frames.Last().Dist;
		const int32 Count = Length > ARMBuildableSpline::SingleSectionMax ? FMath::CeilToInt(Length / ARMBuildableSpline::SectionLength) : 1;
		if (Count <= 1)
		{
			return false;
		}
		const float Each = Length / Count;

		FPathState& State = GPathStates.FindOrAdd(Hologram);
		if (!State.bLaneMode || State.Owner.Get() != Road || State.EndIndex != Lane)
		{
			State.bFlipped = false;
		}
		FLaneSectionsCache& Cache = GLaneSectionsCache.FindOrAdd(Hologram);
		const double Now = FPlatformTime::Seconds();
		if (State.bLaneMode && Cache.Road.Get() == Road && Cache.Lane == Lane && Cache.bFlipped == State.bFlipped && Now - Cache.LastScan < 0.5)
		{
			Scope.Cancel();
			return true;
		}

		// The lane at each section boundary, and what is already built there.
		TArray<FVector> Bound;
		for (int32 K = 0; K <= Count; ++K)
		{
			const FRMFrame F = LaneFrameAt(Frames, K == Count ? Length : K * Each);
			Bound.Add(F.Pos + F.Right * Off + FVector::UpVector * (PathParent ? PathSnapLift : 0.f));
		}
		TArray<AFGVehiclePathNode*> Nodes;
		Nodes.Init(nullptr, Count + 1);
		TArray<UFGRailroadTrackConnectionComponent*> Conns;
		Conns.Init(nullptr, Count + 1);
		TArray<bool> Built;
		Built.Init(false, Count);
		int32 Suggest = 0; // +1: along the road's build direction, -1: against
		if (PathParent)
		{
			TArray<AFGVehiclePathSegment*> Segments;
			for (TActorIterator<AFGVehiclePathSegment> It(World); It; ++It)
			{
				Segments.Add(*It);
				for (int32 K = 0; K <= Count; ++K)
				{
					for (AFGVehiclePathNode* N : { It->GetStartNode(), It->GetEndNode() })
					{
						if (N && !Nodes[K] && FVector::Dist(N->GetActorLocation(), Bound[K]) < 150.f)
						{
							Nodes[K] = N;
						}
					}
				}
			}
			for (AFGVehiclePathSegment* Seg : Segments)
			{
				for (int32 K = 0; K < Count; ++K)
				{
					const bool bAB = Nodes[K] && Nodes[K + 1] && Seg->GetStartNode() == Nodes[K] && Seg->GetEndNode() == Nodes[K + 1];
					const bool bBA = Nodes[K] && Nodes[K + 1] && Seg->GetStartNode() == Nodes[K + 1] && Seg->GetEndNode() == Nodes[K];
					if (bAB || bBA)
					{
						Built[K] = true;
						Suggest = Suggest ? Suggest : (bAB ? 1 : -1); // continue the flow already there
					}
				}
				if (!Suggest && Nodes[0] && Seg->GetEndNode() == Nodes[0]) { Suggest = 1; }
				if (!Suggest && Nodes[Count] && Seg->GetStartNode() == Nodes[Count]) { Suggest = 1; }
				if (!Suggest && Nodes[0] && Seg->GetStartNode() == Nodes[0]) { Suggest = -1; }
				if (!Suggest && Nodes[Count] && Seg->GetEndNode() == Nodes[Count]) { Suggest = -1; }
			}
		}
		else
		{
			for (int32 K = 0; K <= Count; ++K)
			{
				Conns[K] = FindFreeTrackEnd(World, Bound[K]);
			}
			// A section is built if a track runs between its two boundaries already.
			for (TActorIterator<AFGBuildableRailroadTrack> It(World); It; ++It)
			{
				const UFGRailroadTrackConnectionComponent* C0 = It->GetConnection(0);
				const UFGRailroadTrackConnectionComponent* C1 = It->GetConnection(1);
				if (!C0 || !C1)
				{
					continue;
				}
				for (int32 K = 0; K < Count; ++K)
				{
					const FVector P0 = C0->GetConnectorLocation(), P1 = C1->GetConnectorLocation();
					if ((FVector::Dist(P0, Bound[K]) < 150.f && FVector::Dist(P1, Bound[K + 1]) < 150.f)
						|| (FVector::Dist(P1, Bound[K]) < 150.f && FVector::Dist(P0, Bound[K + 1]) < 150.f))
					{
						Built[K] = true;
					}
				}
			}
		}
		bool bForward = Suggest >= 0;
		if (State.bFlipped)
		{
			bForward = !bForward;
		}

		// The sections still to lay (at most MaxLaneSections, from the start of the road). Vehicle paths
		// built together get their own end nodes; MergeSectionNodes joins them after the build.
		TArray<int32> Todo;
		for (int32 K = 0; K < Count && Todo.Num() < MaxLaneSections; ++K)
		{
			if (!Built[K])
			{
				Todo.Add(K);
			}
		}
		if (Todo.Num() == 0)
		{
			return false; // the whole lane has paths already: the game's normal placement
		}

		Scope.Cancel(); // everything is placed below
		State.bLaneMode = true;
		State.Owner = Road;
		State.EndIndex = Lane;
		State.bStartStep = false;
		if (RailParent && !State.bSetCustomEnd)
		{
			State.SavedScroll = Hologram->GetScrollRotateValue();
			State.bSetCustomEnd = true;
		}
		Cache.LastScan = Now;
		if (Cache.Road.Get() == Road && Cache.Lane == Lane && Cache.bFlipped == State.bFlipped && Cache.Sections == Todo)
		{
			return true; // the same sections as before: already placed
		}
		Cache.Road = Road;
		Cache.Lane = Lane;
		Cache.bFlipped = State.bFlipped;
		Cache.Sections = Todo;
		GJunctionCache.Remove(Hologram); // the junction mode sets itself up again next time

		// Road ends with nothing beyond: the path starts 5 m onto the road (the game needs floor under
		// the whole vehicle). Section boundaries inside the road are left exactly where they are.
		const float InsetLen = FMath::Min(PathEndInset, Each * 0.3f);
		const bool bInset0 = PathParent && !Nodes[0] && !RMRoadUtils::IsEndOccupied(World, Road, 0) && !HasFloorBeyond(World, Bound[0], -Frames[0].Fwd);
		const bool bInsetN = PathParent && !Nodes[Count] && !RMRoadUtils::IsEndOccupied(World, Road, 1) && !HasFloorBeyond(World, Bound[Count], Frames.Last().Fwd);

		TArray<TWeakObjectPtr<AFGHologram>>& Children = GJunctionChildren.FindOrAdd(Hologram);
		int32 Used = 0;
		for (int32 I = 0; I < Todo.Num(); ++I)
		{
			const int32 K = Todo[I];
			float D0 = K * Each;
			float D1 = K == Count - 1 ? Length : (K + 1) * Each;
			if (K == 0 && bInset0)
			{
				D0 += InsetLen;
			}
			if (K == Count - 1 && bInsetN)
			{
				D1 -= InsetLen;
			}
			TArray<FVector> Points, Tangents;
			LaneCourse(Frames, Off, bForward ? D0 : D1, bForward ? D1 : D0, PathParent ? PathSnapLift : 0.f, Points, Tangents);
			if (Points.Num() < 2)
			{
				continue;
			}
			const int32 StartB = bForward ? K : K + 1;
			const int32 EndB = bForward ? K + 1 : K;
			// Exactly on what is built at the boundaries.
			if (PathParent)
			{
				if (Nodes[StartB]) { Points[0] = Nodes[StartB]->GetActorLocation(); }
				if (Nodes[EndB]) { Points.Last() = Nodes[EndB]->GetActorLocation(); }
			}
			else
			{
				if (Conns[StartB]) { Points[0] = Conns[StartB]->GetConnectorLocation(); }
				if (Conns[EndB]) { Points.Last() = Conns[EndB]->GetConnectorLocation(); }
			}
			AFGHologram* H = I == 0 ? static_cast<AFGHologram*>(Hologram) : LaneSectionChild(Hologram, Children, I - 1, Points[0]);
			if (!H)
			{
				break;
			}
			if (AFGVehiclePathSegmentHologram* Path = Cast<AFGVehiclePathSegmentHologram>(H))
			{
				SetupLaneSectionPath(Path, Hit, Points, Tangents, Nodes[StartB], Nodes[EndB]);
			}
			else if (AFGRailroadTrackHologram* Rail = Cast<AFGRailroadTrackHologram>(H))
			{
				GJunctionHolograms.Add(Rail);
				FPathState& RailState = GPathStates.FindOrAdd(Rail);
				RailState.bLaneMode = true; // skips the rail tool's post-placement re-route
				RailState.bStartStep = false;
				SetupRailDirect(Rail, Points, Tangents, Conns[StartB], Conns[EndB]);
			}
			if (I > 0)
			{
				Used = I;
			}
		}
		for (int32 C = Used; C < Children.Num(); ++C)
		{
			RemoveJunctionChild(Hologram, Children[C]); // not needed now
		}
		return true;
	}

	/** Railway tracks built this frame, joined the next tick. */
	TArray<TWeakObjectPtr<AFGBuildableRailroadTrack>> GPendingTrackJoin;

	/**
	 * Railway tracks built in one click (lane sections): the game only connects a track to tracks that
	 * existed before it, so the joints between sections built together stayed open, and trains derailed
	 * there although the rails looked joined. Free ends of the new tracks are connected to free ends
	 * (new, or of tracks already there) within 30 cm, facing
	 * opposite ways, are connected; the joined tracks are then given to the railroad again so its
	 * track network sees them as one.
	 */
	void JoinSectionTracks(UWorld* World, const TArray<TWeakObjectPtr<AFGBuildableRailroadTrack>>& Built)
	{
		TArray<UFGRailroadTrackConnectionComponent*> Free;
		for (const TWeakObjectPtr<AFGBuildableRailroadTrack>& Weak : Built)
		{
			if (AFGBuildableRailroadTrack* Track = Weak.Get())
			{
				for (int32 I = 0; I < 2; ++I)
				{
					UFGRailroadTrackConnectionComponent* C = Track->GetConnection(I);
					if (C && !C->IsConnected())
					{
						Free.Add(C);
					}
				}
			}
		}
		// Free ends of tracks that were already there, near the new ones (the external track at a road
		// end: the hologram's snapped connection did not always connect it).
		const int32 NumBuilt = Free.Num();
		TSet<const AActor*> BuiltOwners;
		for (const UFGRailroadTrackConnectionComponent* C : Free)
		{
			BuiltOwners.Add(C->GetOwner());
		}
		for (TActorIterator<AFGBuildableRailroadTrack> It(World); It; ++It)
		{
			if (BuiltOwners.Contains(*It))
			{
				continue;
			}
			for (int32 K = 0; K < 2; ++K)
			{
				UFGRailroadTrackConnectionComponent* C = It->GetConnection(K);
				if (!C || C->IsConnected())
				{
					continue;
				}
				for (int32 B = 0; B < NumBuilt; ++B)
				{
					if (FVector::DistSquared(C->GetConnectorLocation(), Free[B]->GetConnectorLocation()) < 300.f * 300.f)
					{
						Free.Add(C);
						break;
					}
				}
			}
		}
		struct FTrackPair { UFGRailroadTrackConnectionComponent* A; UFGRailroadTrackConnectionComponent* B; float Dist; };
		TArray<FTrackPair> Pairs;
		for (int32 I = 0; I < NumBuilt; ++I)
		{
			for (int32 J = I + 1; J < Free.Num(); ++J)
			{
				UFGRailroadTrackConnectionComponent* A = Free[I]; // always a new track
				UFGRailroadTrackConnectionComponent* B = Free[J];
				if (A->GetOwner() == B->GetOwner())
				{
					continue;
				}
				const float D = FVector::Dist(A->GetConnectorLocation(), B->GetConnectorLocation());
				const float Facing = FVector::DotProduct(A->GetConnectorNormal(), B->GetConnectorNormal());
				if (D < 30.f && Facing < -0.9f)
				{
					Pairs.Add({ A, B, D });
				}
				else if (D < 300.f)
				{
					UE_LOG(LogRoadMaker, Verbose, TEXT("Railway: track ends %.0f cm apart (facing %.2f), not joined"), D, Facing);
				}
			}
		}
		Pairs.Sort([](const FTrackPair& X, const FTrackPair& Y) { return X.Dist < Y.Dist; });
		TSet<UFGRailroadTrackConnectionComponent*> Used;
		TArray<AFGBuildableRailroadTrack*> Touched;
		for (const FTrackPair& P : Pairs)
		{
			if (Used.Contains(P.A) || Used.Contains(P.B))
			{
				continue;
			}
			Used.Add(P.A);
			Used.Add(P.B);
			P.A->AddConnection(P.B);
			UE_LOG(LogRoadMaker, Verbose, TEXT("Railway: joining track ends %.1f cm apart"), P.Dist);
			Touched.AddUnique(Cast<AFGBuildableRailroadTrack>(P.A->GetOwner()));
		}
		if (Touched.Num() == 0)
		{
			return;
		}
		if (AFGRailroadSubsystem* Railroad = AFGRailroadSubsystem::Get(World))
		{
			for (AFGBuildableRailroadTrack* Track : Touched)
			{
				if (Track)
				{
					Railroad->RemoveTrack(Track);
					Railroad->AddTrack(Track);
				}
			}
		}
	}

	/** Vehicle paths built this frame, joined the next tick. */
	TArray<TWeakObjectPtr<AFGVehiclePathSegment>> GPendingPathMerge;
	bool GPathMergeScheduled = false;

	/**
	 * Vehicle paths built in one click (lane sections, junction links): each gets its own end nodes, so
	 * where one ends and the next starts there are two nodes on the same spot and vehicles cannot pass.
	 * The next tick (once the segments have made their nodes) each loose path end is merged with the
	 * nearest loose path start within 1.5 m, which joins the paths.
	 */
	void MergeSectionNodes(UWorld* World, const TArray<TWeakObjectPtr<AFGVehiclePathSegment>>& Built)
	{
		TArray<AFGVehiclePathNode*> Nodes;
		for (const TWeakObjectPtr<AFGVehiclePathSegment>& Seg : Built)
		{
			if (AFGVehiclePathSegment* S = Seg.Get())
			{
				for (AFGVehiclePathNode* N : { S->GetStartNode(), S->GetEndNode() })
				{
					if (IsValid(N))
					{
						Nodes.AddUnique(N);
					}
				}
			}
		}
		// Nodes on the same spot (within 30 cm), built now or already there (an intersection's links
		// meet the roads' lane paths and each other at the mouths): all made one, an existing node kept.
		int32 Merged = 0;
		{
			TArray<AFGVehiclePathNode*> Near;
			for (TActorIterator<AFGVehiclePathNode> It(World); It; ++It)
			{
				for (AFGVehiclePathNode* N : Nodes)
				{
					if (*It != N && FVector::DistSquared(It->GetActorLocation(), N->GetActorLocation()) < 30.f * 30.f)
					{
						Near.AddUnique(*It);
						break;
					}
				}
			}
			for (int32 I = 0; I < Nodes.Num(); ++I)
			{
				AFGVehiclePathNode* N = Nodes[I];
				if (!IsValid(N))
				{
					continue;
				}
				// Another node on this spot: an existing one first, else a newer built one.
				AFGVehiclePathNode* Keep = nullptr;
				for (AFGVehiclePathNode* M : Near)
				{
					if (IsValid(M) && !Nodes.Contains(M) && FVector::DistSquared(M->GetActorLocation(), N->GetActorLocation()) < 30.f * 30.f)
					{
						Keep = M;
						break;
					}
				}
				if (!Keep)
				{
					for (AFGVehiclePathNode* M : Nodes)
					{
						if (M != N && IsValid(M) && FVector::DistSquared(M->GetActorLocation(), N->GetActorLocation()) < 30.f * 30.f)
						{
							Keep = M;
							break;
						}
					}
				}
				if (Keep)
				{
					UE_LOG(LogRoadMaker, Verbose, TEXT("Vehicle paths: joining nodes %.1f cm apart"), FVector::Dist(Keep->GetActorLocation(), N->GetActorLocation()));
					N->MoveConnectionsToNode(Keep); // removes N
					Nodes[I] = nullptr;
					++Merged;
				}
			}
			Nodes.RemoveAll([](AFGVehiclePathNode* N) { return !IsValid(N) || N->IsActorBeingDestroyed(); });
		}

		// Pair every node where a path only arrives with the nearest node where a path only leaves
		// (within 1.5 m; the game itself snaps to nodes within 3 m), nearest pairs first.
		struct FPair { AFGVehiclePathNode* End; AFGVehiclePathNode* Start; float Dist; };
		TArray<FPair> Pairs;
		for (AFGVehiclePathNode* E : Nodes)
		{
			if (E->GetArrivingConnections().Num() == 0 || E->GetLeavingConnections().Num() > 0)
			{
				continue;
			}
			for (AFGVehiclePathNode* S : Nodes)
			{
				if (S == E || S->GetLeavingConnections().Num() == 0 || S->GetArrivingConnections().Num() > 0
					|| S->GetLeavingConnections().Contains(E->GetArrivingConnections()[0]))
				{
					continue; // not a pair, or both ends of the same path
				}
				const float D = FVector::Dist(E->GetActorLocation(), S->GetActorLocation());
				if (D < 150.f)
				{
					Pairs.Add({ E, S, D });
				}
				else if (D < 1000.f)
				{
					UE_LOG(LogRoadMaker, Verbose, TEXT("Vehicle paths: nodes %.0f cm apart, too far to join"), D);
				}
			}
		}
		Pairs.Sort([](const FPair& A, const FPair& B) { return A.Dist < B.Dist; });
		TSet<AFGVehiclePathNode*> Used;
		for (const FPair& P : Pairs)
		{
			if (Used.Contains(P.End) || Used.Contains(P.Start) || !IsValid(P.End) || !IsValid(P.Start))
			{
				continue;
			}
			Used.Add(P.End);
			Used.Add(P.Start);
			UE_LOG(LogRoadMaker, Verbose, TEXT("Vehicle paths: joining nodes %.1f cm apart"), P.Dist);
			P.Start->MoveConnectionsToNode(P.End); // removes P.Start
			++Merged;
		}
		if (Merged > 0)
		{
			UE_LOG(LogRoadMaker, Verbose, TEXT("Vehicle paths: joined %d node(s) between paths built together"), Merged);
		}
	}

	/**
	 * Console command RM.ListTrains: logs every train, locomotive and wagon in the world (name, place,
	 * hidden or not, collision) to find leftovers such as an invisible train that others crash into.
	 */
	FAutoConsoleCommandWithWorld GRMListTrains(
		TEXT("RM.ListTrains"),
		TEXT("Road Maker: log every train, locomotive and wagon actor (to find invisible leftovers)."),
		FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
		{
			if (!World)
			{
				return;
			}
			int32 Found = 0;
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				const FString ClassName = It->GetClass()->GetName();
				if (!ClassName.Contains(TEXT("Locomotive")) && !ClassName.Contains(TEXT("Wagon")) && !ClassName.Contains(TEXT("Train")))
				{
					continue;
				}
				++Found;
				const FVector At = It->GetActorLocation();
				UE_LOG(LogRoadMaker, Verbose, TEXT("RM.ListTrains: %s (%s) at %.0f %.0f %.0f hidden=%d collision=%d pendingKill=%d"),
					*It->GetName(), *ClassName, At.X, At.Y, At.Z, It->IsHidden() ? 1 : 0, It->GetActorEnableCollision() ? 1 : 0,
					It->IsActorBeingDestroyed() ? 1 : 0);
			}
			UE_LOG(LogRoadMaker, Verbose, TEXT("RM.ListTrains: %d actor(s)"), Found);
		}));

	/** Foundations snapped to a road end: quarter turns set with the scroll wheel (per hologram). */
	TMap<TWeakObjectPtr<const AFGHologram>, int32> GFoundationQuarter;
	TSet<TWeakObjectPtr<const AFGHologram>> GFoundationSnapped;

	/**
	 * Foundations next to a free road end or intersection end: the foundation's edge sits on the end
	 * face, its top level with the road, in 4 m steps across the end (road ends are whole foundations
	 * wide, so it lines up with the road's own grid). The scroll wheel turns it in 90 degree steps.
	 * Ramps: turned so the high side touches the road its top is level with the road (the ramp goes
	 * down away from it); turned around, the low side is (it goes up). Inverted ramps have a flat top.
	 */
	template <typename TScope, typename THologram>
	bool PlaceFoundationAtRoadEnd(TScope& Scope, THologram* Hologram, const FHitResult& Hit)
	{
		const AFGBuildableFoundation* Foundation = GetDefault<AFGBuildableFoundation>(Hologram->GetBuildClass().Get());
		UWorld* World = Hologram->GetWorld();
		GFoundationSnapped.Remove(Hologram);
		if (!Foundation || !World || Foundation->mDepth < 100.f || Foundation->mWidth < 100.f)
		{
			return false;
		}
		const int32 Quarter = ((GFoundationQuarter.FindRef(Hologram) % 4) + 4) % 4;
		const bool bSideways = (Quarter % 2) == 1;
		const float AlongSize = bSideways ? Foundation->mWidth : Foundation->mDepth;
		const float AcrossSize = bSideways ? Foundation->mDepth : Foundation->mWidth;
		const bool bInverted = Hologram->GetBuildClass()->GetName().Contains(TEXT("Inverted"));
		// Top of the side touching the road, above the origin (which is half way up).
		float TopAtRoad = Foundation->mHeight * 0.5f;
		if (Quarter == 2 && !bInverted)
		{
			TopAtRoad -= Foundation->mElevation; // the ramp's low side faces the road
		}

		TArray<FRMRoadEndRef> Ends;
		RMRoadUtils::FindFreeEnds(World, Hit.Location, AlongSize + 1200.f, 4, nullptr, Ends);
		for (const FRMRoadEndRef& End : Ends)
		{
			const FVector Out = FVector(End.Outward.X, End.Outward.Y, 0.f).GetSafeNormal();
			const FVector Right = FVector::CrossProduct(FVector::UpVector, Out);
			const FVector D = Hit.Location - End.Location;
			const float Along = FVector::DotProduct(D, Out);
			const float Across = FVector::DotProduct(D, Right);
			// Aiming at the ground (or a foundation) just beyond the end, or at the very end of the road.
			if (Along < -400.f || Along > AlongSize + 400.f
				|| FMath::Abs(Across) > End.Width * 0.5f + AcrossSize * 0.5f || FMath::Abs(D.Z) > 800.f)
			{
				continue;
			}
			const float Step = FMath::RoundToFloat(Across / 400.f) * 400.f;
			const FVector Location = End.Location + Right * Step + Out * (AlongSize * 0.5f) - FVector(0.f, 0.f, TopAtRoad);
			Hologram->SetActorLocationAndRotation(Location, FRotator(0.f, Out.Rotation().Yaw + 90.f * Quarter, 0.f));
			GFoundationSnapped.Add(Hologram);
			Scope.Cancel();
			return true;
		}
		return false;
	}

	/**
	 * The road end, intersection mouth or joint (two roads, or a road and a mouth, meeting) the aim is at, for the walls
	 * and poles (1.7.0): every end within 50 m (the aim can be far from the middle of a wide end), the one the aim is
	 * best inside of (nearest the end line, and within the end's width) wins. Joints give both ends: the nearer one wins.
	 */
	struct FSnapEnd
	{
		FRMRoadEndRef End;
		FVector Out;
		FVector Right;
		FVector D;
		float Along = 0.f;
		float Across = 0.f;
	};
	bool FindSnapEnd(UWorld* World, const FHitResult& Hit, float AlongBack, float AlongOut, float AcrossExtra, float Below, float Above,
		FSnapEnd& Best)
	{
		TArray<FRMRoadEndRef> Ends;
		RMRoadUtils::FindFreeEnds(World, Hit.Location, 5000.f, 0, nullptr, Ends, true);
		float BestScore = TNumericLimits<float>::Max();
		for (const FRMRoadEndRef& End : Ends)
		{
			FSnapEnd C;
			C.End = End;
			C.Out = FVector(End.Outward.X, End.Outward.Y, 0.f).GetSafeNormal();
			if (C.Out.IsNearlyZero())
			{
				continue;
			}
			C.Right = FVector::CrossProduct(FVector::UpVector, C.Out);
			C.D = Hit.Location - End.Location;
			C.Along = FVector::DotProduct(C.D, C.Out);
			C.Across = FVector::DotProduct(C.D, C.Right);
			const float Outside = FMath::Abs(C.Across) - End.Width * 0.5f;
			if (C.Along < -AlongBack || C.Along > AlongOut || Outside > AcrossExtra || C.D.Z > Above || C.D.Z < -Below)
			{
				continue;
			}
			// On a joint the aimed road's own end (aim behind its end line) wins over the other road's.
			const float Score = FMath::Abs(C.Along) + FMath::Max(0.f, Outside) * 2.f + (C.Along > 0.f ? 50.f : 0.f);
			if (Score < BestScore)
			{
				BestScore = Score;
				Best = C;
			}
		}
		return BestScore < TNumericLimits<float>::Max();
	}

	/** Walls snapped to a road end (1.7.0): turned 180 degrees with the scroll wheel (per hologram). */
	TMap<TWeakObjectPtr<const AFGHologram>, bool> GWallFlipped;
	TSet<TWeakObjectPtr<const AFGHologram>> GWallSnapped;

	/**
	 * Walls (every kind: plain, ramp, tilted, window, door, gate, conveyor...) at a free road end or intersection mouth (asked 2026-12-07):
	 * the wall stands across the end on the end line (half over the road, half beyond, as the game's walls on a
	 * foundation edge), its foot on the road's top, on one wall-wide section of the end at a time counted from its left
	 * edge (the last one kept inside the road; elsewhere with the game's nudge). Aimed below the
	 * road's top (at the slab's end face or the ground under it) it hangs down instead, its top level with the road:
	 * it covers the end face. The scroll wheel turns it 180 degrees.
	 */
	template <typename TScope, typename THologram>
	bool PlaceWallAtRoadEnd(TScope& Scope, THologram* Hologram, const FHitResult& Hit)
	{
		const AFGBuildableWall* Wall = GetDefault<AFGBuildableWall>(Hologram->GetBuildClass().Get());
		UWorld* World = Hologram->GetWorld();
		GWallSnapped.Remove(Hologram);
		if (!Wall || !World)
		{
			return false;
		}
		// Aiming at the road's last metres, the end face or the ground just beyond it.
		FSnapEnd Snap;
		if (FindSnapEnd(World, Hit, 400.f, 400.f, Wall->mWidth * 0.5f, Wall->mHeight + 400.f, Wall->mHeight + 200.f, Snap))
		{
			const FRMRoadEndRef& End = Snap.End;
			const FVector& Out = Snap.Out;
			const FVector& Right = Snap.Right;
			const FVector& D = Snap.D;
			const float Along = Snap.Along;
			const float Across = Snap.Across;
			// One wall-wide section of the end at a time, counted from its left edge (the last one kept inside the road); a
			// wall wider than 8 m (the roll-up gate) in 4 m steps, as on foundations; the automated gate and gate walls are
			// wall-sized and go like the other walls. Anywhere else with the game's nudge (H).
			const float Room = (End.Width - Wall->mWidth) * 0.5f;
			const float Section = Wall->mWidth > 801.f ? 400.f : Wall->mWidth; // wider than a wall (the roll-up gate): 4 m steps
			float Step = 0.f;
			if (Room > 0.f)
			{
				Step = FMath::Clamp(FMath::RoundToFloat((Across + Room) / Section) * Section - Room, -Room, Room);
			}
			const bool bHang = D.Z < -50.f && Along > -50.f; // below the top, at or beyond the end: covers the end face
			const FVector Location = End.Location + Right * Step - FVector(0.f, 0.f, bHang ? Wall->mHeight : 0.f);
			const float Yaw = Out.Rotation().Yaw + (GWallFlipped.FindRef(Hologram) ? 180.f : 0.f);
			Hologram->SetActorLocationAndRotation(Location, FRotator(0.f, Yaw, 0.f));
			GWallSnapped.Add(Hologram);
			Scope.Cancel();
			return true;
		}
		return false;
	}

	/** Poles snapped to a road end (1.7.0): quarter turns set with the scroll wheel (per hologram). */
	TMap<TWeakObjectPtr<const AFGHologram>, int32> GPoleQuarter;
	TSet<TWeakObjectPtr<const AFGHologram>> GPoleSnapped;

	/** Conveyor poles, pipeline supports and hypertube supports (normal and stackable) and the power poles: road end points. */
	bool IsRoadEndPole(const AFGHologram* Hologram)
	{
		const UClass* Build = Hologram ? Hologram->GetBuildClass().Get() : nullptr;
		if (!Build)
		{
			return false;
		}
		const FString Name = Build->GetName();
		if (Name.Contains(TEXT("Wall")) || Name.Contains(TEXT("Multi")))
		{
			return false;
		}
		return Name.Contains(TEXT("ConveyorPole")) || Name.Contains(TEXT("PipelineSupport")) || Name.Contains(TEXT("PipeSupport"))
			|| (Name.Contains(TEXT("Hyper")) && (Name.Contains(TEXT("Support")) || Name.Contains(TEXT("Pole")))) // hypertube supports
			|| Build->IsChildOf(AFGBuildablePowerPole::StaticClass());
	}

	/**
	 * Poles at a free road end or intersection mouth (asked 2026-12-07): a point every 1 m across the end, on the end
	 * line and the road's top, turned square to the end (along the road, so a belt or pipe from it carries on the road's
	 * line); the scroll wheel turns it in 90 degree steps. First step only (the pole's height step stays the game's).
	 */
	template <typename TScope, typename THologram>
	bool PlacePoleAtRoadEnd(TScope& Scope, THologram* Hologram, const FHitResult& Hit)
	{
		UWorld* World = Hologram->GetWorld();
		GPoleSnapped.Remove(Hologram);
		if (!World || !IsRoadEndPole(Hologram))
		{
			return false;
		}
		// Aiming at the road's last 3 m or the ground up to 3 m beyond the end, across the road's width.
		FSnapEnd Snap;
		if (FindSnapEnd(World, Hit, 300.f, 300.f, 50.f, 400.f, 400.f, Snap))
		{
			const FRMRoadEndRef& End = Snap.End;
			const FVector& Out = Snap.Out;
			const FVector& Right = Snap.Right;
			const float Across = Snap.Across;
			const float Half = End.Width * 0.5f;
			const float Step = FMath::Clamp(FMath::RoundToFloat((Across + Half) / 100.f) * 100.f - Half, -Half, Half);
			const int32 Quarter = ((GPoleQuarter.FindRef(Hologram) % 4) + 4) % 4;
			Hologram->SetActorLocationAndRotation(End.Location + Right * Step, FRotator(0.f, Out.Rotation().Yaw + 90.f * Quarter, 0.f));
			GPoleSnapped.Add(Hologram);
			Scope.Cancel();
			return true;
		}
		return false;
	}

	/**
	 * Conveyor poles, pipeline and hypertube supports on the side of a road or an intersection curb (1.7.0), like power
	 * poles and street lights: only while the snap key is held, on the edge point nearest the aim, turned along the edge
	 * (a belt or pipe from it runs along the road); the scroll wheel turns it in 90 degree steps.
	 */
	template <typename TScope, typename THologram>
	bool PlacePoleOnRoadSide(TScope& Scope, THologram* Hologram, const FHitResult& Hit)
	{
		if (!Hologram->GetWorld() || !IsRoadEndPole(Hologram) || KindOf(Hologram) == ESnapKind::PowerPole || !FRMSnapAccess::IsSnapHeld(Hologram))
		{
			return false;
		}
		static bool bInside = false; // the pipeline support's placement runs the pole's: do it once
		if (bInside)
		{
			return false;
		}
		FFenceLinePoint Line;
		if (!FindFenceLinePoint(Hologram->GetWorld(), Hit.Location, 800.f, Line, Hit.GetActor()))
		{
			return false;
		}
		bInside = true;
		Scope(Hologram, MoveHit(Hit, Line.Location));
		bInside = false;
		const int32 Quarter = ((GPoleQuarter.FindRef(Hologram) % 4) + 4) % 4;
		const FVector AlongEdge = FVector::CrossProduct(FVector::UpVector, Line.Inward);
		Hologram->SetActorLocationAndRotation(Line.Location, FRotator(0.f, AlongEdge.Rotation().Yaw + 90.f * Quarter, 0.f));
		GPoleSnapped.Add(Hologram);
		return true;
	}

	/** Sign holograms currently placed by us on a fence wall (no leg, one click). */
	TSet<TWeakObjectPtr<const AFGHologram>> GSignsOnWall;

	/** Scroll steps (45 degrees each) a sign on a wall is turned in its plane. */
	TMap<TWeakObjectPtr<const AFGHologram>, int32> GSignRoll;

	/** Correction between "facing" and the sign model's own front axis. */
	constexpr float SignYawOffset = -90.f;

	void SetSignPoleDisabled(AFGHologram* Sign, bool bDisabled)
	{
		for (AFGHologram* Child : Sign->GetHologramChildren())
		{
			if (Child && Child->IsA<AFGSignPoleHologram>())
			{
				Child->SetDisabled(bDisabled);
			}
		}
	}

	bool IsSignOnWall(const AFGHologram* Hologram)
	{
		return GSignsOnWall.Contains(Hologram);
	}

	// ---- Debug log of the game's sign hologram (prefix "RMSignLog"): how it places, snaps, adjusts height ----
	TAutoConsoleVariable<int32> CVarSignLog(TEXT("rm.SignLog"), 0, TEXT("Log what the game's sign hologram does (RMSignLog lines)."));

	FString DescribeSign(const AFGStandaloneSignHologram* H)
	{
		if (!H)
		{
			return TEXT("null");
		}
		uint8 Step = 255;
		if (const FProperty* P = FindFProperty<FProperty>(AFGStandaloneSignHologram::StaticClass(), TEXT("mBuildStep")))
		{
			Step = *P->ContainerPtrToValuePtr<uint8>(H);
		}
		FString Out = FString::Printf(TEXT("sign %s step=%d loc=%s rot=%s hidden=%d wall=%d"), *H->GetName(), Step,
			*H->GetActorLocation().ToCompactString(), *H->GetActorRotation().ToCompactString(), H->IsHidden() ? 1 : 0, IsSignOnWall(H) ? 1 : 0);
		for (const AFGHologram* Child : H->GetHologramChildren())
		{
			if (const AFGSignPoleHologram* Pole = Cast<AFGSignPoleHologram>(Child))
			{
				Out += FString::Printf(TEXT(" | pole loc=%s rot=%s hidden=%d disabled=%d height=%.0f dirZ=%.1f"), *Pole->GetActorLocation().ToCompactString(),
					*Pole->GetActorRotation().ToCompactString(), Pole->IsHidden() ? 1 : 0, Pole->IsDisabled() ? 1 : 0, Pole->GetPoleHeight(),
					const_cast<AFGSignPoleHologram*>(Pole)->GetDirectionZ());
			}
			else if (Child)
			{
				Out += FString::Printf(TEXT(" | child %s"), *Child->GetClass()->GetName());
			}
		}
		return Out;
	}

	FString DescribeHit(const FHitResult& Hit)
	{
		return FString::Printf(TEXT("hit actor=%s (%s) loc=%s normal=%s trace=%s->%s blocking=%d"),
			Hit.GetActor() ? *Hit.GetActor()->GetName() : TEXT("none"), Hit.GetActor() ? *Hit.GetActor()->GetClass()->GetName() : TEXT("-"),
			*Hit.ImpactPoint.ToCompactString(), *Hit.ImpactNormal.ToCompactString(), *Hit.TraceStart.ToCompactString(), *Hit.TraceEnd.ToCompactString(), Hit.bBlockingHit ? 1 : 0);
	}

	void SignLog(const TCHAR* Event, const AFGStandaloneSignHologram* H, const FHitResult* Hit = nullptr, const TCHAR* Extra = nullptr)
	{
		if (CVarSignLog.GetValueOnGameThread() == 0)
		{
			return;
		}
		UE_LOG(LogRoadMaker, Verbose, TEXT("RMSignLog %s: %s%s%s%s%s"), Event, *DescribeSign(H), Hit ? TEXT(" || ") : TEXT(""),
			Hit ? *DescribeHit(*Hit) : TEXT(""), Extra ? TEXT(" || ") : TEXT(""), Extra ? Extra : TEXT(""));
	}

	/** True if this hologram has not logged under this key for Interval seconds (keeps the log readable). */
	bool SignLogDue(const AFGHologram* Hologram, int32 Key, double Interval)
	{
		static TMap<uint64, double> LastLogged;
		double& Last = LastLogged.FindOrAdd(static_cast<uint64>(reinterpret_cast<UPTRINT>(Hologram)) * 8 + static_cast<uint64>(Key));
		const double Now = FPlatformTime::Seconds();
		if (Now - Last <= Interval)
		{
			return false;
		}
		Last = Now;
		return true;
	}


	/** Logs every static mesh the game's beam hologram is made of (to learn how the H-beam is built). */
	void BeamLog(const AFGHologram* Hologram)
	{
		if (CVarSignLog.GetValueOnGameThread() == 0 || !Hologram->GetBuildClass() || !Hologram->GetBuildClass()->GetName().Contains(TEXT("Beam")) || !SignLogDue(Hologram, 40, 2.0))
		{
			return;
		}
		UE_LOG(LogRoadMaker, Verbose, TEXT("RMBeamLog hologram %s buildClass=%s loc=%s rot=%s"), *Hologram->GetName(), Hologram->GetBuildClass() ? *Hologram->GetBuildClass()->GetName() : TEXT("none"), *Hologram->GetActorLocation().ToCompactString(), *Hologram->GetActorRotation().ToCompactString());
		TInlineComponentArray<UStaticMeshComponent*> Comps(Hologram);
		for (UStaticMeshComponent* C : Comps)
		{
			const UStaticMesh* M = C->GetStaticMesh();
			const FBoxSphereBounds B = C->Bounds;
			FString Mats;
			for (int32 i = 0; i < C->GetNumMaterials(); ++i)
			{
				Mats += (C->GetMaterial(i) ? C->GetMaterial(i)->GetPathName() : FString(TEXT("none"))) + TEXT(" ");
			}
			const UInstancedStaticMeshComponent* Inst = Cast<UInstancedStaticMeshComponent>(C);
			UE_LOG(LogRoadMaker, Verbose, TEXT("RMBeamLog  comp %s (%s) mesh=%s relLoc=%s relRot=%s relScale=%s worldExtent=%s instances=%d mats=%s"),
				*C->GetName(), *C->GetClass()->GetName(), M ? *M->GetPathName() : TEXT("none"), *C->GetRelativeLocation().ToCompactString(),
				*C->GetRelativeRotation().ToCompactString(), *C->GetRelativeScale3D().ToCompactString(), *B.BoxExtent.ToCompactString(),
				Inst ? Inst->GetInstanceCount() : 0, *Mats);
		}
	}

	/** Puts a sign on a surface: no leg, turned to face along Normal (and tilted with Slope), scroll rolls it. */
	template <typename TScope, typename THologram>
	void FinishSignPlacement(TScope& Scope, THologram* Hologram, const FVector& Location, const FVector& Normal, const FVector& Fwd, float Slope,
		const FVector* OrientedUp = nullptr)
	{
		// Facing: turned with the curve, and tilted with the wall's slope. The model's X axis runs
		// along the wall (SignYawOffset), Y towards the viewer.
		const FQuat Yawed = FRotator(0.f, Normal.Rotation().Yaw + SignYawOffset, 0.f).Quaternion();
		FVector AxisX = Yawed.GetAxisX();
		const FVector AxisY = Yawed.GetAxisY();
		AxisX = (AxisX + FVector(0.f, 0.f, Slope * (FVector::DotProduct(AxisX, Fwd) >= 0.f ? 1.f : -1.f))).GetSafeNormal();
		FQuat Base = FRotationMatrix::MakeFromXY(AxisX, AxisY).ToQuat();
		if (OrientedUp)
		{
			// A leaning face (the tunnel's arch, 1.5.0): the sign as on an upright face looking along X, turned onto the face.
			Base = FRotationMatrix::MakeFromXZ(Normal, *OrientedUp).ToQuat() * FRotator(0.f, SignYawOffset, 0.f).Quaternion();
		}
		// Scroll turns it in the plane of the wall, 45 degrees per step.
		const int32 Steps = GSignRoll.FindRef(Hologram);
		const FQuat Final = FQuat(Normal, FMath::DegreesToRadians(45.f * Steps)) * Base;

		GSignsOnWall.Add(Hologram);
		SetSignPoleDisabled(Hologram, true);
		Hologram->SetActorLocationAndRotation(Location, Final);
		Scope.Cancel();
	}

	/** Where a wall piece goes when you aim at a fence wall or the sign gantry: the face point, its normal and the wall's direction. */
	struct FWallFace
	{
		FVector Location = FVector::ZeroVector;
		FVector Normal = FVector::ForwardVector;
		FVector Fwd = FVector::ZeroVector; // horizontal direction along the wall (zero on the gantry)
		float Slope = 0.f;                 // how much the wall climbs along Fwd
		float Depth = 26.f;                // from the face to the middle of the wall (or beam / column)
		bool bOriented = false;            // the tunnel's arch: the face may lean, Up is the piece's up in it
		FVector Up = FVector::UpVector;
		float ScrollStep = 0.f;            // > 0: the scroll turns the piece in steps of this (curved beams: 45)
		FVector Along = FVector::ZeroVector; // curved beams: the beam's direction there (pillars follow it)
	};

	/**
	 * The near-vertical faces under a road or an intersection (1.8.0): the Side Slopes tool's straight walls, the single
	 * arch's and the bridge's walls and pillars. No snap points: the piece goes where it is aimed, flat on the face and
	 * upright, following the wall where it curves (the face's own normal there). The road's slab side is left to the game.
	 */
	/** Set while placing a piece that also goes under roads, arches and bridges (FindRoadWallFace's ceiling case). */
	bool GCeilingPiece = false;

	/** Fans, vents, signs, the single wall outlet and the hypertube / pipeline wall supports (1.8.0). */
	bool IsCeilingCapable(const FString& BuildName)
	{
		return BuildName.Contains(TEXT("Vent")) || BuildName.Contains(TEXT("Fan")) || BuildName.Contains(TEXT("Sign"))
			|| (BuildName.Contains(TEXT("PowerPoleWall")) && !BuildName.Contains(TEXT("Double")))
			|| BuildName.Contains(TEXT("WallSupport")) || BuildName.Contains(TEXT("SupportWall"));
	}

	bool FindRoadWallFace(const FHitResult& Hit, FWallFace& Out, bool bCeilings = false)
	{
		AActor* Actor = Hit.GetActor();
		if (bCeilings && Hit.ImpactNormal.Z < -0.3f && (Cast<ARMBuildableRoad>(Actor) || Cast<ARMBuildableIntersection>(Actor)))
		{
			// Ceiling pieces (large vents, fans) under a road, an arch or a bridge, like the pillars hanging there: flat
			// on the underside where aimed, its top along the road (1.8.0).
			FVector Fwd = Actor->GetActorForwardVector();
			if (const ARMBuildableRoad* Road = Cast<ARMBuildableRoad>(Actor))
			{
				TArray<FRMFrame> Frames;
				Road->GetWorldFrames(Frames, 100.f);
				float Best = TNumericLimits<float>::Max();
				for (const FRMFrame& F : Frames)
				{
					const float D = FVector::DistSquared2D(F.Pos, Hit.ImpactPoint);
					if (D < Best)
					{
						Best = D;
						Fwd = F.Fwd;
					}
				}
			}
			Out.Normal = Hit.ImpactNormal.GetSafeNormal();
			Out.Location = Hit.ImpactPoint;
			Out.Up = (Fwd - Out.Normal * FVector::DotProduct(Fwd, Out.Normal)).GetSafeNormal();
			Out.Fwd = Fwd.GetSafeNormal2D();
			Out.Slope = 0.f;
			Out.Depth = 0.f;
			Out.bOriented = true;
			return !Out.Up.IsNearlyZero();
		}
		if (FMath::Abs(Hit.ImpactNormal.Z) > 0.5f)
		{
			return false; // a top, an underside, a sloped bank
		}
		float Below = 0.f, Slab = 0.f;
		if (const ARMBuildableRoad* Road = Cast<ARMBuildableRoad>(Actor))
		{
			TArray<FRMFrame> Frames;
			Road->GetWorldFrames(Frames, 100.f);
			float Best = TNumericLimits<float>::Max();
			for (const FRMFrame& F : Frames)
			{
				const float D = FVector::DistSquared2D(F.Pos, Hit.ImpactPoint);
				if (D < Best)
				{
					Best = D;
					Below = F.Pos.Z - Hit.ImpactPoint.Z;
				}
			}
			Slab = Road->GetRoadHeight();
		}
		else if (const ARMBuildableIntersection* X = Cast<ARMBuildableIntersection>(Actor))
		{
			TArray<TArray<FVector>> Curbs;
			X->GetWorldCurbs(Curbs);
			float Best = TNumericLimits<float>::Max();
			for (const TArray<FVector>& Curb : Curbs)
			{
				for (const FVector& P : Curb)
				{
					const float D = FVector::DistSquared2D(P, Hit.ImpactPoint);
					if (D < Best)
					{
						Best = D;
						Below = P.Z - Hit.ImpactPoint.Z;
					}
				}
			}
			Slab = X->GetSlabHeight();
		}
		else
		{
			return false;
		}
		if (Below < Slab + 10.f)
		{
			return false; // the slab's own side (or above it)
		}
		Out.Normal = Hit.ImpactNormal.GetSafeNormal();
		Out.Location = Hit.ImpactPoint;
		Out.Up = (FVector::UpVector - Out.Normal * Out.Normal.Z).GetSafeNormal();
		Out.Fwd = FVector::CrossProduct(FVector::UpVector, Out.Normal).GetSafeNormal2D();
		Out.Slope = 0.f;
		Out.Depth = 25.f;
		Out.bOriented = true;
		return true;
	}

	/**
	 * A curved beam's side aimed at (1.8.0): like on the game's beams, one snap point on each side every 1 m (the middle
	 * of each metre along the curve, the middle of the face), the piece's up the beam's up on its sides and along the
	 * beam on its top and underside; the ends: none (beams and supports snap there).
	 */
	bool FindCurvedBeamSide(const ARMBuildableCurvedBeam* Beam, const FHitResult& Hit, FWallFace& Out)
	{
		TArray<FRMFrame> Frames;
		Beam->GetWorldFrames(Frames, 25.f);
		if (Frames.Num() < 2)
		{
			return false;
		}
		const float Length = Frames.Last().Dist;
		float Along = 0.f;
		float BestD = TNumericLimits<float>::Max();
		for (int32 I = 0; I + 1 < Frames.Num(); ++I)
		{
			const FVector A = Frames[I].Pos;
			const FVector Seg = Frames[I + 1].Pos - A;
			const float T = FMath::Clamp(FVector::DotProduct(Hit.Location - A, Seg) / FMath::Max(Seg.SizeSquared(), 1.f), 0.f, 1.f);
			const float D = FVector::DistSquared(A + Seg * T, Hit.Location);
			if (D < BestD)
			{
				BestD = D;
				Along = FMath::Lerp(Frames[I].Dist, Frames[I + 1].Dist, T);
			}
		}
		// An end face: not a side.
		if ((Along < 1.f || Along > Length - 1.f)
			&& FMath::Abs(FVector::DotProduct(Hit.ImpactNormal, Along < 1.f ? Frames[0].Fwd : Frames.Last().Fwd)) > 0.7f)
		{
			return false;
		}
		const float Snapped = Length < 100.f ? Length * 0.5f
			: FMath::Clamp((FMath::FloorToFloat(Along / 100.f) + 0.5f) * 100.f, 50.f, Length - 50.f);
		int32 I = 0;
		while (I < Frames.Num() - 2 && Frames[I + 1].Dist < Snapped)
		{
			++I;
		}
		const FRMFrame& A = Frames[I];
		const FRMFrame& B = Frames[I + 1];
		const float T = FMath::Clamp((Snapped - A.Dist) / FMath::Max(B.Dist - A.Dist, 0.01f), 0.f, 1.f);
		const FVector Pos = FMath::Lerp(A.Pos, B.Pos, T);
		const FVector Fwd = FMath::Lerp(A.Fwd, B.Fwd, T).GetSafeNormal();
		FVector Up = FMath::Lerp(A.Up, B.Up, T);
		Up = (Up - Fwd * FVector::DotProduct(Up, Fwd)).GetSafeNormal();
		const FVector Right = FVector::CrossProduct(Up, Fwd).GetSafeNormal();
		const FVector2D Half = ARMBuildableCurvedBeam::GetGameBeamMesh(Beam->GetClass()).HalfSection;
		const float OnRight = FVector::DotProduct(Hit.ImpactNormal, Right);
		const float OnUp = FVector::DotProduct(Hit.ImpactNormal, Up);
		if (FMath::Abs(OnRight) >= FMath::Abs(OnUp))
		{
			Out.Normal = Right * (OnRight >= 0.f ? 1.f : -1.f);
			Out.Depth = Half.X;
			Out.Up = Up; // on a side: upright with the beam
		}
		else
		{
			Out.Normal = Up * (OnUp >= 0.f ? 1.f : -1.f);
			Out.Depth = Half.Y;
			Out.Up = Fwd; // on the top or underside: along the beam
		}
		Out.Location = Pos + Out.Normal * Out.Depth;
		Out.Fwd = Fwd.GetSafeNormal2D();
		Out.Slope = 0.f;
		Out.bOriented = true;
		Out.ScrollStep = 45.f;
		Out.Along = Fwd;
		return true;
	}

	/** The scroll turn for a piece on Face (in its steps, if it has them). */
	float FaceScrollDegrees(const AFGHologram* Hologram, const FWallFace& Face)
	{
		const float D = FRMSnapAccess::ScrollDegrees(Hologram);
		return Face.ScrollStep > 0.f ? FMath::RoundToFloat(D / Face.ScrollStep) * Face.ScrollStep : D;
	}

	/** bAttachment: a wall attachment (not a sign): on the gantry it also takes the beam's underside and top (1.7.0). */
	bool FindWallFace(const FHitResult& Hit, FWallFace& Out, bool bAttachment = false)
	{
		if (const ARMBuildableCurvedBeam* CurvedBeam = Cast<ARMBuildableCurvedBeam>(Hit.GetActor()))
		{
			return FindCurvedBeamSide(CurvedBeam, Hit, Out);
		}
		if (Cast<ARMBuildableRoad>(Hit.GetActor()) || Cast<ARMBuildableIntersection>(Hit.GetActor()))
		{
			return FindRoadWallFace(Hit, Out, GCeilingPiece);
		}
		// The sign gantry: flat on the face you aim at, on the beam or a column, snap points every 2 m.
		if (ARMBuildableGantry* Gantry = Cast<ARMBuildableGantry>(Hit.GetActor()))
		{
			if (!bAttachment)
			{
				return Gantry->GetSignFace(Hit.Location, Hit.ImpactNormal, Out.Location, Out.Normal, &Out.Depth);
			}
			FVector Along;
			if (!Gantry->GetAttachFace(Hit.Location, Hit.ImpactNormal, Out.Location, Out.Normal, Out.Depth, Along))
			{
				return false;
			}
			if (!Along.IsNearlyZero())
			{
				// Under or on top of the beam, like on the game's beams: the piece's back on the face (its "out of the
				// wall" down or up), its up along the beam, so a hypertube / pipe support's ring and a wall outlet face
				// along the road; the scroll wheel turns it.
				Out.bOriented = true;
				Out.Up = Along;
			}
			return true;
		}
		// The tunnel's arch (1.5.0): nine snap points around it (every eighth of the arc), inside and outside.
		if (ARMBuildableTunnel* Tunnel = Cast<ARMBuildableTunnel>(Hit.GetActor()))
		{
			Out.bOriented = Tunnel->GetAttachFace(Hit.Location, Hit.ImpactNormal, Out.Location, Out.Normal, Out.Up, Out.Depth);
			Out.Fwd = FVector::ZeroVector;
			Out.Slope = 0.f;
			return Out.bOriented;
		}
		ARMBuildableFence* Wall = Cast<ARMBuildableFence>(Hit.GetActor());
		TArray<FRMFrame> Frames;
		if (Wall && Wall->IsWall())
		{
			Wall->GetWorldFrames(Frames, 25.f);
		}
		if (Frames.Num() < 2)
		{
			return false;
		}
		int32 Closest = 0;
		float Best = TNumericLimits<float>::Max();
		for (int32 I = 0; I < Frames.Num(); ++I)
		{
			const float D = FVector::DistSquared2D(Frames[I].Pos, Hit.Location);
			if (D < Best)
			{
				Best = D;
				Closest = I;
			}
		}
		const FRMFrame& Near = Frames[Closest];
		const FVector Right = Near.Right.GetSafeNormal2D();
		const FVector Fwd = Near.Fwd.GetSafeNormal2D();
		const FVector Fwd3 = Near.Fwd.GetSafeNormal();
		// Side: the face you hit (its normal), else where the aim point lies.
		float Side = FVector::DotProduct(Hit.ImpactNormal, Right);
		if (FMath::Abs(Side) < 0.3f)
		{
			Side = FVector::DotProduct(Hit.Location - Near.Pos, Right);
		}
		Side = Side >= 0.f ? 1.f : -1.f;
		const FVector Normal = Right * Side;

		// Along the wall: where you aim, on the wall's centre line (it climbs with the wall).
		const float Along = FVector::DotProduct(Hit.Location - Near.Pos, Fwd);
		const FVector OnLine = Near.Pos + Fwd3 * Along;
		// Heights 1 m apart from the bottom edge to the top edge: five on a 4 m wall, two (bottom, top) on a 1 m wall.
		const float Levels = Wall ? FMath::Max(1.f, FMath::RoundToFloat(Wall->GetHeight() / 100.f)) : 4.f;
		const float Level = FMath::Clamp(FMath::RoundToFloat((Hit.Location.Z - OnLine.Z) / 100.f), 0.f, Levels);
		const float HalfThickness = 25.f; // walls are 0.5 m thick
		Out.Depth = HalfThickness + 1.f;
		Out.Location = OnLine + Normal * Out.Depth;
		Out.Location.Z = OnLine.Z + 100.f * Level;
		Out.Normal = Normal;
		Out.Fwd = Fwd;
		Out.Slope = Fwd3.Z / FMath::Max(Fwd3.Size2D(), KINDA_SMALL_NUMBER);
		return true;
	}

	/**
	 * Signs on fence walls and the gantry (snap key held): the game's sign hologram does not know our
	 * walls. Aimed at one, the sign is placed here: flat on the face you aim at, turned and tilted with
	 * the curve, free along the wall and snapped every 1 m in height (5 levels on a 4 m wall), turned in
	 * its plane with the scroll wheel (45 degrees), without its leg, built with one click.
	 */
	template <typename TScope, typename THologram>
	bool PlaceSignOnFenceWall(TScope& Scope, THologram* Hologram, const FHitResult& Hit)
	{
		// Second step of a sign on a leg (the leg is down, the mouse sets the height): never jump onto a wall then,
		// whatever the aim crosses.
		if (!IsSignOnWall(Hologram))
		{
			const FProperty* StepProp = FindFProperty<FProperty>(AFGStandaloneSignHologram::StaticClass(), TEXT("mBuildStep"));
			const uint8 Step = StepProp ? *StepProp->ContainerPtrToValuePtr<uint8>(Hologram) : 0;
			if (Step == static_cast<uint8>(ESignHologramBuildStep::ESHBS_AdjustHeight))
			{
				return false;
			}
		}
		// Automatic on fence walls and the gantry; anywhere else the sign places normally (with its leg). Also under roads,
		// arches and bridges, facing down, its top along the road (1.8.0).
		FWallFace Face;
		GCeilingPiece = true;
		const bool bOnFace = FindWallFace(Hit, Face);
		GCeilingPiece = false;
		if (bOnFace)
		{
			FinishSignPlacement(Scope, Hologram, Face.Location, Face.Normal, Face.Fwd, Face.Slope, Face.bOriented ? &Face.Up : nullptr);
			return true;
		}
		if (GSignsOnWall.Remove(Hologram) > 0)
		{
			SetSignPoleDisabled(Hologram, false); // back to the game's own placement, with its leg
		}
		return false;
	}

	// ---- Wall attachments (conveyor / power / pipe wall mounts, wall holes...) on fence walls and the gantry ----
	TAutoConsoleVariable<float> CVarWallAttachYaw(TEXT("rm.WallAttachYaw"), 0.f, TEXT("Extra yaw (degrees) for wall attachments placed on fence walls / the gantry, if a piece sits turned."));
	TSet<TWeakObjectPtr<const AFGHologram>> GAttachOnWall;
	/** Beams started on one of our faces: their start and rotation (kept for the length step). */
	TMap<TWeakObjectPtr<const AFGHologram>, FTransform> GBeamOnFace;
	TAutoConsoleVariable<int32> CVarBeamAxis(TEXT("RM.BeamAxis"), 0, TEXT("Beams on our walls: the beam's length runs along its local X (0) or Z (1)."));

	/** The belt carriers stay level with the world, everything else tilts with the wall. */
	bool IsLevelWallPiece(const AFGHologram* Hologram)
	{
		const UClass* Build = Hologram->GetBuildClass();
		if (!Build)
		{
			return false;
		}
		const FString Name = Build->GetName();
		return (Name.Contains(TEXT("Conveyor")) && (Name.Contains(TEXT("Wall")) || Name.Contains(TEXT("Hole")))) || Name.Contains(TEXT("Ladder"));
	}

	/** Ladders sit on the face of the wall, 25 cm out from it; everything else goes on its middle line. */
	constexpr float LadderStandOff = 25.f;
	bool IsFaceMountedPiece(const AFGHologram* Hologram)
	{
		return Hologram->GetBuildClass() && Hologram->GetBuildClass()->GetName().Contains(TEXT("Ladder"));
	}

	/** The wall flood light: a wall accessory too (its hologram is the game's flood light hologram, not a wall attachment). */
	bool IsWallFloodlight(const AFGHologram* Hologram)
	{
		const UClass* Build = Hologram ? Hologram->GetBuildClass() : nullptr;
		return Build && Build->GetName().Contains(TEXT("Floodlight")) && Build->GetName().Contains(TEXT("Wall"));
	}

	/** Other pieces that mount on walls without being wall attachments: fans, vents, ladders and the beam connectors / supports. */
	bool IsExtraWallPiece(const AFGHologram* Hologram)
	{
		if (!Hologram->GetBuildClass() || Hologram->IsA<AFGBeamHologram>() || Hologram->IsA<AFGWallAttachmentHologram>())
		{
			return false;
		}
		const FString Name = Hologram->GetBuildClass()->GetName();
		return Name.Contains(TEXT("Fan")) || Name.Contains(TEXT("Vent")) || Name.Contains(TEXT("Ladder")) || Name.Contains(TEXT("Beam"));
	}

	/** A curved beam's end face aimed at (1.8.0): the game's beams start there, continuing it (its up kept). */
	bool FindCurvedBeamEnd(const FHitResult& Hit, FWallFace& Out)
	{
		const ARMBuildableCurvedBeam* Beam = Cast<ARMBuildableCurvedBeam>(Hit.GetActor());
		if (!Beam)
		{
			return false;
		}
		for (int32 Which = 0; Which < 2; ++Which)
		{
			FVector Centre, Dir, Up;
			Beam->GetWorldEnd(Which, Centre, Dir, Up);
			if (FVector::Dist(Centre, Hit.Location) < 90.f && FVector::DotProduct(Hit.ImpactNormal, Dir) > 0.7f)
			{
				Out.Location = Centre;
				Out.Normal = Dir;
				Out.Up = Up;
				Out.bOriented = true;
				Out.Fwd = FVector::ZeroVector;
				Out.Slope = 0.f;
				Out.Depth = 0.f;
				return true;
			}
		}
		return false;
	}

	/** The game's beam connectors (single and double). */
	bool IsBeamConnector(const AFGHologram* Hologram)
	{
		const UClass* Build = Hologram ? Hologram->GetBuildClass().Get() : nullptr;
		return Build && Build->GetName().Contains(TEXT("Beam")) && Build->GetName().Contains(TEXT("Connector"));
	}

	/** The game's beam support. */
	bool IsBeamSupport(const AFGHologram* Hologram)
	{
		const UClass* Build = Hologram ? Hologram->GetBuildClass().Get() : nullptr;
		return Build && Build->GetName().Contains(TEXT("Beam")) && Build->GetName().Contains(TEXT("Support"));
	}

	/**
	 * Beam supports on a curved beam's end (1.8.0): the way a curved beam's end sits on a support, the other way round:
	 * the support's base (origin) on the end's centre, its Z into the beam, its X the beam's up; scroll turns it.
	 */
	template <typename TScope, typename THologram>
	bool PlaceSupportOnCurvedBeamEnd(TScope& Scope, THologram* Hologram, const FHitResult& Hit)
	{
		FWallFace End;
		if (!FindCurvedBeamEnd(Hit, End))
		{
			return false;
		}
		const FVector Into = -End.Normal;
		const FQuat Base = FRotationMatrix::MakeFromZX(Into, End.Up).ToQuat();
		Hologram->SetActorLocationAndRotation(End.Location, FQuat(Into, FMath::DegreesToRadians(FRMSnapAccess::ScrollDegrees(Hologram))) * Base);
		GAttachOnWall.Add(Hologram);
		Scope.Cancel();
		return true;
	}

	/** Beam connectors on a curved beam (1.8.0): on its centre line where the aim is nearest, turned with the curve. */
	template <typename TScope, typename THologram>
	bool PlaceConnectorOnCurvedBeam(TScope& Scope, THologram* Hologram, const FHitResult& Hit)
	{
		const ARMBuildableCurvedBeam* Beam = Cast<ARMBuildableCurvedBeam>(Hit.GetActor());
		if (!Beam)
		{
			return false;
		}
		TArray<FRMFrame> Frames;
		Beam->GetWorldFrames(Frames, 25.f);
		if (Frames.Num() < 2)
		{
			return false;
		}
		// Smoothly along the centre line: the aim's nearest point on it (between the samples); near an end (within 1 m)
		// it snaps to sit flush with the end (its middle half a metre in), and it never hangs over an end.
		const float Length = Frames.Last().Dist;
		float Along = 0.f;
		float BestD = TNumericLimits<float>::Max();
		for (int32 I = 0; I + 1 < Frames.Num(); ++I)
		{
			const FVector A = Frames[I].Pos;
			const FVector Seg = Frames[I + 1].Pos - A;
			const float T = FMath::Clamp(FVector::DotProduct(Hit.Location - A, Seg) / FMath::Max(Seg.SizeSquared(), 1.f), 0.f, 1.f);
			const float D = FVector::DistSquared(A + Seg * T, Hit.Location);
			if (D < BestD)
			{
				BestD = D;
				Along = FMath::Lerp(Frames[I].Dist, Frames[I + 1].Dist, T);
			}
		}
		constexpr float EndInset = 50.f; // half a connector
		constexpr float EndZone = 100.f;
		if (Length > 2.f * EndInset)
		{
			Along = Along < EndZone ? EndInset : (Along > Length - EndZone ? Length - EndInset : Along);
		}
		else
		{
			Along = Length * 0.5f;
		}
		int32 I = 0;
		while (I < Frames.Num() - 2 && Frames[I + 1].Dist < Along)
		{
			++I;
		}
		const FRMFrame& A = Frames[I];
		const FRMFrame& B = Frames[I + 1];
		const float T = FMath::Clamp((Along - A.Dist) / FMath::Max(B.Dist - A.Dist, 0.01f), 0.f, 1.f);
		const FVector Pos = FMath::Lerp(A.Pos, B.Pos, T);
		const FVector Fwd = FMath::Lerp(A.Fwd, B.Fwd, T).GetSafeNormal();
		FVector Up = FMath::Lerp(A.Up, B.Up, T);
		Up = (Up - Fwd * FVector::DotProduct(Up, Fwd)).GetSafeNormal();
		// As on the game's beams: its X along the beam, Z its up (checked in game); scroll turns it about the beam.
		const FQuat BeamRot = FRotationMatrix::MakeFromXZ(Fwd, Up).ToQuat();
		const FQuat Rot = FQuat(Fwd, FMath::DegreesToRadians(FRMSnapAccess::ScrollDegrees(Hologram))) * BeamRot;
		Hologram->SetActorLocationAndRotation(Pos, Rot);
		GAttachOnWall.Add(Hologram); // the game's surface checks are dropped (see ValidatePlacementAndCost)
		Scope.Cancel();
		return true;
	}

	/** Puts a wall attachment flat on a fence wall or gantry face, no snap key needed. */
	template <typename TScope, typename THologram>
	bool PlaceAttachmentOnWall(TScope& Scope, THologram* Hologram, const FHitResult& Hit)
	{
		FWallFace Face;
		const FString BuildName = Hologram->GetBuildClass() ? Hologram->GetBuildClass()->GetName() : FString();
		GCeilingPiece = IsCeilingCapable(BuildName);
		const bool bFound = Hologram->GetWorld() && FindWallFace(Hit, Face, true);
		GCeilingPiece = false;
		if (!bFound)
		{
			GAttachOnWall.Remove(Hologram);
			return false;
		}
		if (Hologram->GetBuildClass() && Hologram->GetBuildClass()->GetName().Contains(TEXT("Beam")) && Hologram->GetBuildClass()->GetName().Contains(TEXT("Support")))
		{
			// The beam support stands on the face like the big pillar support: its up out of the face, its base on it,
			// lined up with the wall's course (tilted with its slope; up the arch on the tunnel); scroll turns it.
			FVector Along = Face.bOriented ? Face.Up
				: (Face.Fwd.IsNearlyZero() ? FVector::UpVector : (Face.Fwd + FVector::UpVector * Face.Slope).GetSafeNormal());
			const FQuat Base = FRotationMatrix::MakeFromZX(Face.Normal, Along).ToQuat();
			Hologram->SetActorLocationAndRotation(Face.Location, FQuat(Face.Normal, FMath::DegreesToRadians(FaceScrollDegrees(Hologram, Face))) * Base);
			GAttachOnWall.Add(Hologram);
			Scope.Cancel();
			return true;
		}
		if (Face.bOriented)
		{
			// The tunnel's arch: flat on the (leaning) face, its top up the arch; the scroll wheel turns it on the face.
			const FQuat OnFace = FRotationMatrix::MakeFromXZ(Face.Normal, Face.Up).ToQuat();
			const float InArch = IsFaceMountedPiece(Hologram) ? -LadderStandOff : IsWallFloodlight(Hologram) ? 0.f : Face.Depth;
			Hologram->SetActorLocationAndRotation(Face.Location - Face.Normal * InArch,
				FQuat(Face.Normal, FMath::DegreesToRadians(FaceScrollDegrees(Hologram, Face))) * OnFace);
			GAttachOnWall.Add(Hologram);
			Scope.Cancel();
			return true;
		}
		const bool bLevel = IsLevelWallPiece(Hologram);
		const FQuat Base = FRotator(0.f, Face.Normal.Rotation().Yaw + CVarWallAttachYaw.GetValueOnGameThread(), 0.f).Quaternion();
		float Turn = 0.f;
		if (!bLevel)
		{
			// Tilts with a climbing wall, and the scroll wheel turns it in the plane of the wall.
			const float SideSign = FVector::CrossProduct(Face.Normal, Face.Fwd).Z >= 0.f ? 1.f : -1.f;
			Turn = FMath::RadiansToDegrees(FMath::Atan(Face.Slope)) * SideSign + FRMSnapAccess::ScrollDegrees(Hologram);
		}
		// The piece's origin goes on the middle of the wall, so two-sided pieces show on both faces and
		// the back of a one-sided one is hidden inside it.
		const float In = IsFaceMountedPiece(Hologram) ? -LadderStandOff : IsWallFloodlight(Hologram) ? 0.f : Face.Depth; // the flood light's back on the face
		Hologram->SetActorLocationAndRotation(Face.Location - Face.Normal * In, FQuat(Face.Normal, FMath::DegreesToRadians(Turn)) * Base);
		if (!GAttachOnWall.Contains(Hologram))
		{
			GAttachOnWall.Add(Hologram);
			if (CVarSignLog.GetValueOnGameThread() != 0)
			{
				UE_LOG(LogRoadMaker, Verbose, TEXT("RMWallLog: %s (%s) placed on %s, level=%d normal=%s"), *Hologram->GetName(),
					Hologram->GetBuildClass() ? *Hologram->GetBuildClass()->GetName() : TEXT("?"), *GetNameSafe(Hit.GetActor()), bLevel ? 1 : 0, *Face.Normal.ToCompactString());
			}
		}
		Scope.Cancel();
		return true;
	}

	/** After the game's placement check: on our walls, drop what only means "this is not a game wall". */
	void FixAttachmentValidity(AFGHologram* Hologram)
	{
		if (!GAttachOnWall.Contains(Hologram))
		{
			return;
		}
		TArray<TSubclassOf<UFGConstructDisqualifier>> Found;
		Hologram->GetConstructDisqualifiers(Found);
		Hologram->ResetConstructDisqualifiers();
		for (const TSubclassOf<UFGConstructDisqualifier>& D : Found)
		{
			const FString Name = D ? D->GetName() : FString();
			const bool bKeep = Name.Contains(TEXT("Clearance")) || Name.Contains(TEXT("Overlap")) || Name.Contains(TEXT("Encroach")) || Name.Contains(TEXT("Afford"));
			if (CVarSignLog.GetValueOnGameThread() != 0 && SignLogDue(Hologram, 50, 1.0))
			{
				UE_LOG(LogRoadMaker, Verbose, TEXT("RMWallLog: disqualifier %s %s"), *Name, bKeep ? TEXT("kept") : TEXT("dropped (we place it on our wall)"));
			}
			if (bKeep && D)
			{
				Hologram->AddConstructDisqualifier(D);
			}
		}
	}

	/**
	 * Our surfaces that act as a game wall (fence wall faces) or ceiling (road / intersection undersides). The belt and the
	 * power line keep their floor pole while it takes the surface and fall back to the wall / ceiling piece when it does
	 * not (seen 2026-11-22: the game's poles refuse its walls): so the floor poles refuse these, the wall pieces take them.
	 */
	bool IsOurWallOrCeiling(const FHitResult& Hit);

	bool FindRoadUnderside(const FHitResult& Hit, FVector& OutLocation, FVector& OutFwd);

	/**
	 * The belt's end support on our surfaces (1.5.0): the game picks its wall / ceiling mount only for its own walls and
	 * foundations (by their class). Aiming at one of our fence wall faces the floor pole at the end being placed is
	 * swapped for the wall mount, under a road or intersection for the ceiling mount; the mount is placed by our snapping,
	 * given to the belt as its end connection, and the belt re-routes to it. Anywhere else the game's choice stays.
	 * (Tested 2026-11-22 with a forced console version: snaps on our points.) "RM.BeltSupport 0" turns it off.
	 */
	bool GBeltSupportOnOurSurfaces = true;
	FAutoConsoleCommandWithWorldAndArgs GRMBeltSupport(
		TEXT("RM.BeltSupport"),
		TEXT("Belt wall / ceiling mounts on Road Maker walls and roads: 1 on (default), 0 off."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld*)
		{
			GBeltSupportOnOurSurfaces = Args.Num() > 0 ? FCString::Atoi(*Args[0]) != 0 : !GBeltSupportOnOurSurfaces;
			UE_LOG(LogRoadMaker, Display, TEXT("Support: belt mounts on our walls and roads %s"), GBeltSupportOnOurSurfaces ? TEXT("on") : TEXT("off"));
		}));

	struct FRMBeltAccess : public AFGConveyorBeltHologram
	{
		static void Regenerate(AFGConveyorBeltHologram* Belt, const FHitResult& Hit)
		{
			static_cast<FRMBeltAccess*>(Belt)->GenerateAndUpdateSpline(Hit);
		}
	};

	/** Element Index of one of the belt's two-element hologram / connection arrays (private in the game, by name). */
	UObject* GetBeltArray(const AFGConveyorBeltHologram* Belt, const TCHAR* Name, int32 Index)
	{
		const FObjectPropertyBase* P = FindFProperty<FObjectPropertyBase>(AFGConveyorBeltHologram::StaticClass(), Name);
		return P && Index < P->ArrayDim ? P->GetObjectPropertyValue(P->ContainerPtrToValuePtr<void>(Belt, Index)) : nullptr;
	}
	void SetBeltArray(AFGConveyorBeltHologram* Belt, const TCHAR* Name, int32 Index, UObject* Value)
	{
		const FObjectPropertyBase* P = FindFProperty<FObjectPropertyBase>(AFGConveyorBeltHologram::StaticClass(), Name);
		if (P && Index < P->ArrayDim)
		{
			P->SetObjectPropertyValue(P->ContainerPtrToValuePtr<void>(Belt, Index), Value);
		}
	}

	void ForceBeltSupport(AFGConveyorBeltHologram* Belt, const FHitResult& Hit)
	{
		if (!GBeltSupportOnOurSurfaces)
		{
			return;
		}
		FVector L;
		FVector F;
		FWallFace Face;
		int32 Mode = 0;
		if (FindRoadUnderside(Hit, L, F))
		{
			Mode = 2;
		}
		else if (FMath::Abs(Hit.ImpactNormal.Z) < 0.5f && FindWallFace(Hit, Face))
		{
			Mode = 1;
		}
		if (Mode == 0)
		{
			return; // not our surface: the game's choice (its walls and foundations snap as usual)
		}
		const TCHAR* TargetName = Mode == 1 ? TEXT("mChildWallPoleHologram") : TEXT("mChildCeilingPoleHologram");
		const TCHAR* ConnName = Mode == 1 ? TEXT("mChildWallPoleSnapConnection") : TEXT("mChildCeilingPoleSnapConnection");
		for (int32 I = 0; I < 2; ++I)
		{
			// The end being placed: the one whose support is shown now.
			AFGHologram* Shown = nullptr;
			for (const TCHAR* Name : { TEXT("mChildPoleHologram"), TEXT("mChildWallPoleHologram"), TEXT("mChildCeilingPoleHologram") })
			{
				AFGHologram* H = Cast<AFGHologram>(GetBeltArray(Belt, Name, I));
				if (H && !H->IsDisabled())
				{
					Shown = H;
				}
			}
			AFGHologram* Target = Cast<AFGHologram>(GetBeltArray(Belt, TargetName, I));
			if (!Shown || !Target)
			{
				continue;
			}
			if (Shown != Target)
			{
				Shown->SetDisabled(true);
				Shown->SetActorHiddenInGame(true);
				Target->SetDisabled(false);
				Target->SetActorHiddenInGame(false);
			}
			Target->SetHologramLocationAndRotation(Hit); // our snapping: fence wall face / road underside
			UFGFactoryConnectionComponent* Conn = Target->FindComponentByClass<UFGFactoryConnectionComponent>();
			SetBeltArray(Belt, ConnName, I, Conn);
			FRMBeltAccess::Regenerate(Belt, Hit);
			static double LastLog = 0.0;
			if (FPlatformTime::Seconds() - LastLog > 1.0)
			{
				LastLog = FPlatformTime::Seconds();
				UE_LOG(LogRoadMaker, Verbose, TEXT("Support: forced end %d to %s at %s (connection %s at %s)"), I, *Target->GetClass()->GetName(),
					*Target->GetActorLocation().ToCompactString(), *GetNameSafe(Conn), Conn ? *Conn->GetComponentLocation().ToCompactString() : TEXT("-"));
			}
			return;
		}
	}

	/**
	 * The power line's automatic pole on our surfaces (1.5.0), like the belt's mounts: the game swaps its pole for the
	 * wall outlet only on its own walls / foundations. Aiming at one of our fence wall faces or a road / intersection
	 * underside, while the automatic pole is the active one: the wall outlet instead (placed by our snapping), made the
	 * line's active pole, its connection the end of the cable being placed. "RM.BeltSupport 0" turns it off too.
	 */
	void ForceWireSupport(AFGWireHologram* Wire, const FHitResult& Hit)
	{
		if (!GBeltSupportOnOurSurfaces || !IsOurWallOrCeiling(Hit))
		{
			return;
		}
		const UClass* WireClass = AFGWireHologram::StaticClass();
		const FObjectPropertyBase* PoleProp = FindFProperty<FObjectPropertyBase>(WireClass, TEXT("mPowerPole"));
		const FObjectPropertyBase* SocketProp = FindFProperty<FObjectPropertyBase>(WireClass, TEXT("mPowerPoleWall"));
		const FObjectPropertyBase* ActiveProp = FindFProperty<FObjectPropertyBase>(WireClass, TEXT("mActivePoleHologram"));
		const FIntProperty* CurrentProp = FindFProperty<FIntProperty>(WireClass, TEXT("mCurrentConnection"));
		if (!PoleProp || !SocketProp || !ActiveProp || !CurrentProp)
		{
			return;
		}
		AFGHologram* Pole = Cast<AFGHologram>(PoleProp->GetObjectPropertyValue_InContainer(Wire));
		AFGPowerPoleWallHologram* Socket = Cast<AFGPowerPoleWallHologram>(SocketProp->GetObjectPropertyValue_InContainer(Wire));
		UObject* Active = ActiveProp->GetObjectPropertyValue_InContainer(Wire);
		if (!Pole || !Socket || (Active != Pole && Active != Socket))
		{
			return; // snapped to an existing connection: nothing to place
		}
		if (Active == Pole)
		{
			Pole->SetDisabled(true);
			Pole->SetActorHiddenInGame(true);
			Socket->SetDisabled(false);
			Socket->SetActorHiddenInGame(false);
			ActiveProp->SetObjectPropertyValue_InContainer(Wire, Socket);
		}
		Socket->SetHologramLocationAndRotation(Hit); // our snapping: fence wall face / road underside
		const int32 Current = CurrentProp->GetPropertyValue_InContainer(Wire);
		Wire->SetConnection(Current, Socket->GetSnapConnection());
		static double LastLog = 0.0;
		if (FPlatformTime::Seconds() - LastLog > 1.0)
		{
			LastLog = FPlatformTime::Seconds();
			UE_LOG(LogRoadMaker, Verbose, TEXT("Support: wire end %d on a wall outlet at %s (connection %s)"), Current,
				*Socket->GetActorLocation().ToCompactString(), *GetNameSafe(Socket->GetSnapConnection()));
		}
	}

	/** Ceiling lights, the conveyor ceiling mount and the single wall outlets: they go under our roads (1.5.0). */
	bool IsUnderRoadPiece(const AFGHologram* Hologram)
	{
		const UClass* Build = Hologram ? Hologram->GetBuildClass().Get() : nullptr;
		if (!Build)
		{
			return false;
		}
		const FString Name = Build->GetName();
		return Name.Contains(TEXT("CeilingLight")) || Name.Contains(TEXT("ConveyorCeiling"))
			|| (Name.Contains(TEXT("PowerPoleWall")) && !Name.Contains(TEXT("Double")));
	}

	/** Aiming at the underside of one of our roads or intersections: where, and the road's direction there. */
	bool FindRoadUnderside(const FHitResult& Hit, FVector& OutLocation, FVector& OutFwd)
	{
		AActor* Actor = Hit.GetActor();
		if (Hit.ImpactNormal.Z > -0.5f || !Actor)
		{
			return false;
		}
		if (const ARMBuildableRoad* Road = Cast<ARMBuildableRoad>(Actor))
		{
			TArray<FRMFrame> Frames;
			Road->GetWorldFrames(Frames, 100.f);
			float Best = TNumericLimits<float>::Max();
			OutFwd = Road->GetActorForwardVector();
			for (const FRMFrame& F : Frames)
			{
				const float D = FVector::DistSquared(F.Pos, Hit.ImpactPoint);
				if (D < Best)
				{
					Best = D;
					OutFwd = F.Fwd;
				}
			}
		}
		else if (Cast<ARMBuildableIntersection>(Actor))
		{
			OutFwd = Actor->GetActorForwardVector();
		}
		else if (const ARMBuildableTunnel* Tunnel = Cast<ARMBuildableTunnel>(Actor))
		{
			OutFwd = Tunnel->GetDirectionAt(Hit.ImpactPoint); // the inside of a tunnel's arch, near its top (1.5.0)
		}
		else
		{
			return false;
		}
		OutFwd = FVector(OutFwd.X, OutFwd.Y, 0.f).GetSafeNormal();
		OutLocation = Hit.ImpactPoint;
		return !OutFwd.IsNearlyZero();
	}

	bool IsOurWallOrCeiling(const FHitResult& Hit)
	{
		FVector L;
		FVector F;
		FWallFace Face;
		return FindRoadUnderside(Hit, L, F) || (FMath::Abs(Hit.ImpactNormal.Z) < 0.5f && FindWallFace(Hit, Face));
	}

	/** A floor pole the belt / power line puts at its end (not the wall or ceiling pieces). */
	bool IsFloorPole(const AFGHologram* Hologram)
	{
		const UClass* Build = Hologram ? Hologram->GetBuildClass().Get() : nullptr;
		if (!Build)
		{
			return false;
		}
		const FString Name = Build->GetName();
		return (Name.Contains(TEXT("ConveyorPole")) && !Name.Contains(TEXT("Wall")) && !Name.Contains(TEXT("Stackable")))
			|| (Name.Contains(TEXT("PowerPole")) && !Name.Contains(TEXT("Wall")));
	}

	/**
	 * Under a road: hanging from its underside like from a ceiling, lined up with the road (the scroll wheel turns
	 * ceiling lights and the belt mount). The single wall outlet goes on the underside facing down. The game's own
	 * "no surface" checks are dropped like for the wall attachments (FixAttachmentValidity).
	 */
	template <typename TScope, typename THologram>
	bool PlaceUnderRoad(TScope& Scope, THologram* Hologram, const FHitResult& Hit)
	{
		FVector Location, Fwd;
		if (!IsUnderRoadPiece(Hologram) || !FindRoadUnderside(Hit, Location, Fwd))
		{
			return false;
		}
		const FString Name = Hologram->GetBuildClass()->GetName();
		if (Name.Contains(TEXT("PowerPoleWall")) && Cast<ARMBuildableTunnel>(Hit.GetActor()))
		{
			return false; // the wall outlet in a tunnel: on the arch's snap points (PlaceAttachmentOnWall)
		}
		FRotator Rotation;
		if (Name.Contains(TEXT("PowerPoleWall")))
		{
			// A wall piece's front is its X axis: out of the underside (down; under an arch square to it, following its
			// curve, 1.8.0), its top along the road.
			const FVector Out = Hit.ImpactNormal.GetSafeNormal();
			const FVector Top = (Fwd - Out * FVector::DotProduct(Fwd, Out)).GetSafeNormal();
			Rotation = FRotationMatrix::MakeFromXZ(Out, Top.IsNearlyZero() ? Fwd : Top).Rotator();
		}
		else
		{
			// The belt mount stands like a floor pole: upside down, hanging from the road (tested 2026-11-22).
			const float Roll = Name.Contains(TEXT("ConveyorCeiling")) ? 180.f : 0.f;
			Rotation = FRotator(0.f, Fwd.Rotation().Yaw + FRMSnapAccess::ScrollDegrees(Hologram), Roll);
		}
		Hologram->SetActorLocationAndRotation(Location, Rotation);
		GAttachOnWall.Add(Hologram);
		Scope.Cancel();
		return true;
	}

	/**
	 * Foundations, ramps and frames aimed at the top of one of our roads or intersections sit on it, aimed at the underside
	 * they hang below it, top against it (the game puts their middle on the surface, as their origin is half way up).
	 */
	template <typename TScope, typename THologram>
	bool PlaceFoundationOnRoad(TScope& Scope, THologram* Hologram, const FHitResult& Hit)
	{
		AActor* Actor = Hit.GetActor();
		const AFGBuildableFoundation* Foundation = GetDefault<AFGBuildableFoundation>(Hologram->GetBuildClass().Get());
		const bool bOnTop = Hit.ImpactNormal.Z > 0.5f;
		const bool bUnder = Hit.ImpactNormal.Z < -0.5f;
		if (!Foundation || !Actor || (!bOnTop && !bUnder) || (!Cast<ARMBuildableRoad>(Actor) && !Cast<ARMBuildableIntersection>(Actor)))
		{
			return false;
		}
		Scope(Hologram, Hit); // the game's placement (its grid, rotation), then up / down by half its height
		FVector Location = Hologram->GetActorLocation();
		Location.Z = Hit.ImpactPoint.Z + Foundation->mHeight * (bOnTop ? 0.5f : -0.5f);
		Hologram->SetActorLocation(Location);
		return true;
	}

	/**
	 * Pillars (and the big pillar support) on our pieces, like the game's on its floors and walls (1.5.0): the base on
	 * the surface, the pillar along its direction. On a road or intersection (top or underside) the road's surface there:
	 * tilted with a sloped road, hanging under it. On a fence wall face: out of the wall, on its snap points, following the
	 * wall where it curves. The scroll wheel turns it round its own axis.
	 */
	template <typename TScope, typename THologram>
	bool PlacePillarOnOurPiece(TScope& Scope, THologram* Hologram, const FHitResult& Hit)
	{
		if (!Hologram->template IsA<AFGPillarHologram>())
		{
			return false;
		}
		AActor* Actor = Hit.GetActor();
		FVector Location;
		FVector Up;
		FVector Along;
		FWallFace Face;
		if (Cast<ARMBuildableCurvedBeam>(Actor) && FindWallFace(Hit, Face))
		{
			// A curved beam: on its snap points (every 1 m each side), out of the face, its X along the beam there (it
			// turns and climbs with the curve).
			Location = Face.Location;
			Up = Face.Normal;
			Along = Face.Along.IsNearlyZero() ? Face.Up : Face.Along;
		}
		else if (Cast<ARMBuildableTunnel>(Actor) && FindWallFace(Hit, Face))
		{
			// The tunnel's arch: on its nine snap points, out of the (leaning) face, along the arch's up there.
			Location = Face.Location;
			Up = Face.Normal;
			Along = Face.Up;
		}
		else if (Actor && (Cast<ARMBuildableRoad>(Actor) || Cast<ARMBuildableIntersection>(Actor)) && FMath::Abs(Hit.ImpactNormal.Z) > 0.5f)
		{
			Location = Hit.ImpactPoint;
			Up = Hit.ImpactNormal.GetSafeNormal();
			FVector Fwd = Actor->GetActorForwardVector();
			if (const ARMBuildableRoad* Road = Cast<ARMBuildableRoad>(Actor))
			{
				TArray<FRMFrame> Frames;
				Road->GetWorldFrames(Frames, 100.f);
				float Best = TNumericLimits<float>::Max();
				for (const FRMFrame& F : Frames)
				{
					const float D = FVector::DistSquared(F.Pos, Hit.ImpactPoint);
					if (D < Best)
					{
						Best = D;
						Fwd = F.Fwd;
					}
				}
			}
			Along = Fwd;
		}
		else if (FMath::Abs(Hit.ImpactNormal.Z) < 0.5f && FindWallFace(Hit, Face))
		{
			Location = Face.Location;
			Up = Face.Normal;
			// Along the wall as it climbs (tilted with a sloped wall, like the wall attachments).
			Along = Face.Fwd.IsNearlyZero() ? FVector::UpVector : (Face.Fwd + FVector::UpVector * Face.Slope).GetSafeNormal();
		}
		else
		{
			return false;
		}
		const FQuat Base = FRotationMatrix::MakeFromZX(Up, Along).ToQuat();
		const FQuat Turn(Up, FMath::DegreesToRadians(FRMSnapAccess::ScrollDegrees(Hologram)));
		// The pillar's origin is its middle (tested 2026-11-22): out from the surface by half its height.
		const AFGBuildablePillar* Pillar = Hologram->GetBuildClass() ? Cast<AFGBuildablePillar>(Hologram->GetBuildClass()->GetDefaultObject()) : nullptr;
		const float Half = Pillar ? Pillar->GetSize().Z * 0.5f : 0.f;
		Hologram->SetActorLocationAndRotation(Location + Up * Half, Turn * Base);
		GAttachOnWall.Add(Hologram); // the game's floor checks ("surface is uneven") are dropped, see ValidatePlacementAndCost
		Scope.Cancel();
		return true;
	}

	template <typename TScope, typename THologram>
	bool HandleSetLocation(TScope& Scope, THologram* Hologram, const FHitResult& InHit)
	{
		const FHitResult Hit = RMRoadUtils::ThroughMarking(InHit); // aiming at a lane marking = at its road
		if (PlacePillarOnOurPiece(Scope, Hologram, Hit))
		{
			return true;
		}
		if (Hologram->template IsA<AFGPillarHologram>())
		{
			GAttachOnWall.Remove(Hologram);
		}
		if (IsUnderRoadPiece(Hologram))
		{
			if (PlaceUnderRoad(Scope, Hologram, InHit))
			{
				return true;
			}
			GAttachOnWall.Remove(Hologram);
		}
		const ESnapKind Kind = KindOf(Hologram);
		if (Kind == ESnapKind::None || !Hologram->GetWorld() || GInPathReplace)
		{
			return false;
		}

		if (Kind == ESnapKind::Sign)
		{
			return PlaceSignOnFenceWall(Scope, Hologram, Hit);
		}

		if (Kind == ESnapKind::Foundation)
		{
			return PlaceFoundationAtRoadEnd(Scope, Hologram, Hit) || PlaceFoundationOnRoad(Scope, Hologram, Hit);
		}

		if (Kind == ESnapKind::Wall)
		{
			return IsStartStep(Hologram) && PlaceWallAtRoadEnd(Scope, Hologram, Hit);
		}

		if (Kind == ESnapKind::PathStart)
		{
			// Only the piece you aim at: a road gives its own ends' points, an intersection its own.
			// The game's own snapping comes first (aiming at or near an existing path / track).
			AActor* Aimed = Hit.GetActor();
			// Walking paths take no vehicle paths or tracks: aiming at one is like aiming at the ground.
			const ARMBuildableRoad* AimedRoad = Cast<ARMBuildableRoad>(Aimed);
			const bool bAimRoad = AimedRoad && !AimedRoad->IsWalkingPath();
			const bool bAimIntersection = Cast<ARMBuildableIntersection>(Aimed) != nullptr;

			// One-click lane path (vehicle paths, before the first click): aiming at a road's lane.
			if (Hologram->template IsA<AFGVehiclePathSegmentHologram>())
			{
				FPathState* Lane = GPathStates.Find(Hologram);
				const bool bLaneMode = Lane && Lane->bLaneMode;
				// Only while the snap key is held, so the normal placement stays available.
				if (bAimRoad && FRMSnapAccess::IsSnapHeld(Hologram) && (bLaneMode || IsStartStep(Hologram)))
				{
					// Long roads: every section at once; otherwise the whole lane in one path.
					if (PlaceLaneSections(Scope, Hologram, Hit, Cast<ARMBuildableRoad>(Aimed)))
					{
						return true;
					}
					ReleaseJunction(Hologram);
					GLaneSectionsCache.Remove(Hologram);
					if (PlaceLanePath(Scope, Hologram, Hit, Cast<ARMBuildableRoad>(Aimed)))
					{
						return true;
					}
				}
				else if (bAimIntersection && FRMSnapAccess::IsSnapHeld(Hologram) && (bLaneMode || IsStartStep(Hologram)))
				{
					if (PlaceJunction(Scope, Hologram, Hit, Cast<ARMBuildableIntersection>(Aimed)))
					{
						return true;
					}
					ReleaseJunction(Hologram);
					if (bLaneMode)
					{
						ReleasePathSnap(Hologram);
					}
				}
				else if (bLaneMode)
				{
					ReleaseJunction(Hologram);
					ReleasePathSnap(Hologram); // looked away from the road: back to a normal start
				}
			}
			else if (bEnableLaneTracks && Hologram->template IsA<AFGRailroadTrackHologram>())
			{
				FPathState* Lane = GPathStates.Find(Hologram);
				const bool bLaneMode = Lane && Lane->bLaneMode;
				if (bAimRoad && FRMSnapAccess::IsSnapHeld(Hologram) && (bLaneMode || IsStartStep(Hologram)))
				{
					// Long roads: every section at once; otherwise the whole lane in one track.
					if (PlaceLaneSections(Scope, Hologram, Hit, Cast<ARMBuildableRoad>(Aimed)))
					{
						return true;
					}
					ReleaseJunction(Hologram);
					GLaneSectionsCache.Remove(Hologram);
					if (PlaceLaneTrack(Scope, Hologram, Hit, Cast<ARMBuildableRoad>(Aimed)))
					{
						return true;
					}
				}
				else if (bAimIntersection && FRMSnapAccess::IsSnapHeld(Hologram) && (bLaneMode || IsStartStep(Hologram)))
				{
					if (PlaceRailJunction(Scope, Hologram, Hit, Cast<ARMBuildableIntersection>(Aimed)))
					{
						return true;
					}
					ReleaseJunction(Hologram);
					if (bLaneMode)
					{
						ReleasePathSnap(Hologram);
					}
				}
				else if (bLaneMode)
				{
					ReleaseJunction(Hologram);
					ReleasePathSnap(Hologram);
				}
			}
			if ((!bAimRoad && !bAimIntersection) || HasVanillaSnapNear(Hologram, Hit.Location))
			{
				ReleasePathSnap(Hologram);
				return false;
			}
			TArray<FRMRoadEndRef> Ends;
			RMRoadUtils::FindFreeEnds(Hologram->GetWorld(), Hit.Location, 1200.f, 16, nullptr, Ends, true);
			FVector Best = FVector::ZeroVector;
			const FRMRoadEndRef* BestEnd = nullptr;
			float BestDist = 600.f;
			for (const FRMRoadEndRef& End : Ends)
			{
				const AActor* Owner = End.Road ? static_cast<const AActor*>(End.Road) : static_cast<const AActor*>(End.Intersection);
				if (Owner != Aimed)
				{
					continue;
				}
				for (const FVector& P : End.GetSnapPoints(Hologram->GetWorld()))
				{
					const float D = FVector::Dist(P, Hit.Location);
					if (D < BestDist)
					{
						BestDist = D;
						Best = P;
						BestEnd = &End;
					}
				}
			}
			if (!BestEnd)
			{
				ReleasePathSnap(Hologram);
				return false;
			}

			// Road surface at this end: along the road (with its slope) and its up normal.
			const FVector Along3 = BestEnd->Outward.GetSafeNormal();          // out of the road
			const FVector Across = FVector::CrossProduct(FVector::UpVector, Along3).GetSafeNormal();
			FVector SurfaceUp = FVector::CrossProduct(Across, Along3).GetSafeNormal();
			if (SurfaceUp.Z < 0.f)
			{
				SurfaceUp = -SurfaceUp;
			}
			if (SurfaceUp.IsNearlyZero())
			{
				SurfaceUp = FVector::UpVector;
			}

			// The game's path check needs floor under the whole vehicle at both ends of a path (seen
			// in the log: "NoFloor" at the last point). At a free end that drops off (raised road,
			// nothing beyond it) the points move 5 m onto the road, so a vehicle standing there is on
			// the asphalt. Ends joined to another piece, or with floor right beyond them (ground,
			// foundations), keep their points on the end so paths still meet there.
			const bool bFreeEnd = BestEnd->Road
				? !RMRoadUtils::IsEndOccupied(Hologram->GetWorld(), BestEnd->Road, BestEnd->EndIndex)
				: !RMRoadUtils::IsMouthOccupied(Hologram->GetWorld(), BestEnd->Intersection, BestEnd->Location);
			// Both adjustments are for vehicle paths only: rail tracks are not laid onto the surface
			// (a lift would leave them floating) and have no vehicle floor check.
			const bool bVehiclePath = Hologram->IsA(AFGVehiclePathSegmentHologram::StaticClass()); // (no IsA<>: Hologram is a template parameter here, clang wants "template")
			if (bVehiclePath && bFreeEnd && !HasFloorBeyond(Hologram->GetWorld(), Best, Along3))
			{
				Best -= Along3 * PathEndInset;
			}

			// A little above the asphalt (along the road's up): the game's "vehicles collide with
			// the terrain" check tests against the ground, which near the high end of a road on a
			// hill can sit right at the road surface.
			if (bVehiclePath)
			{
				Best += SurfaceUp * PathSnapLift;
			}

			// Keep the road's tilt in the hit normal: rail tracks take their slope from it.
			FHitResult Placed = MoveHit(Hit, Best);
			Placed.Normal = SurfaceUp;
			Placed.ImpactNormal = SurfaceUp;
			AFGVehiclePathSegmentHologram* Path = Cast<AFGVehiclePathSegmentHologram>(Hologram);
			const FVector Axis = FVector(BestEnd->Outward.X, BestEnd->Outward.Y, 0.f).GetSafeNormal();
			if (!Path || Axis.IsNearlyZero())
			{
				if (!Path && !Axis.IsNearlyZero())
				{
					PlaceRail(Scope, Hologram, Hit, Placed, *BestEnd, Axis);
				}
				else
				{
					Scope(Hologram, Placed);
				}
				return true;
			}

			// Same snap point as last frame keeps its 180 flip; a new point starts unflipped.
			const UObject* Owner = BestEnd->Road ? static_cast<const UObject*>(BestEnd->Road) : static_cast<const UObject*>(BestEnd->Intersection);
			const bool bStart = IsStartStep(Hologram);
			FPathState& State = GPathStates.FindOrAdd(Hologram);
			if (State.Owner.Get() != Owner || State.EndIndex != BestEnd->EndIndex || State.bStartStep != bStart)
			{
				State.bFlipped = false;
			}
			State.Owner = Owner;
			State.EndIndex = BestEnd->EndIndex;
			State.bStartStep = bStart;

			if (bStart)
			{
				const FVector View = Hit.TraceEnd - Hit.TraceStart;
				FVector Dir = FVector::DotProduct(View, Axis) >= 0.f ? Axis : -Axis;
				if (State.bFlipped)
				{
					Dir = -Dir;
				}
				Scope(Hologram, Placed);
				// Follow the road's slope too (the direction above is only the heading).
				const float Slope = RoadSlope(*BestEnd) * (FVector::DotProduct(Dir, Axis) >= 0.f ? 1.f : -1.f);
				const FVector Dir3 = (Dir + FVector(0.f, 0.f, Slope)).GetSafeNormal();
				if (FVector* Exit = VectorField(Hologram, TEXT("mStartPointExitDirection")))
				{
					*Exit = Dir3;
				}
				State.StartDir = Dir3;
				PointStartArrow(Hologram, Dir);
			}
			else
			{
				const FVector* StartField = VectorField(Hologram, TEXT("mStartLocation"));
				const FVector Start = StartField && !StartField->IsNearlyZero() ? *StartField : Hologram->GetActorLocation();
				PlacePathEnd([&](const FHitResult& H) { Scope(Hologram, H); }, Hologram, Placed, Start, Axis, State);
			}
			return true;
		}

		// Power poles at a road end: every 1 m across it, no key needed (1.7.0).
		if (Kind == ESnapKind::PowerPole && PlacePoleAtRoadEnd(Scope, Hologram, Hit))
		{
			return true;
		}

		// Poles and lights: only while the snap key is held, like signals on a railway.
		if (!FRMSnapAccess::IsSnapHeld(Hologram))
		{
			return false;
		}
		FFenceLinePoint Line;
		const FLightState* Prev = Kind == ESnapKind::StreetLight ? GLightStates.Find(Hologram) : nullptr;
		if (!FindFenceLinePoint(Hologram->GetWorld(), Hit.Location, 800.f, Line, Cast<ARMBuildableRoad>(Hit.GetActor()),
			Prev ? &Prev->LastInward : nullptr))
		{
			return false;
		}
		Scope(Hologram, MoveHit(Hit, Line.Location));

		if (Kind == ESnapKind::StreetLight)
		{
			FLightState& State = GLightStates.FindOrAdd(Hologram);
			State.LastInward = Line.Inward;
			const int32 Scroll = Hologram->GetScrollRotateValue();
			if (Scroll != State.LastScroll)
			{
				State.bFacingAway = !State.bFacingAway;
				State.LastScroll = Scroll;
			}
			const FVector Facing = State.bFacingAway ? -Line.Inward : Line.Inward;
			// The street light model's arm points along its local Y axis, not X: turn by 90 degrees.
			Hologram->SetActorRotation(FRotator(0.f, Facing.Rotation().Yaw + StreetLightYawOffset, 0.f));
		}
		return true;
	}
}

void RMVanillaSnapping::InstallHooks()
{
	// Each class with its own SetHologramLocationAndRotation is hooked once; AFGBuildableHologram's
	// version covers the holograms that do not override it (e.g. street lights).
#define RM_HOOK_SET_LOCATION(Class) \
	SUBSCRIBE_METHOD_VIRTUAL(Class::SetHologramLocationAndRotation, GetMutableDefault<Class>(), \
		[](auto& Scope, Class* Hologram, const FHitResult& Hit) { HandleSetLocation(Scope, Hologram, Hit); })

	RM_HOOK_SET_LOCATION(AFGBuildableHologram);
	RM_HOOK_SET_LOCATION(AFGPowerPoleHologram);
	// Flood lights: the wall one goes on our fence walls and the gantry like the other wall accessories (first step only:
	// the second step sets the lamp's angle); otherwise the road snapping as before.
	SUBSCRIBE_METHOD_VIRTUAL(AFGFloodlightHologram::SetHologramLocationAndRotation, GetMutableDefault<AFGFloodlightHologram>(),
		[](auto& Scope, AFGFloodlightHologram* Hologram, const FHitResult& Hit)
		{
			if (IsWallFloodlight(Hologram) && IsStartStep(Hologram) && PlaceAttachmentOnWall(Scope, Hologram, Hit))
			{
				return;
			}
			HandleSetLocation(Scope, Hologram, Hit);
		});
	SUBSCRIBE_METHOD_VIRTUAL(AFGFloodlightHologram::IsValidHitResult, GetMutableDefault<AFGFloodlightHologram>(),
		[](auto& Scope, const AFGFloodlightHologram* Hologram, const FHitResult& Hit)
		{
			FWallFace Face;
			if (IsWallFloodlight(Hologram) && FindWallFace(Hit, Face))
			{
				Scope.Override(true); // our fence walls are no game walls, but it mounts on them
			}
		});
	SUBSCRIBE_METHOD_VIRTUAL_AFTER(AFGFloodlightHologram::CheckValidPlacement, GetMutableDefault<AFGFloodlightHologram>(),
		[](AFGFloodlightHologram* Hologram)
		{
			FixAttachmentValidity(Hologram);
		});
	RM_HOOK_SET_LOCATION(AFGRailroadTrackHologram);
	RM_HOOK_SET_LOCATION(AFGVehiclePathSegmentHologram);
	RM_HOOK_SET_LOCATION(AFGFoundationHologram);
	RM_HOOK_SET_LOCATION(AFGStandaloneSignHologram);

	// Foundations snapped to a road end turn 90 degrees per scroll step.
	SUBSCRIBE_METHOD_VIRTUAL(AFGBuildableHologram::ScrollRotate, GetMutableDefault<AFGFoundationHologram>(),
		[](auto& Scope, AFGBuildableHologram* Hologram, int32 Delta, int32 Step)
		{
			if (Delta != 0 && GFoundationSnapped.Contains(Hologram))
			{
				GFoundationQuarter.FindOrAdd(Hologram) += Delta > 0 ? 1 : -1;
				Scope.Cancel();
			}
		});

	// Walls snapped to a road end turn 180 degrees per scroll step.
	SUBSCRIBE_METHOD_VIRTUAL(AFGWallHologram::ScrollRotate, GetMutableDefault<AFGWallHologram>(),
		[](auto& Scope, AFGWallHologram* Hologram, int32 Delta, int32 Step)
		{
			if (Delta != 0 && GWallSnapped.Contains(Hologram))
			{
				bool& bFlipped = GWallFlipped.FindOrAdd(Hologram);
				bFlipped = !bFlipped;
				Scope.Cancel();
			}
		});

#undef RM_HOOK_SET_LOCATION

	// Wall attachments: snap to our fence walls and the gantry like signs, without the snap key. The single wall outlet
	// also goes under our roads.
	SUBSCRIBE_METHOD_VIRTUAL(AFGWallAttachmentHologram::SetHologramLocationAndRotation, GetMutableDefault<AFGWallAttachmentHologram>(),
		[](auto& Scope, AFGWallAttachmentHologram* Hologram, const FHitResult& Hit)
		{
			if (PlaceUnderRoad(Scope, Hologram, Hit))
			{
				return;
			}
			PlaceAttachmentOnWall(Scope, Hologram, Hit);
		});
	// The wall outlet takes the underside of our roads and the faces of our fence walls. Drawing a power line, the game
	// swaps its automatic pole for the wall outlet where the outlet takes the surface aimed at: so on our walls and under
	// our roads too (asked 2026-11-22).
	SUBSCRIBE_METHOD_VIRTUAL(AFGPowerPoleWallHologram::IsValidHitResult, GetMutableDefault<AFGPowerPoleWallHologram>(),
		[](auto& Scope, const AFGPowerPoleWallHologram* Hologram, const FHitResult& Hit)
		{
			FVector L;
			FVector F;
			FWallFace Face;
			if ((IsUnderRoadPiece(Hologram) && FindRoadUnderside(Hit, L, F)) || FindWallFace(Hit, Face, true))
			{
				Scope.Override(true);
			}
		});
	SUBSCRIBE_METHOD_VIRTUAL_AFTER(AFGPowerPoleWallHologram::CheckValidPlacement, GetMutableDefault<AFGPowerPoleWallHologram>(),
		[](AFGPowerPoleWallHologram* Hologram)
		{
			FixAttachmentValidity(Hologram);
		});

	// Wall attachments (the belt's wall and ceiling mounts, the power line's wall outlet, and on their own) take our fence
	// walls, roads and intersections as surfaces (their valid hit classes), so the belt and the power line can pick them.
	SUBSCRIBE_METHOD_VIRTUAL_AFTER(AFGHologram::BeginPlay, GetMutableDefault<AFGHologram>(),
		[](AFGHologram* Hologram)
		{
			if (Hologram && Hologram->IsA<AFGWallAttachmentHologram>())
			{
				FRMSnapAccess::AddHitClass(Hologram, ARMBuildableFence::StaticClass());
				FRMSnapAccess::AddHitClass(Hologram, ARMBuildableRoad::StaticClass());
				FRMSnapAccess::AddHitClass(Hologram, ARMBuildableIntersection::StaticClass());
				FRMSnapAccess::AddHitClass(Hologram, ARMBuildableTunnel::StaticClass());
			}
		});
	// After the placement is finished (2026-11-22: right after SetHologramLocationAndRotation the game had not swapped its
	// support yet, even on its own walls and ceilings).
	SUBSCRIBE_METHOD_VIRTUAL_AFTER(AFGConveyorBeltHologram::PostHologramPlacement, GetMutableDefault<AFGConveyorBeltHologram>(),
		[](AFGConveyorBeltHologram* Hologram, const FHitResult& Hit, bool bCallForChildren)
		{
			ForceBeltSupport(Hologram, Hit);
		});
	SUBSCRIBE_METHOD_VIRTUAL_AFTER(AFGWireHologram::PostHologramPlacement, GetMutableDefault<AFGWireHologram>(),
		[](AFGWireHologram* Hologram, const FHitResult& Hit, bool bCallForChildren)
		{
			ForceWireSupport(Hologram, Hit);
		});

	// Under our roads (1.5.0): ceiling lights and the conveyor ceiling mount (a pole hologram) hang from the underside.
	SUBSCRIBE_METHOD_VIRTUAL(AFGCeilingLightHologram::SetHologramLocationAndRotation, GetMutableDefault<AFGCeilingLightHologram>(),
		[](auto& Scope, AFGCeilingLightHologram* Hologram, const FHitResult& Hit)
		{
			if (!PlaceUnderRoad(Scope, Hologram, Hit))
			{
				GAttachOnWall.Remove(Hologram);
			}
		});
	SUBSCRIBE_METHOD_VIRTUAL_AFTER(AFGCeilingLightHologram::CheckValidPlacement, GetMutableDefault<AFGCeilingLightHologram>(),
		[](AFGCeilingLightHologram* Hologram)
		{
			FixAttachmentValidity(Hologram);
		});
	SUBSCRIBE_METHOD_VIRTUAL(AFGPoleHologram::SetHologramLocationAndRotation, GetMutableDefault<AFGPoleHologram>(),
		[](auto& Scope, AFGPoleHologram* Hologram, const FHitResult& Hit)
		{
			if (!PlaceUnderRoad(Scope, Hologram, Hit))
			{
				GAttachOnWall.Remove(Hologram);
				if (IsStartStep(Hologram) && !PlacePoleAtRoadEnd(Scope, Hologram, Hit)) // conveyor poles at a road end (1.7.0)
				{
					PlacePoleOnRoadSide(Scope, Hologram, Hit); // or on its side (snap key)
				}
			}
		});
	// Pipeline supports have their own placement: the same road end points (1.7.0).
	SUBSCRIBE_METHOD_VIRTUAL(AFGPipelinePoleHologram::SetHologramLocationAndRotation, GetMutableDefault<AFGPipelinePoleHologram>(),
		[](auto& Scope, AFGPipelinePoleHologram* Hologram, const FHitResult& Hit)
		{
			if (IsStartStep(Hologram) && !PlacePoleAtRoadEnd(Scope, Hologram, Hit))
			{
				PlacePoleOnRoadSide(Scope, Hologram, Hit);
			}
		});
	// Stackable conveyor poles and pipeline supports (their first piece).
	SUBSCRIBE_METHOD_VIRTUAL(AFGStackablePoleHologram::SetHologramLocationAndRotation, GetMutableDefault<AFGStackablePoleHologram>(),
		[](auto& Scope, AFGStackablePoleHologram* Hologram, const FHitResult& Hit)
		{
			if (IsStartStep(Hologram) && !PlacePoleAtRoadEnd(Scope, Hologram, Hit))
			{
				PlacePoleOnRoadSide(Scope, Hologram, Hit);
			}
		});
	// Poles snapped to a road end turn 90 degrees per scroll step.
	SUBSCRIBE_METHOD_VIRTUAL(AFGBuildableHologram::ScrollRotate, GetMutableDefault<AFGPoleHologram>(),
		[](auto& Scope, AFGBuildableHologram* Hologram, int32 Delta, int32 Step)
		{
			if (Delta != 0 && GPoleSnapped.Contains(Hologram))
			{
				GPoleQuarter.FindOrAdd(Hologram) += Delta > 0 ? 1 : -1;
				Scope.Cancel();
			}
		});
	SUBSCRIBE_METHOD_VIRTUAL(AFGPoleHologram::IsValidHitResult, GetMutableDefault<AFGPoleHologram>(),
		[](auto& Scope, const AFGPoleHologram* Hologram, const FHitResult& Hit)
		{
			FVector L;
			FVector F;
			if (IsUnderRoadPiece(Hologram) && FindRoadUnderside(Hit, L, F))
			{
				Scope.Override(true);
			}
			else if (IsFloorPole(Hologram) && IsOurWallOrCeiling(Hit))
			{
				Scope.Override(false); // like on a game wall / ceiling: the belt takes its wall / ceiling mount
			}
		});
	SUBSCRIBE_METHOD_VIRTUAL(AFGPowerPoleHologram::IsValidHitResult, GetMutableDefault<AFGPowerPoleHologram>(),
		[](auto& Scope, const AFGPowerPoleHologram* Hologram, const FHitResult& Hit)
		{
			if (IsFloorPole(Hologram) && IsOurWallOrCeiling(Hit))
			{
				Scope.Override(false); // like on a game wall: the power line takes its wall outlet
			}
		});
	SUBSCRIBE_METHOD_VIRTUAL(AFGBuildableHologram::IsValidHitResult, GetMutableDefault<AFGBuildableHologram>(),
		[](auto& Scope, const AFGBuildableHologram* Hologram, const FHitResult& Hit)
		{
			FVector L;
			FVector F;
			FWallFace Face;
			if (IsUnderRoadPiece(Hologram) && FindRoadUnderside(Hit, L, F))
			{
				Scope.Override(true); // ceiling lights use the buildable hologram's check
			}
			else if (Hologram->IsA<AFGWallAttachmentHologram>() && Hologram->GetBuildClass()
				&& Hologram->GetBuildClass()->GetName().Contains(TEXT("ConveyorPoleWall")) && FindWallFace(Hit, Face))
			{
				Scope.Override(true); // the belt's wall mount on our fence walls
			}
		});
	SUBSCRIBE_METHOD_VIRTUAL_AFTER(AFGWallAttachmentHologram::CheckValidPlacement, GetMutableDefault<AFGWallAttachmentHologram>(),
		[](AFGWallAttachmentHologram* Hologram)
		{
			FixAttachmentValidity(Hologram);
		});

	// Fans, vents, ladders and the beam connectors / supports: the same, on the middle of the wall (ladders on its face).
	SUBSCRIBE_METHOD_VIRTUAL(AFGBuildableHologram::SetHologramLocationAndRotation, GetMutableDefault<AFGBuildableHologram>(),
		[](auto& Scope, AFGBuildableHologram* Hologram, const FHitResult& Hit)
		{
			if (IsBeamConnector(Hologram) && PlaceConnectorOnCurvedBeam(Scope, Hologram, Hit))
			{
				return;
			}
			if (IsBeamSupport(Hologram) && PlaceSupportOnCurvedBeamEnd(Scope, Hologram, Hit))
			{
				return;
			}
			if (IsExtraWallPiece(Hologram))
			{
				PlaceAttachmentOnWall(Scope, Hologram, Hit);
			}
		});
	// (Their placement check is protected in the game, so no hook there yet: if one of them shows red on our walls, that is the next step.)
	// The beams themselves (every beam: 1.5.0, asked 2026-11-22): on our fence walls and the tunnel's arch the start goes
	// on the face's snap point (1 m levels on walls, the nine points on the arch), the beam straight out of the face like
	// a pillar, turned with the wall's curve and slope (the game kept its last world rotation there: tested 2026-11-22).
	// The game's own placement is skipped for both steps; the length step is done here too (aim along the beam).
	SUBSCRIBE_METHOD_VIRTUAL(AFGBeamHologram::SetHologramLocationAndRotation, GetMutableDefault<AFGBeamHologram>(),
		[](auto& Scope, AFGBeamHologram* Hologram, const FHitResult& InHit)
		{
			if (IsStartStep(Hologram))
			{
				const FHitResult Hit = RMRoadUtils::ThroughMarking(InHit);
				FWallFace Face;
				if (!FindCurvedBeamEnd(Hit, Face) && !FindWallFace(Hit, Face))
				{
					GBeamOnFace.Remove(Hologram);
					GAttachOnWall.Remove(Hologram);
					return; // anywhere else: the game's own placement
				}
				// The game places it first for a hit made flat on the face at the snap point, so its own state (start point)
				// is right for its other build modes, also when the mode changes for the second end.
				FHitResult OnFace = Hit;
				OnFace.Location = Face.Location;
				OnFace.ImpactPoint = Face.Location;
				OnFace.Normal = Face.Normal;
				OnFace.ImpactNormal = Face.Normal;
				Scope(Hologram, OnFace);
				// The beam's cross-section square to the wall's course: up in the face, tilted with a climbing wall.
				FVector FaceUp = Face.Up;
				if (!Face.bOriented)
				{
					const FVector AlongClimb = Face.Fwd.IsNearlyZero() ? FVector::RightVector : (Face.Fwd + FVector::UpVector * Face.Slope).GetSafeNormal();
					FaceUp = FVector::CrossProduct(Face.Normal, AlongClimb);
					if (FaceUp.Z < 0.f)
					{
						FaceUp = -FaceUp;
					}
					if (FaceUp.IsNearlyZero())
					{
						FaceUp = FVector::UpVector;
					}
				}
				const bool bAlongZ = CVarBeamAxis.GetValueOnGameThread() == 1;
				const FQuat Base = bAlongZ ? FRotationMatrix::MakeFromZX(Face.Normal, FaceUp).ToQuat() : FRotationMatrix::MakeFromXZ(Face.Normal, FaceUp).ToQuat();
				const FQuat Rot = FQuat(Face.Normal, FMath::DegreesToRadians(FRMSnapAccess::ScrollDegrees(Hologram))) * Base;
				const FTransform T(Rot, Face.Location - Face.Normal * Face.Depth);
				GBeamOnFace.Add(Hologram, T);
				if (Hologram->IsCurrentBuildMode(Hologram->GetDefaultBuildGunMode()))
				{
					Hologram->SetActorTransform(T); // straight out of the face
				}
				else
				{
					Hologram->SetActorLocation(T.GetLocation()); // diagonal / free form: the game's angles, from the wall's middle
				}
				GAttachOnWall.Add(Hologram); // the game's surface checks are dropped (see ValidatePlacementAndCost)
				if (SignLogDue(Hologram, 60, 3.0))
				{
					UE_LOG(LogRoadMaker, Verbose, TEXT("Beam on %s: face normal %s, beam along local %s"), *GetNameSafe(Hit.GetActor()),
						*Face.Normal.ToCompactString(), bAlongZ ? TEXT("Z") : TEXT("X"));
				}
				Scope.Cancel();
				return;
			}
			const FTransform* T = GBeamOnFace.Find(Hologram);
			if (!T || !Hologram->IsCurrentBuildMode(Hologram->GetDefaultBuildGunMode()))
			{
				return; // the second end in diagonal / free form: the game's (the mode can change between the clicks)
			}
			// Length: where the view passes closest to the beam's line, in 1 m steps.
			const FVector Start = T->GetLocation();
			const FVector Dir = CVarBeamAxis.GetValueOnGameThread() == 1 ? T->GetRotation().GetAxisZ() : T->GetRotation().GetAxisX();
			FVector Eye = InHit.TraceStart;
			FVector View = (InHit.TraceEnd - InHit.TraceStart).GetSafeNormal();
			APlayerController* PC = Hologram->GetWorld() ? Hologram->GetWorld()->GetFirstPlayerController() : nullptr;
			if (PC && PC->PlayerCameraManager)
			{
				Eye = PC->PlayerCameraManager->GetCameraLocation();
				View = PC->PlayerCameraManager->GetCameraRotation().Vector();
			}
			const FVector W0 = Start - Eye;
			const float B = FVector::DotProduct(Dir, View);
			const float Denom = 1.f - B * B;
			float Length = 100.f;
			if (Denom > 1e-3f)
			{
				Length = (B * FVector::DotProduct(View, W0) - FVector::DotProduct(Dir, W0)) / Denom;
			}
			Length = FMath::Clamp(FMath::RoundToFloat(Length / 100.f) * 100.f, 100.f, 4800.f);
			if (FFloatProperty* Prop = FindFProperty<FFloatProperty>(AFGBeamHologram::StaticClass(), TEXT("mCurrentLength")))
			{
				float* Value = Prop->ContainerPtrToValuePtr<float>(Hologram);
				if (!FMath::IsNearlyEqual(*Value, Length))
				{
					*Value = Length;
					if (UFunction* OnRep = Hologram->FindFunction(TEXT("OnRep_CurrentLength")))
					{
						Hologram->ProcessEvent(OnRep, nullptr); // the game rebuilds the beam's mesh for the length
					}
				}
			}
			Hologram->SetActorTransform(*T);
			Scope.Cancel();
		});

	// Debug log: the meshes of every beam-like hologram (connectors, shelf, supports) for the gantry.
	SUBSCRIBE_METHOD_VIRTUAL_AFTER(AFGBuildableHologram::SetHologramLocationAndRotation, GetMutableDefault<AFGBuildableHologram>(),
		[](AFGBuildableHologram* Hologram, const FHitResult& Hit)
		{
			BeamLog(Hologram);
		});
	// Debug log: which meshes the game's beam hologram uses (H-beam gantry research).
	SUBSCRIBE_METHOD_VIRTUAL_AFTER(AFGBeamHologram::SetHologramLocationAndRotation, GetMutableDefault<AFGBeamHologram>(),
		[](AFGBeamHologram* Hologram, const FHitResult& Hit)
		{
			BeamLog(Hologram);
		});

	// Debug log: how the game's own sign hologram works (aim at a wall, at the ground, two-click leg height...).
	SUBSCRIBE_METHOD_VIRTUAL(AFGStandaloneSignHologram::SetHologramLocationAndRotation, GetMutableDefault<AFGStandaloneSignHologram>(),
		[](auto& Scope, AFGStandaloneSignHologram* Hologram, const FHitResult& Hit)
		{
			if (SignLogDue(Hologram, 1, 0.25))
			{
				SignLog(TEXT("SetLocation(before)"), Hologram, &Hit);
			}
		});
	SUBSCRIBE_METHOD_VIRTUAL_AFTER(AFGStandaloneSignHologram::SetHologramLocationAndRotation, GetMutableDefault<AFGStandaloneSignHologram>(),
		[](AFGStandaloneSignHologram* Hologram, const FHitResult& Hit)
		{
			if (SignLogDue(Hologram, 2, 0.25))
			{
				SignLog(TEXT("SetLocation(after)"), Hologram);
			}
		});
	SUBSCRIBE_METHOD_VIRTUAL_AFTER(AFGStandaloneSignHologram::DoMultiStepPlacement, GetMutableDefault<AFGStandaloneSignHologram>(),
		[](bool Result, AFGStandaloneSignHologram* Hologram, bool bIsInputFromARelease)
		{
			SignLog(TEXT("DoMultiStepPlacement(after)"), Hologram, nullptr, *FString::Printf(TEXT("result=%d fromRelease=%d"), Result ? 1 : 0, bIsInputFromARelease ? 1 : 0));
		});
	SUBSCRIBE_METHOD_VIRTUAL_AFTER(AFGStandaloneSignHologram::TrySnapToActor, GetMutableDefault<AFGStandaloneSignHologram>(),
		[](bool Result, AFGStandaloneSignHologram* Hologram, const FHitResult& Hit)
		{
			SignLog(TEXT("TrySnapToActor(after)"), Hologram, &Hit, *FString::Printf(TEXT("result=%d"), Result ? 1 : 0));
		});
	SUBSCRIBE_METHOD_VIRTUAL_AFTER(AFGStandaloneSignHologram::IsValidHitResult, GetMutableDefault<AFGStandaloneSignHologram>(),
		[](bool Result, const AFGStandaloneSignHologram* Hologram, const FHitResult& Hit)
		{
			static double Last = 0.0;
			const double Now = FPlatformTime::Seconds();
			if (Now - Last > 0.5)
			{
				Last = Now;
				SignLog(TEXT("IsValidHitResult(after)"), Hologram, &Hit, *FString::Printf(TEXT("result=%d"), Result ? 1 : 0));
			}
		});
	SUBSCRIBE_METHOD_VIRTUAL_AFTER(AFGStandaloneSignHologram::PreHologramPlacement, GetMutableDefault<AFGStandaloneSignHologram>(),
		[](AFGStandaloneSignHologram* Hologram, const FHitResult& Hit, bool bCallForChildren)
		{
			SignLog(TEXT("PreHologramPlacement(after)"), Hologram, &Hit);
		});
	SUBSCRIBE_METHOD_VIRTUAL_AFTER(AFGStandaloneSignHologram::PostHologramPlacement, GetMutableDefault<AFGStandaloneSignHologram>(),
		[](AFGStandaloneSignHologram* Hologram, const FHitResult& Hit, bool bCallForChildren)
		{
			static double Last = 0.0;
			const double Now = FPlatformTime::Seconds();
			if (Now - Last > 0.5)
			{
				Last = Now;
				SignLog(TEXT("PostHologramPlacement(after)"), Hologram, &Hit);
			}
		});
	SUBSCRIBE_METHOD_VIRTUAL_AFTER(AFGStandaloneSignHologram::Scroll, GetMutableDefault<AFGStandaloneSignHologram>(),
		[](AFGStandaloneSignHologram* Hologram, int32 Delta)
		{
			SignLog(TEXT("Scroll(after)"), Hologram, nullptr, *FString::Printf(TEXT("delta=%d"), Delta));
		});
	SUBSCRIBE_METHOD_VIRTUAL_AFTER(AFGStandaloneSignHologram::OnInvalidHitResult, GetMutableDefault<AFGStandaloneSignHologram>(),
		[](AFGStandaloneSignHologram* Hologram)
		{
			static double Last = 0.0;
			const double Now = FPlatformTime::Seconds();
			if (Now - Last > 0.5)
			{
				Last = Now;
				SignLog(TEXT("OnInvalidHitResult(after)"), Hologram);
			}
		});

	// A sign on a fence wall has no leg: one click builds it, and it needs no floor.
	SUBSCRIBE_METHOD_VIRTUAL(AFGStandaloneSignHologram::DoMultiStepPlacement, GetMutableDefault<AFGStandaloneSignHologram>(),
		[](auto& Scope, AFGStandaloneSignHologram* Hologram, bool bIsInputFromARelease)
		{
			if (IsSignOnWall(Hologram))
			{
				Scope.Override(true);
			}
		});
	// Scrolling a sign on a wall turns it in the plane of the wall, 45 degrees per step.
	SUBSCRIBE_METHOD_VIRTUAL(AFGStandaloneSignHologram::Scroll, GetMutableDefault<AFGStandaloneSignHologram>(),
		[](auto& Scope, AFGStandaloneSignHologram* Hologram, int32 Delta)
		{
			if (Delta != 0 && IsSignOnWall(Hologram))
			{
				GSignRoll.FindOrAdd(Hologram) += Delta > 0 ? 1 : -1;
				Scope.Cancel();
			}
		});
	SUBSCRIBE_METHOD_VIRTUAL(AFGBuildableHologram::ScrollRotate, GetMutableDefault<AFGStandaloneSignHologram>(),
		[](auto& Scope, AFGBuildableHologram* Hologram, int32 Delta, int32 Step)
		{
			if (Delta != 0 && IsSignOnWall(Hologram))
			{
				GSignRoll.FindOrAdd(Hologram) += Delta > 0 ? 1 : -1;
				Scope.Cancel();
			}
		});
	SUBSCRIBE_METHOD_VIRTUAL(AFGStandaloneSignHologram::CheckValidFloor, GetMutableDefault<AFGStandaloneSignHologram>(),
		[](auto& Scope, AFGStandaloneSignHologram* Hologram)
		{
			if (IsSignOnWall(Hologram))
			{
				Scope.Cancel();
			}
		});

	// Scrolling while a vehicle path sits on a road-end snap point flips it 180 instead of turning.
	SUBSCRIBE_METHOD_VIRTUAL(AFGVehiclePathSegmentHologram::ScrollRotate, GetMutableDefault<AFGVehiclePathSegmentHologram>(),
		[](auto& Scope, AFGVehiclePathSegmentHologram* Hologram, int32 Delta, int32 Step)
		{
			FPathState* State = GPathStates.Find(Hologram);
			if (State)
			{
				if (Delta != 0)
				{
					State->bFlipped = !State->bFlipped;
				}
				Scope.Cancel();
			}
		});

	// The path end turns in rotation-step increments (10 degrees); on a road-end snap point use 1
	// degree so the end can line up with the road.
	SUBSCRIBE_METHOD_VIRTUAL(AFGVehiclePathSegmentHologram::GetRotationStep, GetMutableDefault<AFGVehiclePathSegmentHologram>(),
		[](auto& Scope, const AFGVehiclePathSegmentHologram* Hologram)
		{
			const FPathState* State = GPathStates.Find(Hologram);
			if (State && State->bSetCustomEnd)
			{
				Scope.Override(1);
			}
		});

	// Rail tracks on road-end snap points: scroll flips 180, and turning uses 1 degree steps.
	SUBSCRIBE_METHOD_VIRTUAL(AFGRailroadTrackHologram::ScrollRotate, GetMutableDefault<AFGRailroadTrackHologram>(),
		[](auto& Scope, AFGRailroadTrackHologram* Hologram, int32 Delta, int32 Step)
		{
			if (FPathState* State = GPathStates.Find(Hologram))
			{
				if (Delta != 0)
				{
					State->bFlipped = !State->bFlipped;
				}
				Scope.Cancel();
			}
		});

	// Lane tracks: after placing the hologram the game runs a post-placement step in which the rail
	// tool routes its own track again from the crosshair hit; in lane mode that second track showed up
	// next to the lane track (a ring) and failed the checks. Skipped while a lane track is shown.
	SUBSCRIBE_METHOD_VIRTUAL(AFGRailroadTrackHologram::PostHologramPlacement, GetMutableDefault<AFGRailroadTrackHologram>(),
		[](auto& Scope, AFGRailroadTrackHologram* Hologram, const FHitResult& HitResult, bool bCallForChildren)
		{
			const FPathState* State = GPathStates.Find(Hologram);
			if (State && State->bLaneMode)
			{
				Scope.Cancel();
			}
		});

	SUBSCRIBE_METHOD_VIRTUAL(AFGRailroadTrackHologram::GetRotationStep, GetMutableDefault<AFGRailroadTrackHologram>(),
		[](auto& Scope, const AFGRailroadTrackHologram* Hologram)
		{
			if (GPathStates.Contains(Hologram))
			{
				Scope.Override(1);
			}
		});

	// Vehicle paths and railway tracks built together (lane sections, junction links): join their touching ends.
	SUBSCRIBE_METHOD_VIRTUAL_AFTER(AFGBuildableHologram::Construct, GetMutableDefault<AFGVehiclePathSegmentHologram>(),
		[](AActor* Result, AFGBuildableHologram* Hologram, TArray<AActor*>& OutChildren, FNetConstructionID ConstructionID)
		{
			// Called for the main hologram and again for children, each time with part of the list: everything
			// built this frame is collected and joined once, the next tick.
			UWorld* World = Hologram ? Hologram->GetWorld() : nullptr;
			const bool bRail = Hologram && Hologram->IsA<AFGRailroadTrackHologram>();
			if (!World || (!bRail && !Hologram->IsA<AFGVehiclePathSegmentHologram>()))
			{
				return;
			}
			if (AFGBuildableRailroadTrack* MainTrack = Cast<AFGBuildableRailroadTrack>(Result))
			{
				GPendingTrackJoin.AddUnique(MainTrack);
			}
			for (AActor* Child : OutChildren)
			{
				if (AFGBuildableRailroadTrack* ChildTrack = Cast<AFGBuildableRailroadTrack>(Child))
				{
					GPendingTrackJoin.AddUnique(ChildTrack);
				}
			}
			if (AFGVehiclePathSegment* Main = Cast<AFGVehiclePathSegment>(Result))
			{
				GPendingPathMerge.AddUnique(Main);
			}
			for (AActor* Child : OutChildren)
			{
				if (AFGVehiclePathSegment* Seg = Cast<AFGVehiclePathSegment>(Child))
				{
					GPendingPathMerge.AddUnique(Seg);
				}
			}
			if (GPathMergeScheduled)
			{
				return;
			}
			GPathMergeScheduled = true;
			TWeakObjectPtr<UWorld> WeakWorld(World);
			World->GetTimerManager().SetTimerForNextTick([WeakWorld]()
			{
				GPathMergeScheduled = false;
				TArray<TWeakObjectPtr<AFGVehiclePathSegment>> Built = MoveTemp(GPendingPathMerge);
				GPendingPathMerge.Reset();
				UWorld* W = WeakWorld.Get();
				TArray<TWeakObjectPtr<AFGBuildableRailroadTrack>> Tracks = MoveTemp(GPendingTrackJoin);
				GPendingTrackJoin.Reset();
				if (W && Built.Num() >= 1)
				{
					MergeSectionNodes(W, Built);
				}
				if (W && Tracks.Num() >= 1)
				{
					JoinSectionTracks(W, Tracks);
				}
			});
		});

	// First click on a road-end snap point: make sure the start keeps our direction.
	// Intersection connections: real placement check every few frames per connection (see FJunctionCheckMemo).
	// Pillars on our roads and walls: the game's floor checks ("surface is uneven") are dropped after its validation (their
	// own placement checks are protected); clearance, overlaps and cost stay (FixAttachmentValidity).
	SUBSCRIBE_METHOD_AFTER(AFGHologram::ValidatePlacementAndCost, [](AFGHologram* Self, UFGInventoryComponent* Inventory)
	{
		// Pillars, beams, beam supports and the other pieces we put on our faces: "surface is uneven" and the like dropped.
		if (Self && GAttachOnWall.Contains(Self))
		{
			FixAttachmentValidity(Self);
			// The colour was set inside the validation, from the reasons we just dropped: green again when none are left.
			TArray<TSubclassOf<UFGConstructDisqualifier>> Left;
			Self->GetConstructDisqualifiers(Left);
			if (Left.Num() == 0)
			{
				Self->SetPlacementMaterialState(EHologramMaterialState::HMS_OK);
			}
		}
	});
	SUBSCRIBE_METHOD(AFGHologram::ValidatePlacementAndCost, [](auto& Scope, AFGHologram* Self, UFGInventoryComponent* Inventory)
	{
		if (!IsJunctionChild(Self))
		{
			return;
		}
		static uint64 BudgetFrame = 0;
		static int32 Budget = 0;
		if (BudgetFrame != GFrameCounter)
		{
			BudgetFrame = GFrameCounter;
			Budget = JunctionChecksPerFrame;
		}
		FJunctionCheckMemo& Memo = GJunctionCheckMemo.FindOrAdd(Self);
		if (Memo.bChecked && (GFrameCounter - Memo.Frame < JunctionCheckEvery || Budget <= 0))
		{
			Scope.Cancel(); // keeps the result (reasons, colour) of its last real check
			return;
		}
		--Budget;
		Memo.Frame = GFrameCounter;
		Memo.bChecked = true;
	});

	SUBSCRIBE_METHOD_VIRTUAL_AFTER(AFGVehiclePathSegmentHologram::DoMultiStepPlacement, GetMutableDefault<AFGVehiclePathSegmentHologram>(),
		[](bool Result, AFGVehiclePathSegmentHologram* Hologram, bool bIsInputFromARelease)
		{
			FPathState* State = GPathStates.Find(Hologram);
			if (State && State->bStartStep && !State->StartDir.IsNearlyZero() && !IsStartStep(Hologram))
			{
				if (FVector* Exit = VectorField(Hologram, TEXT("mStartPointExitDirection")))
				{
					*Exit = State->StartDir;
				}
				State->bStartStep = false;
				State->bFlipped = false;
				State->Owner = nullptr;
			}
		});


}

#else

void RMVanillaSnapping::InstallHooks() {}

#endif
