#include "Holograms/RMBeamFollow.h"
#include "Buildables/RMBuildableFence.h"
#include "Buildables/RMBuildableIntersection.h"
#include "Buildables/RMBuildableRoad.h"
#include "Buildables/RMBuildableTunnel.h"
#include "RMRoadUtils.h"
#include "Engine/HitResult.h"

namespace RMBeamFollowDetail
{
	constexpr float PointStep = 100.f;   // grid across and up (1 m)
	constexpr int32 MaxPoints = 501;     // course points at most (sent to the server with the beam)

	/** Course points 1 m apart, further apart on long courses (at most MaxPoints: 1 km, 2 m apart). */
	float StepFor(float Length)
	{
		return FMath::Max(PointStep, Length / (MaxPoints - 1));
	}

	int32 MaxCountFor(float MaxLength, float Step)
	{
		return FMath::Max(2, FMath::FloorToInt(MaxLength / Step) + 1);
	}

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

	bool FollowRoad(ARMBuildableRoad* Road, const FHitResult& Hit, float MaxLength, FRMBeamCourse& Out)
	{
		const float Step = StepFor(FMath::Min(Road->GetLength(), MaxLength));
		const int32 MaxCount = MaxCountFor(MaxLength, Step);
		TArray<FRMFrame> Frames;
		Road->GetWorldFrames(Frames, Step);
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
		if (bArch && Below > Road->GetRoadHeight() + 50.f && FMath::Abs(Lateral) > Half - 200.f)
		{
			// Under the arch on this side: the beam's centre on the arch's line at the edge, worked out exactly from the
			// arch's own formula (a smooth curve through the 1 m samples rounds off the corners at the pillars and stops
			// short of them). A bridge: the span aimed at, between the pillars. In the samples (about 1 m apart) a pillar
			// is a flat stretch (as deep as the springing): an arch ends where its line, going down steeply, turns flat,
			// and the next begins where the flat turns steeply up again.
			const float Total = Road->GetLength();
			const float Crown = FMath::Max(Road->GetRoadHeight(), 10.f) + ARMBuildableRoad::ArchCrownBelow;
			auto Slope = [&](int32 J) // drop per cm between samples J and J + 1
			{
				return (Samples[J + 1].Y - Samples[J].Y) / FMath::Max(Samples[J + 1].X - Samples[J].X, 0.5f);
			};
			auto IsFlat = [&](int32 J) { return FMath::Abs(Samples[J + 1].Y - Samples[J].Y) < 0.5f; };
			TArray<FVector2D> Spans; // (from, to)
			float SpanStart = 0.f;
			bool bInArch = !(Samples.Num() > 1 && IsFlat(0)); // a half pillar at the start: starts flat
			for (int32 J = 1; J + 1 < Samples.Num(); ++J)
			{
				if (bInArch && Slope(J - 1) > 0.3f && IsFlat(J))
				{
					Spans.Add(FVector2D(SpanStart, Samples[J].X)); // down into a pillar
					bInArch = false;
				}
				else if (!bInArch && IsFlat(J - 1) && Slope(J) < -0.3f)
				{
					SpanStart = Samples[J].X; // up out of a pillar
					bInArch = true;
				}
			}
			if (bInArch)
			{
				Spans.Add(FVector2D(SpanStart, Total));
			}
			if (Spans.Num() == 0)
			{
				Spans.Add(FVector2D(0.f, Total));
			}
			// The span the aim is in (or the nearest).
			const float AimDist = Near.Dist;
			FVector2D Span(0.f, Total);
			float BestGap = TNumericLimits<float>::Max();
			for (const FVector2D& S : Spans)
			{
				const float Gap = AimDist < S.X ? S.X - AimDist : (AimDist > S.Y ? AimDist - S.Y : 0.f);
				if (Gap < BestGap && S.Y - S.X > 100.f)
				{
					BestGap = Gap;
					Span = S;
				}
			}
			const FVector2D ArchSpan = Span; // the whole arch (the formula), before the length limit
			// Kept within the beam's longest length, centred on the aim.
			const float MaxLen = MaxLength;
			if (Span.Y - Span.X > MaxLen)
			{
				const float From = FMath::Clamp(AimDist - MaxLen * 0.5f, Span.X, Span.Y - MaxLen);
				Span = FVector2D(From, From + MaxLen);
			}
			const int32 Pieces = FMath::Max(1, FMath::CeilToInt((Span.Y - Span.X) / StepFor(Span.Y - Span.X)));
			for (int32 I = 0; I <= Pieces; ++I)
			{
				const float D = FMath::Lerp(Span.X, Span.Y, static_cast<float>(I) / Pieces);
				FRMFrame F;
				if (!Road->GetFrameAt(D, F))
				{
					continue;
				}
				const float Drop = ARMBuildableRoad::ArchDropBetween(D, ArchSpan.X, FMath::Max(ArchSpan.Y, ArchSpan.X + 1.f), Crown);
				Out.Points.Add(F.Pos + F.Right * (Half * Side) - FVector::UpVector * Drop);
				Out.Ups.Add(F.Up);
				Out.Rights.Add(F.Right);
			}
			return Out.IsValid();
		}
		// On the road: every 1 m across from the centre line, out to the edges; the beam's centre on the road's top.
		const float Across = FMath::Clamp(FMath::RoundToFloat(Lateral / PointStep) * PointStep, -Half, Half);
		Window(First, Last, K, MaxCount);
		for (int32 I = First; I <= Last; ++I)
		{
			const FRMFrame& F = Frames[I];
			Out.Points.Add(F.Pos + F.Right * Across);
			Out.Ups.Add(F.Up);
			Out.Rights.Add(F.Right);
		}
		return Out.IsValid();
	}

