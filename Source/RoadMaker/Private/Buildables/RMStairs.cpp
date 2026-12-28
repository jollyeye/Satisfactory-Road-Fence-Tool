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

	/** A level stretch of a tread from A to B at Z, or a riser at A from Z to Z2 (heights before and after it). */
	struct FPiece
	{
		bool bRiser = false;
		FRMFrame A;
		FRMFrame B;
		double Z = 0.0;
		double Z2 = 0.0;
		int32 Stretch = 0; // between which two frames
	};

	/**
	 * Walks along the road: treads, and a riser wherever the road passes halfway between two steps. The first and last
	 * treads are half ones, level with the road's ends.
	 */
	static void Walk(const TArray<FRMFrame>& Frames, TArray<FPiece>& Out)
	{
		if (Frames.Num() < 2)
		{
			return;
		}
		const double Step = FitStep(Frames);
		const double Base = Frames[0].Pos.Z;
		int32 Level = 0;
		for (int32 I = 0; I + 1 < Frames.Num(); ++I)
		{
			const FRMFrame& A = Frames[I];
			const FRMFrame& B = Frames[I + 1];
			const double ZA = A.Pos.Z - Base, ZB = B.Pos.Z - Base;
			FRMFrame From = A;
			auto Tread = [&](const FRMFrame& To)
			{
				if (To.Dist > From.Dist + 0.05f)
				{
					FPiece P;
					P.A = From;
					P.B = To;
					P.Z = P.Z2 = Base + Level * Step;
					P.Stretch = I;
					Out.Add(P);
				}
			};
			while (true)
			{
				const bool bUp = ZB > (Level + 0.5) * Step;
				if (!bUp && ZB >= (Level - 0.5) * Step)
				{
					break;
				}
				const double At = (bUp ? Level + 0.5 : Level - 0.5) * Step;
				const FRMFrame F = Between(A, B, FMath::Clamp((At - ZA) / (ZB - ZA), 0.0, 1.0));
				Tread(F);
				FPiece R;
				R.bRiser = true;
				R.A = R.B = F;
				R.Z = Base + Level * Step;
				Level += bUp ? 1 : -1;
				R.Z2 = Base + Level * Step;
				R.Stretch = I;
				Out.Add(R);
				From = F;
			}
			Tread(B);
		}
	}

	int32 CountSteps(const TArray<FRMFrame>& Frames)
	{
		TArray<FPiece> Pieces;
		Walk(Frames, Pieces);
		int32 Count = 0;
		for (const FPiece& P : Pieces)
		{
			Count += P.bRiser ? 1 : 0;
		}
		return Count;
	}

	void AddRiserFrames(TArray<FRMFrame>& Frames)
	{
		TArray<FPiece> Pieces;
		Walk(Frames, Pieces);
		TArray<FRMFrame> Out;
		int32 Next = 0;
		for (int32 I = 0; I < Frames.Num(); ++I)
		{
			Out.Add(Frames[I]);
			for (; Next < Pieces.Num() && Pieces[Next].Stretch == I; ++Next)
			{
				const FPiece& P = Pieces[Next];
				if (P.bRiser && I + 1 < Frames.Num() && P.A.Dist > Out[Out.Num() - 1].Dist + 0.05f && P.A.Dist < Frames[I + 1].Dist - 0.05f)
				{
					Out.Add(P.A);
				}
			}
		}
		Frames = Out;
	}

	void InnerLine(const TArray<FRMFrame>& Frames, TArray<FVector2D>& Out)
	{
		Out.Reset();
		if (Frames.Num() < 2)
		{
			return;
		}
		TArray<FPiece> Pieces;
		Walk(Frames, Pieces);
		Out.Add(FVector2D(Frames[0].Dist, Frames[0].Pos.Z));
		for (const FPiece& P : Pieces)
		{
			if (P.bRiser)
			{
				Out.Add(FVector2D(P.A.Dist, FMath::Min(P.Z, P.Z2)));
			}
		}
		Out.Add(FVector2D(Frames[Frames.Num() - 1].Dist, Frames[Frames.Num() - 1].Pos.Z));
	}

	double HeightAt(const TArray<FVector2D>& Line, float Dist)
	{
		if (Line.Num() == 0)
		{
			return 0.0;
		}
		for (int32 I = 0; I < Line.Num(); ++I)
		{
			if (Line[I].X >= Dist)
			{
				if (I == 0)
				{
					break;
				}
				const FVector2D& A = Line[I - 1];
				const FVector2D& B = Line[I];
				return B.X - A.X > 1e-3 ? A.Y + (B.Y - A.Y) * (Dist - A.X) / (B.X - A.X) : FMath::Min(A.Y, B.Y);
			}
		}
		return Dist <= Line[0].X ? Line[0].Y : Line[Line.Num() - 1].Y;
	}

	/** A cross-section's side point (Side -1 left, +1 right; or anywhere between) at a height. */
	static FVector At(const FRMFrame& F, double Across, double Z)
	{
		const FVector P = F.Pos + F.Right * Across;
		return FVector(P.X, P.Y, Z);
	}

	/** Underside height at a cross-section: the slab's underside, taken straight down (so all vertical edges meet). */
	static double Under(const FRMFrame& F, float Height)
	{
		return F.Pos.Z - Height / FMath::Max(double(F.Up.Z), 0.5);
	}

	static FVector Ahead(const FRMFrame& F)
	{
		return FVector(F.Fwd.X, F.Fwd.Y, 0.0).GetSafeNormal();
	}

	struct FPoint
	{
		FVector P;
		FVector N;
		float Along; // cm along the road
		float Row;   // cm down from the top
	};

	/** A flat patch of Cols x Rows points (row by row), looking towards Facing. Squeezed-together parts are left out. */
	static void Patch(FRMMesh& M, const RMGeometry::FRMSideUV& Layout, const TArray<FPoint>& Points, int32 Cols, const FVector& Facing,
		const FVector& Tangent, bool bPlain)
	{
		const int32 First = M.Vertices.Num();
		for (const FPoint& Q : Points)
		{
			M.AddVertex(Q.P, Q.N.GetSafeNormal(), FVector2D(Q.Along / 400.0, Q.Row / 400.0), Tangent);
			RMGeometry::AddSideUV(M, Layout, Q.Row / 100.f, Q.Along / 100.f, bPlain);
		}
		auto Add = [&](int32 A, int32 B, int32 C)
		{
			if (FVector::CrossProduct(Points[B].P - Points[A].P, Points[C].P - Points[A].P).SizeSquared() > 0.01)
			{
				M.AddTriangle(First + A, First + B, First + C, Facing);
			}
		};
		const int32 Rows = Points.Num() / Cols;
		for (int32 R = 0; R + 1 < Rows; ++R)
		{
			for (int32 C = 0; C + 1 < Cols; ++C)
			{
				const int32 A = R * Cols + C;
				Add(A, A + 1, A + Cols + 1);
				Add(A, A + Cols + 1, A + Cols);
			}
		}
	}

	void Build(const TArray<FRMFrame>& Frames, float Width, float Height, bool bStartCap, bool bEndCap, const TArray<bool>* CoveredLeft,
		const TArray<bool>* CoveredRight, bool bBevel, FRMMesh& Steps, FRMMesh& Body)
	{
		if (Frames.Num() < 2)
		{
			return;
		}
		const double Half = Width * 0.5;
		const FVector Up(0.0, 0.0, 1.0);
		const RMGeometry::FRMSideUV Layout = RMGeometry::MakeSideUV(false, Frames[Frames.Num() - 1].Dist);
		RMGeometry::PadSideUV(Steps);
		RMGeometry::PadSideUV(Body);
		const int32 StepsFirst = Steps.Vertices.Num(), StepsTri = Steps.Triangles.Num();
		const int32 BodyFirst = Body.Vertices.Num(), BodyTri = Body.Triangles.Num();
		TArray<FPiece> Pieces;
		Walk(Frames, Pieces);
		TArray<FVector2D> Line;
		InnerLine(Frames, Line);

		// Places across, with the side they round towards (0: none).
		TArray<FVector2D> Across;
		Across.Add(FVector2D(-Half, bBevel ? -1.0 : 0.0));
		if (bBevel)
		{
			Across.Add(FVector2D(-Half + BevelWidth, 0.0));
			Across.Add(FVector2D(Half - BevelWidth, 0.0));
		}
		Across.Add(FVector2D(Half, bBevel ? 1.0 : 0.0));

		for (int32 K = 0; K < Pieces.Num(); ++K)
		{
			const FPiece& P = Pieces[K];
			if (P.bRiser)
			{
				const double Low = FMath::Min(P.Z, P.Z2), High = FMath::Max(P.Z, P.Z2);
				const FVector N = Ahead(P.A) * (P.Z2 > P.Z ? -1.0 : 1.0); // looks at the lower step
				TArray<FPoint> Points;
				for (int32 R = 0; R < 3; ++R)
				{
					if (R == 1 && !bBevel)
					{
						continue;
					}
					const double Z = R == 0 ? High : R == 1 ? High - BevelWidth : Low;
					for (const FVector2D& X : Across)
					{
						Points.Add({ At(P.A, X.X, Z), N + P.A.Right * X.Y + (R == 0 && bBevel ? Up : FVector(0.0, 0.0, 0.0)), P.A.Dist, float(High - Z) });
					}
				}
				Patch(Steps, Layout, Points, Across.Num(), N, P.A.Right, true);
				continue;
			}

			// A tread's front edge is where a riser drops from it: at its start going up, at its end going down.
			const FPiece* Before = K > 0 && Pieces[K - 1].bRiser ? &Pieces[K - 1] : nullptr;
			const FPiece* After = K + 1 < Pieces.Num() && Pieces[K + 1].bRiser ? &Pieces[K + 1] : nullptr;
			const bool bNoseA = bBevel && Before && Before->Z2 > Before->Z;
			const bool bNoseB = bBevel && After && After->Z2 < After->Z;
			const double Lower = bNoseA ? Before->Z : bNoseB ? After->Z2 : P.Z;
			const double Length = P.B.Dist - P.A.Dist;
			const double T = FMath::Min(double(BevelWidth) / Length, 0.4);
			// Places along, with the end they round towards.
			struct FStop
			{
				FRMFrame F;
				FVector Nose;
			};
			const FVector None(0.0, 0.0, 0.0);
			TArray<FStop> Stops;
			Stops.Add({ P.A, bNoseA ? Ahead(P.A) * -1.0 : None });
			if (bNoseA)
			{
				Stops.Add({ Between(P.A, P.B, T), None });
			}
			if (bNoseB)
			{
				Stops.Add({ Between(P.A, P.B, 1.0 - T), None });
			}
			Stops.Add({ P.B, bNoseB ? Ahead(P.B) : None });

			TArray<FPoint> Points;
			for (const FStop& S : Stops)
			{
				for (const FVector2D& X : Across)
				{
					Points.Add({ At(S.F, X.X, P.Z), Up + S.F.Right * X.Y + S.Nose, S.F.Dist, 0.f });
				}
			}
			Patch(Steps, Layout, Points, Across.Num(), Up, P.A.Fwd, true);

			for (int32 Side = 0; Side < 2; ++Side)
			{
				const double Sign = Side == 0 ? -1.0 : 1.0;
				const TArray<bool>* Covered = Side == 0 ? CoveredLeft : CoveredRight;
				const bool bCovered = Covered && P.Stretch < Covered->Num() && (*Covered)[P.Stretch];
				const double EndA = bCovered ? HeightAt(Line, P.A.Dist) : Under(P.A, Height);
				const double EndB = bCovered ? HeightAt(Line, P.B.Dist) : Under(P.B, Height);
				auto Bottom = [&](const FRMFrame& F)
				{
					return FMath::Min(P.Z, EndA + (EndB - EndA) * (F.Dist - P.A.Dist) / Length);
				};
				// Rows down: the top edge, below its rounding, the lower step's height (the front edge's rounding ends there), the bottom.
				auto Rows = [&](const TArray<double>& Heights, bool bTopRound, bool bNose)
				{
					TArray<FPoint> Q;
					for (int32 R = 0; R < Heights.Num(); ++R)
					{
						for (const FStop& S : Stops)
						{
							const double Z = FMath::Max(Heights[R], Bottom(S.F));
							Q.Add({ At(S.F, Half * Sign, Z), S.F.Right * Sign + (R == 0 && bTopRound ? Up : None) + (bNose ? S.Nose : None), S.F.Dist, float(P.Z - Z) });
						}
					}
					Patch(Body, Layout, Q, Stops.Num(), P.A.Right * Sign, P.A.Fwd, false);
				};
				const double Deep = P.Z - 100000.0; // held at the bottom
				if (!bBevel)
				{
					Rows({ P.Z, Deep }, false, false);
				}
				else if (bNoseA || bNoseB)
				{
					Rows({ P.Z, P.Z - BevelWidth, Lower }, true, true);
					Rows({ Lower, Deep }, false, false);
				}
				else
				{
					Rows({ P.Z, P.Z - BevelWidth, Deep }, true, false);
				}
			}
			const double UA = Under(P.A, Height), UB = Under(P.B, Height);
			Patch(Body, Layout, { { At(P.A, -Half, UA), P.A.Up * -1.0, P.A.Dist, 0.f }, { At(P.A, Half, UA), P.A.Up * -1.0, P.A.Dist, Width },
				{ At(P.B, -Half, UB), P.B.Up * -1.0, P.B.Dist, 0.f }, { At(P.B, Half, UB), P.B.Up * -1.0, P.B.Dist, Width } }, 2, Up * -1.0, P.A.Fwd, true);
		}
		for (int32 End = 0; End < 2; ++End)
		{
			if (!(End == 0 ? bStartCap : bEndCap))
			{
				continue;
			}
			const FRMFrame& F = End == 0 ? Frames[0] : Frames[Frames.Num() - 1];
			const FVector N = Ahead(F) * (End == 0 ? -1.0 : 1.0);
			const double Z = F.Pos.Z, U = Under(F, Height);
			Patch(Body, Layout, { { At(F, -Half, Z), N, F.Dist, 0.f }, { At(F, Half, Z), N, F.Dist, 0.f }, { At(F, -Half, U), N, F.Dist, float(Z - U) },
				{ At(F, Half, U), N, F.Dist, float(Z - U) } }, 2, N, F.Right, true);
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
		const double Half = Width * 0.5;
		auto Add = [&](const FRMFrame& F, double Z)
		{
			OutLeft.Add(At(F, -Half, Z));
			OutRight.Add(At(F, Half, Z));
		};
		TArray<FPiece> Pieces;
		Walk(Frames, Pieces);
		Add(Frames[0], Frames[0].Pos.Z);
		for (const FPiece& P : Pieces)
		{
			if (P.bRiser)
			{
				Add(P.A, FMath::Max(P.Z, P.Z2));
			}
		}
		Add(Frames[Frames.Num() - 1], Frames[Frames.Num() - 1].Pos.Z);
	}
}
