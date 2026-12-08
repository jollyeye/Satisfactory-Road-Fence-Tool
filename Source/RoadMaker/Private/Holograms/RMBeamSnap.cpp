#include "Holograms/RMBeamSnap.h"
#include "Buildables/RMBuildableCurvedBeam.h"
#include "Buildables/RMBuildableFence.h"
#include "Buildables/RMBuildableGantry.h"
#include "Buildables/RMBuildableIntersection.h"
#include "Buildables/RMBuildableRoad.h"
#include "Buildables/RMBuildableTunnel.h"
#include "Buildables/FGBuildableFoundation.h"
#include "Buildables/FGBuildableWall.h"
#include "FGBuildableBeam.h"
#include "FGLightweightBuildableSubsystem.h"
#include "AbstractInstanceManager.h"
#include "RMRoadUtils.h"
#include "Engine/HitResult.h"
#include "Engine/World.h"

namespace RMBeamSnapDetail
{
	constexpr float BeamSnapGrid = 100.f;

	/** The nearest whole metre counted from the middle of Min..Max (kept inside). */
	float FromMiddle(float C, float Min, float Max)
	{
		const float Mid = (Min + Max) * 0.5f;
		return FMath::Clamp(Mid + FMath::RoundToFloat((C - Mid) / BeamSnapGrid) * BeamSnapGrid, Min, Max);
	}

	/** The nearest whole metre counted from Min (the grid's corners; kept inside Min..Max). */
	float FromEdge(float C, float Min, float Max)
	{
		return FMath::Clamp(Min + FMath::RoundToFloat((C - Min) / BeamSnapGrid) * BeamSnapGrid, Min, Max);
	}

	/** Middle of the 1 m cell counted from the origin (no known extent). */
	float CellFromOrigin(float C)
	{
		return (FMath::FloorToFloat(C / BeamSnapGrid) + 0.5f) * BeamSnapGrid;
	}

	bool ResolveBuildingImpl(UWorld* World, const FHitResult& Hit, UClass*& OutClass, FTransform& OutTransform)
	{
		if (AFGBuildable* Buildable = Cast<AFGBuildable>(Hit.GetActor()))
		{
			OutClass = Buildable->GetClass();
			OutTransform = Buildable->GetActorTransform();
			return true;
		}
		AAbstractInstanceManager* Manager = World ? AAbstractInstanceManager::GetInstanceManager(World) : nullptr;
		FInstanceHandle Handle;
		if (!Manager || !Manager->ResolveHit(Hit, Handle))
		{
			return false;
		}
		FLightweightBuildableInstanceRef Ref;
		if (!AFGLightweightBuildableSubsystem::ResolveLightweightInstance(Handle, Ref) || !Ref.GetBuildableClass())
		{
			return false;
		}
		OutClass = Ref.GetBuildableClass();
		OutTransform = Ref.GetBuildableTransform();
		return true;
	}

	/** Ends of a curved beam: the end face aimed at. */
	bool SnapCurvedBeam(ARMBuildableCurvedBeam* Beam, const FHitResult& Hit, FRMBeamSnap& Out)
	{
		for (int32 Which = 0; Which < 2; ++Which)
		{
			FVector Centre, Dir, Up;
			Beam->GetWorldEnd(Which, Centre, Dir, Up);
			if (FVector::Dist(Centre, Hit.Location) < 90.f && FVector::DotProduct(Hit.ImpactNormal, Dir) > 0.7f)
			{
				Out.Location = Centre;
				Out.Normal = Dir;
				Out.Up = Up;
				Out.bExactUp = true;
				Out.What = TEXT("beam end");
				return true;
			}
		}
		return false;
	}

	/** Fence walls: like wall attachments, free along the wall, every 1 m in height, on the face aimed at. */
	bool SnapFenceWall(ARMBuildableFence* Wall, const FHitResult& Hit, FRMBeamSnap& Out)
	{
		TArray<FRMFrame> Frames;
		Wall->GetWorldFrames(Frames, 25.f);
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
		const float SideDot = FVector::DotProduct(Hit.ImpactNormal, Right);
		if (FMath::Abs(SideDot) < 0.5f)
		{
			return false; // the top or an end of the wall: as aimed
		}
		const FVector Normal = Right * (SideDot >= 0.f ? 1.f : -1.f);
		const float Along = FVector::DotProduct(Hit.Location - Near.Pos, Fwd);
		const FVector OnLine = Near.Pos + Fwd3 * Along;
		const float Levels = FMath::Max(1.f, FMath::RoundToFloat(Wall->GetHeight() / BeamSnapGrid));
		const float Level = FMath::Clamp(FMath::RoundToFloat((Hit.Location.Z - OnLine.Z) / BeamSnapGrid), 0.f, Levels);
		Out.Location = OnLine + Normal * 25.f; // walls are 0.5 m thick
		Out.Location.Z = OnLine.Z + BeamSnapGrid * Level;
		Out.Normal = Normal;
		Out.Up = FVector::UpVector;
		Out.What = TEXT("fence wall");
		return true;
	}

