#include "Holograms/RMBeamFollow.h"
#include "Buildables/RMBuildableFence.h"
#include "Buildables/RMBuildableIntersection.h"
#include "Buildables/RMBuildableRoad.h"
#include "RMRoadUtils.h"
#include "Engine/HitResult.h"

namespace RMBeamFollowDetail
{
	constexpr float PointStep = 100.f;   // course points 1 m apart
	constexpr float BeamHalf = 50.f;     // half the beam: it rests on what it follows (or hangs under an arch)
	constexpr float SpanJump = 100.f;    // an arch's line jumping this much in 1 m: a pillar face (bridge spans)

	/** Keeps at most MaxCount points of [First, Last], centred on Aim. */
	void Window(int32& First, int32& Last, int32 Aim, int32 MaxCount)
	{
		if (Last - First + 1 <= MaxCount)
		{
			return;
		}
		First = FMath::Max(First, Aim - MaxCount / 2);
		Last = FMath::Min(Last, First + MaxCount - 1);
		First = FMath::Max(First, Last - MaxCount + 1);
	}

	int32 Nearest(const TArray<FRMFrame>& Frames, const FVector& P)
	{
		int32 Best = 0;
		float BestD = TNumericLimits<float>::Max();
		for (int32 I = 0; I < Frames.Num(); ++I)
		{
			const float D = FVector::DistSquared(Frames[I].Pos, P);
			if (D < BestD)
			{
				BestD = D;
				Best = I;
			}
		}
		return Best;
	}

	bool FollowRoad(ARMBuildableRoad* Road, const FHitResult& Hit, int32 MaxCount, FRMBeamCourse& Out)
	{
		TArray<FRMFrame> Frames;
		Road->GetWorldFrames(Frames, PointStep);
		if (Frames.Num() < 2)
		{
			return false;
		}
		const int32 K = Nearest(Frames, Hit.Location);
		const FRMFrame& Near = Frames[K];
		const float Half = Road->GetRoadWidth() * 0.5f;
		const float Lateral = FVector::DotProduct(Hit.Location - Near.Pos, Near.Right);
		const float Below = FVector::DotProduct(Near.Pos - Hit.Location, Near.Up);
		const float Side = Lateral >= 0.f ? 1.f : -1.f;
		const int32 SideBit = Side < 0.f ? 0 : 1; // left = -Right (bit 0), right = +Right (bit 1)
		const uint8 Kind = Road->GetSlopeKinds().KindOf(SideBit);
		const bool bArch = (Kind == RMSlopeKind::Arch || Kind == RMSlopeKind::Bridge) && (Road->GetSlopeSides() & (1 << SideBit)) != 0;
		const TArray<FVector2D>& Samples = SideBit == 0 ? Road->GetSlopeLeft() : Road->GetSlopeRight();

		int32 First = 0, Last = Frames.Num() - 1;
		if (bArch && Samples.Num() > 0 && Below > Road->GetRoadHeight() + 50.f && FMath::Abs(Lateral) > Half - 200.f)
		{
			// Under the arch on this side: the arch's line at the edge (its drop below the edge), the beam hanging under
			// it. A bridge: the span aimed at only (the line jumps at the pillars' faces).
			TArray<float> Drops;
			for (const FRMFrame& F : Frames)
			{
				Drops.Add(ARMBuildableRoad::SlopeDropAt(Samples, F.Dist));
			}
			First = K;
			while (First > 0 && FMath::Abs(Drops[First] - Drops[First - 1]) < SpanJump)
			{
				--First;
			}
			Last = K;
			while (Last < Frames.Num() - 1 && FMath::Abs(Drops[Last + 1] - Drops[Last]) < SpanJump)
			{
				++Last;
			}
			Window(First, Last, K, MaxCount);
			for (int32 I = First; I <= Last; ++I)
			{
				const FRMFrame& F = Frames[I];
				Out.Points.Add(F.Pos + F.Right * (Half * Side) - FVector::UpVector * (Drops[I] + BeamHalf));
				Out.Ups.Add(F.Up);
				Out.Rights.Add(F.Right);
			}
			return Out.IsValid();
		}
		// On the road: every 1 m across from the centre line, out to the edges; resting on the top.
		const float Across = FMath::Clamp(FMath::RoundToFloat(Lateral / PointStep) * PointStep, -Half, Half);
		Window(First, Last, K, MaxCount);
		for (int32 I = First; I <= Last; ++I)
		{
			const FRMFrame& F = Frames[I];
			Out.Points.Add(F.Pos + F.Right * Across + F.Up * BeamHalf);
			Out.Ups.Add(F.Up);
			Out.Rights.Add(F.Right);
		}
		return Out.IsValid();
	}