	bool FollowFenceWall(ARMBuildableFence* Wall, const FHitResult& Hit, float MaxLength, FRMBeamCourse& Out)
	{
		const float Step = StepFor(FMath::Min(Wall->GetLength(), MaxLength));
		const int32 MaxCount = MaxCountFor(MaxLength, Step);
		TArray<FRMFrame> Frames;
		Wall->GetWorldFrames(Frames, Step);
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

	bool FollowCurb(ARMBuildableIntersection* X, const FHitResult& Hit, float MaxLength, FRMBeamCourse& Out)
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
		// The curb every 1 m, the beam's centre on it (the top of the slab).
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
		const int32 MaxCount = MaxCountFor(MaxLength, PointStep);
		if (Line.Num() > MaxCount)
		{
			Line.SetNum(MaxCount);
		}
		for (int32 I = 0; I < Line.Num(); ++I)
		{
			const FVector Fwd = (Line[FMath::Min(I + 1, Line.Num() - 1)] - Line[FMath::Max(I - 1, 0)]).GetSafeNormal();
			Out.Points.Add(Line[I]);
			Out.Ups.Add(FVector::UpVector);
			Out.Rights.Add(FVector::CrossProduct(FVector::UpVector, Fwd).GetSafeNormal());
		}
		return Out.IsValid();
	}
}

namespace RMBeamFollowDetail
{
	bool FollowTunnel(ARMBuildableTunnel* Tunnel, const FHitResult& Hit, float MaxLength, FRMBeamCourse& Out)
	{
		// Along the tunnel through the attachment point nearest the aim (every eighth of the arc, inside or outside),
		// the beam's centre on the face.
		TArray<FVector> Points, Ups;
		if (Tunnel->GetEndArchCourse(Hit.Location, Hit.ImpactNormal, PointStep, Points, Ups))
		{
			// Aimed at an end of the tunnel: the arch there, foot to foot.
			for (int32 I = 0; I < Points.Num(); ++I)
			{
				const FVector Fwd = (Points[FMath::Min(I + 1, Points.Num() - 1)] - Points[FMath::Max(I - 1, 0)]).GetSafeNormal();
				Out.Points.Add(Points[I]);
				Out.Ups.Add(Ups[I]);
				Out.Rights.Add(FVector::CrossProduct(Ups[I], Fwd).GetSafeNormal());
			}
			return Out.IsValid();
		}
		if (!Tunnel->GetFollowCourse(Hit.Location, Hit.ImpactNormal, PointStep, Points, Ups))
		{
			return false;
		}
		// Long tunnels: fewer points (at most MaxPoints) and at most MaxLength, centred on the aim.
		const int32 Every = FMath::Max(1, FMath::CeilToInt(static_cast<float>(Points.Num()) / MaxPoints));
		TArray<FVector> P, U;
		for (int32 I = 0; I < Points.Num(); I += Every)
		{
			P.Add(Points[I]);
			U.Add(Ups[I]);
		}
		if (P.Last() != Points.Last())
		{
			P.Add(Points.Last());
			U.Add(Ups.Last());
		}
		int32 K = 0;
		float Best = TNumericLimits<float>::Max();
		for (int32 I = 0; I < P.Num(); ++I)
		{
			const float D = FVector::DistSquared(P[I], Hit.Location);
			if (D < Best)
			{
				Best = D;
				K = I;
			}
		}
		int32 First = 0, Last = P.Num() - 1;
		Window(First, Last, K, MaxCountFor(MaxLength, PointStep * Every));
		for (int32 I = First; I <= Last; ++I)
		{
			const FVector Fwd = (P[FMath::Min(I + 1, Last)] - P[FMath::Max(I - 1, First)]).GetSafeNormal();
			Out.Points.Add(P[I]);
			Out.Ups.Add(U[I]);
			Out.Rights.Add(FVector::CrossProduct(U[I], Fwd).GetSafeNormal());
		}
		return Out.IsValid();
	}
}

bool RMBeamFollow::Find(UWorld* World, const FHitResult& InHit, float MaxLength, FRMBeamCourse& Out)
{
	Out = FRMBeamCourse();
	const FHitResult Hit = RMRoadUtils::ThroughMarking(InHit); // a lane marking: its road
	AActor* Actor = Hit.GetActor();
	if (ARMBuildableRoad* Road = Cast<ARMBuildableRoad>(Actor))
	{
		return RMBeamFollowDetail::FollowRoad(Road, Hit, MaxLength, Out);
	}
	if (ARMBuildableFence* Fence = Cast<ARMBuildableFence>(Actor))
	{
		return Fence->IsWall() && RMBeamFollowDetail::FollowFenceWall(Fence, Hit, MaxLength, Out);
	}
	if (ARMBuildableTunnel* Tunnel = Cast<ARMBuildableTunnel>(Actor))
	{
		return RMBeamFollowDetail::FollowTunnel(Tunnel, Hit, MaxLength, Out);
	}
	if (ARMBuildableIntersection* X = Cast<ARMBuildableIntersection>(Actor))
	{
		return RMBeamFollowDetail::FollowCurb(X, Hit, MaxLength, Out);
	}
	return false;
}