	/** Road ends and intersection mouths: across the end face every 1 m from the centre, half way down the slab. */
	bool SnapRoadEnd(UWorld* World, const FHitResult& Hit, FRMBeamSnap& Out)
	{
		TArray<FRMRoadEndRef> Ends;
		RMRoadUtils::FindFreeEnds(World, Hit.Location, 3000.f, 0, nullptr, Ends, true);
		float BestScore = TNumericLimits<float>::Max();
		for (const FRMRoadEndRef& End : Ends)
		{
			const FVector Dir = FVector(End.Outward.X, End.Outward.Y, 0.f).GetSafeNormal();
			if (Dir.IsNearlyZero() || FVector::DotProduct(Hit.ImpactNormal, Dir) < 0.7f)
			{
				continue; // not the end face
			}
			const FVector Right = FVector::CrossProduct(FVector::UpVector, Dir);
			const FVector D = Hit.Location - End.Location;
			const float Along = FVector::DotProduct(D, Dir);
			const float Across = FVector::DotProduct(D, Right);
			const float Height = FMath::Max(End.Height, 10.f);
			if (FMath::Abs(Along) > 100.f || FMath::Abs(Across) > End.Width * 0.5f + 10.f || D.Z > 20.f || D.Z < -Height - 20.f)
			{
				continue;
			}
			const float Score = FMath::Abs(Along);
			if (Score >= BestScore)
			{
				continue;
			}
			BestScore = Score;
			const float Room = FMath::Max(0.f, End.Width * 0.5f - BeamSnapGrid * 0.5f);
			const float Step = FMath::Clamp(FMath::RoundToFloat(Across / BeamSnapGrid) * BeamSnapGrid, -Room, Room);
			Out.Location = End.Location + Right * Step - FVector(0.f, 0.f, Height * 0.5f);
			Out.Normal = Dir;
			Out.Up = FVector::UpVector;
			Out.bExactUp = false;
			Out.What = TEXT("road end");
		}
		return BestScore < TNumericLimits<float>::Max();
	}

	/** Game buildings: grids on their faces in their own axes. */
	bool SnapBuilding(UClass* Class, const FTransform& T, const FHitResult& Hit, FRMBeamSnap& Out)
	{
		const FVector N = T.InverseTransformVectorNoScale(Hit.ImpactNormal).GetSafeNormal();
		const FVector AbsN = N.GetAbs();
		const int32 Axis = AbsN.X >= AbsN.Y && AbsN.X >= AbsN.Z ? 0 : (AbsN.Y >= AbsN.Z ? 1 : 2);
		if (AbsN[Axis] < 0.95f)
		{
			return false; // a sloped face (ramps): as aimed
		}
		FVector P = T.InverseTransformPosition(Hit.Location);
		FVector LocalUp = Axis == 2 ? FVector::ForwardVector : FVector::UpVector;
		bool bExact = false;
		const UObject* CDO = Class->GetDefaultObject();
		const FString ClassName = Class->GetName();
		if (ClassName.Contains(TEXT("Beam")) && ClassName.Contains(TEXT("Connector")))
		{
			// Beam connectors (single and double): one point per face, its middle (the connector's origin is its
			// middle, on the beam's centre line), the beam leaving straight out of the face aimed at.
			for (int32 A = 0; A < 3; ++A)
			{
				if (A != Axis)
				{
					P[A] = 0.f;
				}
			}
			FVector LocalN = FVector::ZeroVector;
			LocalN[Axis] = N[Axis] >= 0.f ? 1.f : -1.f;
			Out.Location = T.TransformPosition(P);
			Out.Normal = T.TransformVectorNoScale(LocalN).GetSafeNormal();
			Out.Up = T.TransformVectorNoScale(Axis == 2 ? FVector::ForwardVector : FVector::UpVector).GetSafeNormal();
			Out.bExactUp = false;
			Out.What = TEXT("beam connector");
			return true;
		}
		if (ClassName.Contains(TEXT("Beam")) && ClassName.Contains(TEXT("Support")))
		{
			// The beam support: one point, the middle of its top (its Z is out of the face it stands on, its origin on
			// that face; the beams go on its top). Its sides: as aimed.
			if (Axis != 2 || N.Z < 0.f)
			{
				return false;
			}
			Out.Location = T.TransformPosition(FVector(0.f, 0.f, P.Z));
			Out.Normal = T.TransformVectorNoScale(FVector::UpVector).GetSafeNormal();
			Out.Up = T.TransformVectorNoScale(FVector::ForwardVector).GetSafeNormal();
			Out.bExactUp = false;
			Out.What = TEXT("beam support");
			return true;
		}
		if (const AFGBuildableFoundation* Foundation = Cast<AFGBuildableFoundation>(CDO))
		{
			// Origin half way up, centred: X the depth, Y the width.
			const FVector Half(Foundation->mDepth * 0.5f, Foundation->mWidth * 0.5f, Foundation->mHeight * 0.5f);
			for (int32 A = 0; A < 3; ++A)
			{
				if (A != Axis)
				{
					P[A] = FromEdge(P[A], -Half[A], Half[A]); // on the grid's corners, from the foundation's corner
				}
			}
			Out.What = TEXT("foundation");
		}
		else if (const AFGBuildableWall* Wall = Cast<AFGBuildableWall>(CDO))
		{
			// Origin at the foot, in the middle: X through the wall, Y along it, Z up. Whole metres from the middle.
			const FVector Min(-25.f, -Wall->mWidth * 0.5f, 0.f);
			const FVector Max(25.f, Wall->mWidth * 0.5f, Wall->mHeight);
			for (int32 A = 0; A < 3; ++A)
			{
				if (A != Axis)
				{
					P[A] = A == 0 ? 0.f : FromMiddle(P[A], Min[A], Max[A]);
				}
			}
			Out.What = TEXT("wall");
		}
		else if (Cast<AFGBuildableBeam>(CDO))
		{
			// The game's beams run along X from their origin, their section centred on it.
			if (Axis == 0)
			{
				P.Y = 0.f; // the end face: its centre, continuing the beam
				P.Z = 0.f;
				LocalUp = FVector::UpVector;
				bExact = true;
				Out.What = TEXT("beam end");
			}
			else
			{
				P.X = CellFromOrigin(P.X);
				P[Axis == 1 ? 2 : 1] = 0.f;
				Out.What = TEXT("beam");
			}
		}
		else
		{
			for (int32 A = 0; A < 3; ++A)
			{
				if (A != Axis)
				{
					P[A] = CellFromOrigin(P[A]);
				}
			}
			Out.What = TEXT("grid");
		}
		FVector LocalN = FVector::ZeroVector;
		LocalN[Axis] = N[Axis] >= 0.f ? 1.f : -1.f;
		Out.Location = T.TransformPosition(P);
		Out.Normal = T.TransformVectorNoScale(LocalN).GetSafeNormal();
		Out.Up = T.TransformVectorNoScale(LocalUp).GetSafeNormal();
		Out.bExactUp = bExact;
		return true;
	}
}