	bool FollowFenceWall(ARMBuildableFence* Wall, const FHitResult& Hit, int32 MaxCount, FRMBeamCourse& Out)
	{
		TArray<FRMFrame> Frames;
		Wall->GetWorldFrames(Frames, PointStep);
		if (Frames.Num() < 2)
		{
			return false;
		}
		// Along the wall's centre line, every 1 m in height from its foot to its top.
		const int32 K = Nearest(Frames, Hit.Location);
		const float Levels = FMath::Max(1.f, FMath::RoundToFloat(Wall->GetHeight() / PointStep));
		const float Level = FMath::Clamp(FMath::RoundToFloat((Hit.Location.Z - Frames[K].Pos.Z) / PointStep), 0.f, Levels);
		int32 First = 0, Last = Frames.Num() - 1;
		Window(First, Last, K, MaxCount);
		for (int32 I = First; I <= Last; ++I)
		{
			const FRMFrame& F = Frames[I];
			Out.Points.Add(F.Pos + FVector::UpVector * (PointStep * Level));
			Out.Ups.Add(FVector::UpVector);
			Out.Rights.Add(F.Right);
		}
		return Out.IsValid();
	}

	bool FollowCurb(ARMBuildableIntersection* X, const FHitResult& Hit, int32 MaxCount, FRMBeamCourse& Out)
	{
		TArray<TArray<FVector>> Curbs;
		X->GetWorldCurbs(Curbs);
		const TArray<FVector>* Best = nullptr;
		float BestD = 800.f * 800.f;
		for (const TArray<FVector>& Curb : Curbs)
		{
			for (int32 I = 0; I + 1 < Curb.Num(); ++I)
			{
				const FVector Seg = Curb[I + 1] - Curb[I];
				const float T = FMath::Clamp(FVector::DotProduct(Hit.Location - Curb[I], Seg) / FMath::Max(Seg.SizeSquared(), 1.f), 0.f, 1.f);
				const float D = FVector::DistSquared(Curb[I] + Seg * T, Hit.Location);
				if (D < BestD)
				{
					BestD = D;
					Best = &Curb;
				}
			}
		}
		if (!Best || Best->Num() < 2)
		{
			return false;
		}
		// The curb every 1 m, resting on the top of the slab along it.
		TArray<FVector> Line;
		Line.Add((*Best)[0]);
		float Carry = 0.f;
		for (int32 I = 0; I + 1 < Best->Num(); ++I)
		{
			const FVector A = (*Best)[I];
			const FVector B = (*Best)[I + 1];
			const float L = FVector::Dist(A, B);
			float D = PointStep - Carry;
			while (D <= L)
			{
				Line.Add(FMath::Lerp(A, B, D / FMath::Max(L, 0.01f)));
				D += PointStep;
			}
			Carry = L - (D - PointStep);
		}
		if (FVector::Dist(Line.Last(), Best->Last()) > 10.f)
		{
			Line.Add(Best->Last());
		}
		if (Line.Num() > MaxCount)
		{
			Line.SetNum(MaxCount);
		}
		for (int32 I = 0; I < Line.Num(); ++I)
		{
			const FVector Fwd = (Line[FMath::Min(I + 1, Line.Num() - 1)] - Line[FMath::Max(I - 1, 0)]).GetSafeNormal();
			Out.Points.Add(Line[I] + FVector::UpVector * BeamHalf);
			Out.Ups.Add(FVector::UpVector);
			Out.Rights.Add(FVector::CrossProduct(FVector::UpVector, Fwd).GetSafeNormal());
		}
		return Out.IsValid();
	}
}

bool RMBeamFollow::Find(UWorld* World, const FHitResult& InHit, float MaxLength, FRMBeamCourse& Out)
{
	Out = FRMBeamCourse();
	const FHitResult Hit = RMRoadUtils::ThroughMarking(InHit); // a lane marking: its road
	const int32 MaxCount = FMath::Max(2, FMath::FloorToInt(MaxLength / RMBeamFollowDetail::PointStep) + 1);
	AActor* Actor = Hit.GetActor();
	if (ARMBuildableRoad* Road = Cast<ARMBuildableRoad>(Actor))
	{
		return RMBeamFollowDetail::FollowRoad(Road, Hit, MaxCount, Out);
	}
	if (ARMBuildableFence* Fence = Cast<ARMBuildableFence>(Actor))
	{
		return Fence->IsWall() && RMBeamFollowDetail::FollowFenceWall(Fence, Hit, MaxCount, Out);
	}
	if (ARMBuildableIntersection* X = Cast<ARMBuildableIntersection>(Actor))
	{
		return RMBeamFollowDetail::FollowCurb(X, Hit, MaxCount, Out);
	}
	return false;
}
