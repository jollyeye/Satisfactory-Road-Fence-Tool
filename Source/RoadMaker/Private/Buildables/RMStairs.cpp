#include "Buildables/RMStairs.h"

namespace RMStairs
{
	static FRMFrame Between(const FRMFrame& A, const FRMFrame& B, double T)
	{
		FRMFrame F;
		F.Pos = A.Pos + (B.Pos - A.Pos) * T;
		F.Fwd = (A.Fwd + (B.Fwd - A.Fwd) * T).GetSafeNormal();
		F.Right = (A.Right + (B.Right - A.Right) * T).GetSafeNormal();
		F.Up = (A.Up + (B.Up - A.Up) * T).GetSafeNormal();
		F.Dist = float(A.Dist + (B.Dist - A.Dist) * T);
		return F;
	}

	/** The step height that divides the road's rise into whole steps. */
	static double FitStep(const TArray<FRMFrame>& Frames)
	{
		const double Rise = FMath::Abs(Frames[Frames.Num() - 1].Pos.Z - Frames[0].Pos.Z);
		const int32 Steps = int32(Rise / StepHeight + 0.5);
		return Steps > 0 ? Rise / Steps : double(StepHeight);
	}

	/**
	 * Walks along the road: OnTread(from, to, height) for every level stretch between two cross-sections, OnRiser(where,
	 * height before, height after) wherever the road passes halfway between two steps. The first and last treads are half
	 * ones, level with the road's ends.
	 */
	template <typename TTread, typename TRiser>
	static void Walk(const TArray<FRMFrame>& Frames, TTread OnTread, TRiser OnRiser)
	{
		const double Step = FitStep(Frames);
		const double Base = Frames[0].Pos.Z;
		int32 Level = 0;
		for (int32 I = 0; I + 1 < Frames.Num(); ++I)
		{
			const FRMFrame& A = Frames[I];
			const FRMFrame& B = Frames[I + 1];
			const double ZA = A.Pos.Z - Base, ZB = B.Pos.Z - Base;
			FRMFrame From = A;
			while (true)
			{
				const bool bUp = ZB > (Level + 0.5) * Step;
				if (!bUp && ZB >= (Level - 0.5) * Step)
				{
					break;
				}
				const double At = (bUp ? Level + 0.5 : Level - 0.5) * Step;
				const double T = FMath::Clamp((At - ZA) / (ZB - ZA), 0.0, 1.0);
				const FRMFrame F = Between(A, B, T);
				if (F.Dist > From.Dist + 0.01f)
				{
					OnTread(From, F, Base + Level * Step);
				}
				const int32 Next = bUp ? Level + 1 : Level - 1;
				OnRiser(F, Base + Level * Step, Base + Next * Step);
				Level = Next;
				From = F;
			}
			if (B.Dist > From.Dist + 0.01f)
			{
				OnTread(From, B, Base + Level * Step);
			}
		}
	}

	int32 CountSteps(const TArray<FRMFrame>& Frames)
	{
		int32 Count = 0;
		if (Frames.Num() >= 2)
		{
			Walk(Frames, [](const FRMFrame&, const FRMFrame&, double) {}, [&Count](const FRMFrame&, double, double) { ++Count; });
		}
		return Count;
	}

	/** A cross-section's side point (Side -1 left, +1 right) at a height. */
	static FVector Edge(const FRMFrame& F, float Half, float Side, double Z)
	{
		const FVector P = F.Pos + F.Right * (Half * Side);
		return FVector(P.X, P.Y, Z);
	}

	/** Underside height at a cross-section: the slab's underside, taken straight down (so all vertical edges meet). */
	static double Under(const FRMFrame& F, float Height)
	{
		return F.Pos.Z - Height / FMath::Max(double(F.Up.Z), 0.5);
	}

	/** A quad with a normal per side (P0, P3 at the first cross-section, P1, P2 at the second). */
	static void Face(FRMMesh& M, const RMGeometry::FRMSideUV& Layout, const FVector& P0, const FVector& P1, const FVector& P2, const FVector& P3,
		const FVector& N0, const FVector& N1, const FVector& Tangent, float Along0, float Along1, bool bPlain)
	{
		const FVector P[4] = { P0, P1, P2, P3 };
		int32 V[4];
		for (int32 K = 0; K < 4; ++K)
		{
			const bool bFirst = K == 0 || K == 3;
			const float Along = (bFirst ? Along0 : Along1) / 100.f;
			const float Row = K < 2 ? 0.f : float((P[K] - P[3 - K]).Size() / 100.0);
			V[K] = M.AddVertex(P[K], bFirst ? N0 : N1, FVector2D(Along / 4.f, Row / 4.f), Tangent);
			RMGeometry::AddSideUV(M, Layout, Row, Along, bPlain);
		}
		M.AddTriangle(V[0], V[1], V[2], N0 + N1);
		M.AddTriangle(V[0], V[2], V[3], N0 + N1);
	}