bool RMBeamSnap::ResolveBuilding(UWorld* World, const FHitResult& Hit, UClass*& OutClass, FTransform& OutTransform)
{
	return RMBeamSnapDetail::ResolveBuildingImpl(World, Hit, OutClass, OutTransform);
}

FVector RMBeamSnap::NearestQuarter(const FVector& Up, const FVector& Normal, const FVector& Want)
{
	FVector Best = Up;
	float BestDot = -2.f;
	for (int32 Q = 0; Q < 4; ++Q)
	{
		const FVector C = Up.RotateAngleAxis(90.f * Q, Normal);
		const float D = FVector::DotProduct(C, Want);
		if (D > BestDot)
		{
			BestDot = D;
			Best = C;
		}
	}
	return Best;
}

bool RMBeamSnap::Find(UWorld* World, const FHitResult& Hit, FRMBeamSnap& Out)
{
	AActor* Actor = Hit.GetActor();
	if (ARMBuildableCurvedBeam* Beam = Cast<ARMBuildableCurvedBeam>(Actor))
	{
		return RMBeamSnapDetail::SnapCurvedBeam(Beam, Hit, Out);
	}
	if (ARMBuildableFence* Fence = Cast<ARMBuildableFence>(Actor))
	{
		return Fence->IsWall() && RMBeamSnapDetail::SnapFenceWall(Fence, Hit, Out);
	}
	if (ARMBuildableTunnel* Tunnel = Cast<ARMBuildableTunnel>(Actor))
	{
		float Depth = 0.f;
		if (Tunnel->GetAttachFace(Hit.Location, Hit.ImpactNormal, Out.Location, Out.Normal, Out.Up, Depth))
		{
			Out.What = TEXT("tunnel");
			return true;
		}
		return false;
	}
	if (ARMBuildableGantry* Gantry = Cast<ARMBuildableGantry>(Actor))
	{
		float Depth = 0.f;
		FVector Along;
		if (Gantry->GetAttachFace(Hit.Location, Hit.ImpactNormal, Out.Location, Out.Normal, Depth, Along))
		{
			Out.Up = Along.IsNearlyZero() ? FVector::UpVector : Along;
			Out.What = TEXT("gantry");
			return true;
		}
		return false;
	}
	if (Cast<ARMBuildableRoad>(Actor) || Cast<ARMBuildableIntersection>(Actor))
	{
		return RMBeamSnapDetail::SnapRoadEnd(World, Hit, Out);
	}
	if (Cast<ARMBuildableProcedural>(Actor))
	{
		return false; // other Road Maker pieces: as aimed
	}
	UClass* Class = nullptr;
	FTransform T;
	return RMBeamSnap::ResolveBuilding(World, Hit, Class, T) && Class && RMBeamSnapDetail::SnapBuilding(Class, T, Hit, Out);
}