	void Build(const TArray<FRMFrame>& Frames, float Width, float Height, bool bStartCap, bool bEndCap, FRMMesh& Steps, FRMMesh& Body)
	{
		if (Frames.Num() < 2)
		{
			return;
		}
		const float Half = Width * 0.5f;
		const FVector Up(0.0, 0.0, 1.0);
		const RMGeometry::FRMSideUV Layout = RMGeometry::MakeSideUV(false, Frames[Frames.Num() - 1].Dist);
		RMGeometry::PadSideUV(Steps);
		RMGeometry::PadSideUV(Body);
		const int32 StepsFirst = Steps.Vertices.Num(), StepsTri = Steps.Triangles.Num();
		const int32 BodyFirst = Body.Vertices.Num(), BodyTri = Body.Triangles.Num();
		Walk(Frames,
			[&](const FRMFrame& A, const FRMFrame& B, double Z)
			{
				const FVector AL = Edge(A, Half, -1.f, Z), AR = Edge(A, Half, 1.f, Z), BL = Edge(B, Half, -1.f, Z), BR = Edge(B, Half, 1.f, Z);
				Face(Steps, Layout, AL, BL, BR, AR, Up, Up, A.Fwd, A.Dist, B.Dist, true);
				const double UA = Under(A, Height), UB = Under(B, Height);
				const FVector DAL = Edge(A, Half, -1.f, UA), DAR = Edge(A, Half, 1.f, UA), DBL = Edge(B, Half, -1.f, UB), DBR = Edge(B, Half, 1.f, UB);
				Face(Body, Layout, AL, BL, DBL, DAL, -A.Right, -B.Right, A.Fwd, A.Dist, B.Dist, false);
				Face(Body, Layout, AR, BR, DBR, DAR, A.Right, B.Right, A.Fwd, A.Dist, B.Dist, false);
				Face(Body, Layout, DAL, DBL, DBR, DAR, -A.Up, -B.Up, A.Fwd, A.Dist, B.Dist, true);
			},
			[&](const FRMFrame& F, double Before, double After)
			{
				const double Low = FMath::Min(Before, After), High = FMath::Max(Before, After);
				const FVector Ahead = FVector(F.Fwd.X, F.Fwd.Y, 0.0).GetSafeNormal();
				const FVector N = After > Before ? -Ahead : Ahead; // faces the lower step
				Face(Steps, Layout, Edge(F, Half, -1.f, High), Edge(F, Half, 1.f, High), Edge(F, Half, 1.f, Low), Edge(F, Half, -1.f, Low), N, N,
					F.Right, F.Dist, F.Dist, true);
			});
		for (int32 End = 0; End < 2; ++End)
		{
			if (!(End == 0 ? bStartCap : bEndCap))
			{
				continue;
			}
			const FRMFrame& F = End == 0 ? Frames[0] : Frames[Frames.Num() - 1];
			const FVector Ahead = FVector(F.Fwd.X, F.Fwd.Y, 0.0).GetSafeNormal();
			const FVector N = End == 0 ? -Ahead : Ahead;
			const double Z = F.Pos.Z, U = Under(F, Height);
			Face(Body, Layout, Edge(F, Half, -1.f, Z), Edge(F, Half, 1.f, Z), Edge(F, Half, 1.f, U), Edge(F, Half, -1.f, U), N, N, F.Right, F.Dist,
				F.Dist, true);
		}
		// Long pieces: the distances along kept small (half-float UVs), as on the road's sides.
		RMGeometry::WrapSideUV(Steps, Layout, StepsFirst, StepsTri);
		RMGeometry::WrapSideUV(Body, Layout, BodyFirst, BodyTri);
	}

	void StepEdges(const TArray<FRMFrame>& Frames, float Width, TArray<FVector>& OutLeft, TArray<FVector>& OutRight)
	{
		OutLeft.Reset();
		OutRight.Reset();
		if (Frames.Num() < 2)
		{
			return;
		}
		const float Half = Width * 0.5f;
		auto Add = [&](const FRMFrame& F, double Z)
		{
			OutLeft.Add(Edge(F, Half, -1.f, Z));
			OutRight.Add(Edge(F, Half, 1.f, Z));
		};
		Add(Frames[0], Frames[0].Pos.Z);
		Walk(Frames, [](const FRMFrame&, const FRMFrame&, double) {},
			[&Add](const FRMFrame& F, double Before, double After) { Add(F, FMath::Max(Before, After)); });
		Add(Frames[Frames.Num() - 1], Frames[Frames.Num() - 1].Pos.Z);
	}
}
