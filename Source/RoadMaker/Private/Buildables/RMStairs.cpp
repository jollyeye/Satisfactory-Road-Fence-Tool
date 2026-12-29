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

	// ---------------------------------------------------------------------------------------------
	// Steps cut out of a surface
	// ---------------------------------------------------------------------------------------------

	void TreadHeights(const TArray<FRMFrame>& Frames, TArray<float>& Out)
	{
		Out.Reset();
		TArray<FPiece> Pieces;
		Walk(Frames, Pieces);
		for (const FPiece& P : Pieces)
		{
			for (const double Z : { P.Z, P.Z2 })
			{
				int32 I = 0;
				while (I < Out.Num() && Out[I] < Z - 1.0)
				{
					++I;
				}
				if (I == Out.Num() || Out[I] > Z + 1.0)
				{
					Out.Insert(float(Z), I);
				}
			}
		}
	}

	/** The heights of the treads, ascending; a riser stands where the surface is halfway between two. */
	struct FLevels
	{
		TArray<double> Treads;
		int32 Count = 0; // risers
		double Tread(int32 K) const { return Treads[K]; }
		double Riser(int32 K) const { return (Treads[K - 1] + Treads[K]) * 0.5; } // up to level K
		double Step(int32 K) const { return Treads[K] - Treads[K - 1]; }
		int32 LevelOf(double Z) const
		{
			int32 K = 0;
			while (K < Count && Z >= Riser(K + 1))
			{
				++K;
			}
			return K;
		}
	};

	/** Adds the treads from the last one up to Z, about StepHeight apart (at least one). */
	static void ClimbTo(TArray<double>& Treads, double Z)
	{
		const double From = Treads[Treads.Num() - 1];
		const int32 Num = FMath::Max(1, int32((Z - From) / StepHeight + 0.5));
		for (int32 I = 1; I <= Num; ++I)
		{
			Treads.Add(From + (Z - From) * I / Num);
		}
	}

	static FLevels LevelsOf(const TArray<FVector>& Points, const TArray<float>* Fixed)
	{
		FLevels L;
		double Low = 0.0, High = 0.0;
		for (int32 I = 0; I < Points.Num(); ++I)
		{
			Low = I == 0 ? double(Points[I].Z) : FMath::Min(Low, double(Points[I].Z));
			High = I == 0 ? double(Points[I].Z) : FMath::Max(High, double(Points[I].Z));
		}
		// The given treads this surface reaches.
		int32 First = 0, Last = Fixed ? Fixed->Num() - 1 : -1;
		while (First < Last && ((*Fixed)[First] + (*Fixed)[First + 1]) * 0.5 <= Low)
		{
			++First;
		}
		while (Last > First && ((*Fixed)[Last - 1] + (*Fixed)[Last]) * 0.5 >= High)
		{
			--Last;
		}
		constexpr double Same = 5.0; // closer than this: no step of its own
		if (Last < First || (*Fixed)[First] > High || (*Fixed)[Last] < Low)
		{
			L.Treads.Add(Low);
			if (High - Low >= StepHeight * 0.5)
			{
				ClimbTo(L.Treads, High);
			}
		}
		else
		{
			// Further down than the given ones (not when some were left out there: then it ends beside them).
			if (First == 0 && (*Fixed)[0] - Low > Same)
			{
				L.Treads.Add(Low);
				ClimbTo(L.Treads, (*Fixed)[0]);
			}
			else
			{
				L.Treads.Add((*Fixed)[First]);
			}
			for (int32 I = First + 1; I <= Last; ++I)
			{
				ClimbTo(L.Treads, (*Fixed)[I]);
			}
			if (Last == Fixed->Num() - 1 && High - (*Fixed)[Last] > Same)
			{
				ClimbTo(L.Treads, High);
			}
		}
		L.Count = L.Treads.Num() - 1;
		return L;
	}

	int32 CountSurfaceSteps(const TArray<FVector>& Points, const TArray<float>* Fixed)
	{
		return LevelsOf(Points, Fixed).Count;
	}

	bool LoftSurface(const TArray<FVector>& Ring, int32 Split, TArray<FVector>& OutPoints, TArray<int32>& OutTris)
	{
		OutPoints.Reset();
		OutTris.Reset();
		const int32 N = Ring.Num();
		if (Split < 2 || N != Split * 2)
		{
			return false;
		}
		double Across = 0.0;
		for (int32 I = 0; I < Split; ++I)
		{
			Across += (Ring[N - 1 - I] - Ring[I]).Size() / Split;
		}
		const int32 Rows = FMath::Clamp(int32(Across / 250.0 + 0.5), 1, 40);
		for (int32 R = 0; R <= Rows; ++R)
		{
			const double T = double(R) / Rows;
			for (int32 I = 0; I < Split; ++I)
			{
				OutPoints.Add(Ring[I] + (Ring[N - 1 - I] - Ring[I]) * T);
			}
		}
		for (int32 R = 0; R < Rows; ++R)
		{
			for (int32 I = 0; I + 1 < Split; ++I)
			{
				const int32 A = R * Split + I;
				for (const int32 V : { A, A + 1, A + Split + 1, A, A + Split + 1, A + Split })
				{
					OutTris.Add(V);
				}
			}
		}
		return true;
	}

	/** A corner of a cut-out piece: its place on the surface and the way down there (level, smoothed over the surface). */
	struct FCorner
	{
		FVector P;
		FVector Down;
	};

	static FCorner Mix(const FCorner& A, const FCorner& B, double T)
	{
		return { A.P + (B.P - A.P) * T, A.Down + (B.Down - A.Down) * T };
	}

	/** The part of a convex piece above (or below) a height. */
	static TArray<FCorner> Cut(const TArray<FCorner>& In, double Z, bool bAbove)
	{
		TArray<FCorner> Out;
		for (int32 I = 0; I < In.Num(); ++I)
		{
			const FCorner& A = In[I];
			const FCorner& B = In[(I + 1) % In.Num()];
			const double DA = bAbove ? A.P.Z - Z : Z - A.P.Z, DB = bAbove ? B.P.Z - Z : Z - B.P.Z;
			if (DA >= 0.0)
			{
				Out.Add(A);
			}
			if ((DA > 0.0 && DB < 0.0) || (DA < 0.0 && DB > 0.0))
			{
				Out.Add(Mix(A, B, DA / (DA - DB)));
			}
		}
		return Out;
	}

	/** Which way is down at every point: the surrounding triangles' slopes, averaged. */
	static void WaysDown(const TArray<FVector>& Points, const TArray<int32>& Tris, TArray<FVector>& Out)
	{
		Out.Reset();
		for (int32 I = 0; I < Points.Num(); ++I)
		{
			Out.Add(FVector(0.0, 0.0, 0.0));
		}
		for (int32 T = 0; T + 2 < Tris.Num(); T += 3)
		{
			FVector N = FVector::CrossProduct(Points[Tris[T + 1]] - Points[Tris[T]], Points[Tris[T + 2]] - Points[Tris[T]]);
			if (N.Z < 0.0)
			{
				N = -N;
			}
			for (int32 E = 0; E < 3; ++E)
			{
				FVector& D = Out[Tris[T + E]];
				D = D + FVector(N.X, N.Y, 0.0); // an upward normal leans downhill
			}
		}
		for (FVector& D : Out)
		{
			D = D.GetSafeNormal();
		}
	}

	/** The two places where a triangle's edges cross a height (a corner exactly on it counts as above); false if none. */
	static bool CrossLine(const FCorner C[3], double Z, FCorner& OutA, FCorner& OutB)
	{
		int32 Found = 0;
		for (int32 E = 0; E < 3; ++E)
		{
			// Always from the same corner, so both triangles at an edge find the same place.
			const FCorner& A = C[E];
			const FCorner& B = C[(E + 1) % 3];
			if ((A.P.Z >= Z) == (B.P.Z >= Z))
			{
				continue;
			}
			const bool bUp = A.P.Z < Z;
			const FCorner& L = bUp ? A : B;
			const FCorner& H = bUp ? B : A;
			const FCorner X = Mix(L, H, (Z - L.P.Z) / (H.P.Z - L.P.Z));
			(Found == 0 ? OutA : OutB) = X;
			++Found;
		}
		return Found == 2;
	}

	void SurfaceStepEdges(const TArray<FVector>& Points, const TArray<int32>& Tris, TArray<FVector>& OutPairs, const TArray<float>* Fixed)
	{
		OutPairs.Reset();
		const FLevels L = LevelsOf(Points, Fixed);
		const FVector None(0.0, 0.0, 0.0);
		for (int32 T = 0; T + 2 < Tris.Num(); T += 3)
		{
			const FCorner C[3] = { { Points[Tris[T]], None }, { Points[Tris[T + 1]], None }, { Points[Tris[T + 2]], None } };
			const double Low = FMath::Min(C[0].P.Z, FMath::Min(C[1].P.Z, C[2].P.Z)), High = FMath::Max(C[0].P.Z, FMath::Max(C[1].P.Z, C[2].P.Z));
			for (int32 K = L.LevelOf(Low); K <= L.LevelOf(High); ++K)
			{
				FCorner A, B;
				if (K > 0 && CrossLine(C, L.Riser(K), A, B) && (A.P - B.P).SizeSquared() > 1.0)
				{
					OutPairs.Add(FVector(A.P.X, A.P.Y, L.Tread(K)));
					OutPairs.Add(FVector(B.P.X, B.P.Y, L.Tread(K)));
				}
			}
		}
	}

	void BuildOnSurface(const TArray<FVector>& Points, const TArray<int32>& Tris, const TArray<FVector>& Ring, float Height, bool bBevel,
		FRMMesh& Steps, FRMMesh& Body, const TArray<float>* Fixed)
	{
		if (Points.Num() < 3 || Ring.Num() < 3)
		{
			return;
		}
		const FLevels L = LevelsOf(Points, Fixed);
		const FVector Up(0.0, 0.0, 1.0), None(0.0, 0.0, 0.0), Along(1.0, 0.0, 0.0);
		double Perimeter = 0.0, Area = 0.0;
		for (int32 I = 0; I < Ring.Num(); ++I)
		{
			const FVector& A = Ring[I];
			const FVector& B = Ring[(I + 1) % Ring.Num()];
			Perimeter += (B - A).Size();
			Area += A.X * B.Y - B.X * A.Y;
		}
		const RMGeometry::FRMSideUV Layout = RMGeometry::MakeSideUV(false, float(Perimeter));
		RMGeometry::PadSideUV(Steps);
		RMGeometry::PadSideUV(Body);
		const int32 BodyFirst = Body.Vertices.Num(), BodyTri = Body.Triangles.Num();
		auto AddVertex = [&Layout, &Along](FRMMesh& M, const FVector& P, const FVector& N)
		{
			RMGeometry::AddSideUV(M, Layout, 0.f, 0.f, true); // plain concrete, laid out by the material in the world
			return M.AddVertex(P, N.GetSafeNormal(), FVector2D(P.X / 400.0, P.Y / 400.0), Along);
		};
		TArray<FVector> Down;
		WaysDown(Points, Tris, Down);

		for (int32 T = 0; T + 2 < Tris.Num(); T += 3)
		{
			const FCorner C[3] = { { Points[Tris[T]], Down[Tris[T]] }, { Points[Tris[T + 1]], Down[Tris[T + 1]] }, { Points[Tris[T + 2]], Down[Tris[T + 2]] } };
			FVector N = FVector::CrossProduct(C[1].P - C[0].P, C[2].P - C[0].P);
			if (N.Z < 0.0)
			{
				N = -N;
			}
			if (N.Z < 1.0)
			{
				continue; // no area seen from above
			}
			const FVector Fall = FVector(N.X, N.Y, 0.0).GetSafeNormal();
			const double Slope = FVector(N.X, N.Y, 0.0).Size() / N.Z;
			const double Low = FMath::Min(C[0].P.Z, FMath::Min(C[1].P.Z, C[2].P.Z)), High = FMath::Max(C[0].P.Z, FMath::Max(C[1].P.Z, C[2].P.Z));
			// The underside: the surface itself, moved down.
			{
				int32 V[3];
				for (int32 E = 0; E < 3; ++E)
				{
					V[E] = AddVertex(Body, C[E].P - Up * Height, Up * -1.0);
				}
				Body.AddTriangle(V[0], V[1], V[2], Up * -1.0);
			}
			const TArray<FCorner> Whole = { C[0], C[1], C[2] };
			for (int32 K = L.LevelOf(Low); K <= L.LevelOf(High); ++K)
			{
				TArray<FCorner> Band = Whole;
				if (K > 0)
				{
					Band = Cut(Band, L.Riser(K), true);
				}
				if (K < L.Count)
				{
					Band = Cut(Band, L.Riser(K + 1), false);
				}
				// The tread, level; its front strip is lit as rounded.
				const double Strip = bBevel && K > 0 ? FMath::Min(BevelWidth * Slope, L.Step(K) * 0.4) : 0.0;
				auto Tread = [&](const TArray<FCorner>& Piece)
				{
					if (Piece.Num() < 3)
					{
						return;
					}
					const int32 First = Steps.Vertices.Num();
					for (const FCorner& Q : Piece)
					{
						const double Round = Strip > 1e-3 ? FMath::Clamp(1.0 - (Q.P.Z - L.Riser(K)) / Strip, 0.0, 1.0) : 0.0;
						AddVertex(Steps, FVector(Q.P.X, Q.P.Y, L.Tread(K)), Up + Q.Down * Round);
					}
					for (int32 I = 1; I + 1 < Piece.Num(); ++I)
					{
						const FVector A = Steps.Vertices[First + I] - Steps.Vertices[First], B = Steps.Vertices[First + I + 1] - Steps.Vertices[First];
						if (FVector::CrossProduct(A, B).SizeSquared() > 0.01)
						{
							Steps.AddTriangle(First, First + I, First + I + 1, Up);
						}
					}
				};
				if (Strip > 1e-3)
				{
					Tread(Cut(Band, L.Riser(K) + Strip, false));
					Tread(Cut(Band, L.Riser(K) + Strip, true));
				}
				else
				{
					Tread(Band);
				}
				// The riser in front of it.
				FCorner A, B;
				if (K == 0 || !CrossLine(C, L.Riser(K), A, B) || (A.P - B.P).SizeSquared() < 0.01)
				{
					continue;
				}
				const FVector NA = A.Down.SizeSquared() > 0.01 ? A.Down.GetSafeNormal() : Fall, NB = B.Down.SizeSquared() > 0.01 ? B.Down.GetSafeNormal() : Fall;
				const double Heights[3] = { L.Tread(K), L.Tread(K) - (bBevel ? FMath::Min(double(BevelWidth), L.Step(K) * 0.5) : L.Step(K) * 0.5), L.Tread(K - 1) };
				int32 V[6];
				for (int32 R = 0; R < 3; ++R)
				{
					const FVector Round = R == 0 && bBevel ? Up : None;
					V[R * 2] = AddVertex(Steps, FVector(A.P.X, A.P.Y, Heights[R]), NA + Round);
					V[R * 2 + 1] = AddVertex(Steps, FVector(B.P.X, B.P.Y, Heights[R]), NB + Round);
				}
				for (int32 R = 0; R < 2; ++R)
				{
					Steps.AddTriangle(V[R * 2], V[R * 2 + 1], V[R * 2 + 3], Fall);
					Steps.AddTriangle(V[R * 2], V[R * 2 + 3], V[R * 2 + 2], Fall);
				}
			}
		}

		// Sides round the outline: from each step down to the underside.
		double Around = 0.0;
		for (int32 I = 0; I < Ring.Num(); ++I)
		{
			const FVector& A = Ring[I];
			const FVector& B = Ring[(I + 1) % Ring.Num()];
			const double Length = (B - A).Size();
			const FVector Out = (FVector(B.Y - A.Y, A.X - B.X, 0.0) * (Area >= 0.0 ? 1.0 : -1.0)).GetSafeNormal();
			if (Length < 0.5 || Out.SizeSquared() < 0.5)
			{
				Around += Length;
				continue;
			}
			const FVector Way = (B - A) * (1.0 / Length);
			const int32 First = L.LevelOf(A.Z), Last = L.LevelOf(B.Z);
			const int32 Dir = Last >= First ? 1 : -1;
			double From = 0.0;
			for (int32 K = First; ; K += Dir)
			{
				const double To = K == Last ? 1.0 : FMath::Clamp((L.Riser(Dir > 0 ? K + 1 : K) - A.Z) / (B.Z - A.Z), From, 1.0);
				if ((To - From) * Length > 0.05)
				{
					const FVector P = A + (B - A) * From, Q = A + (B - A) * To;
					const float UP = float(Around + From * Length), UQ = float(Around + To * Length);
					TArray<FPoint> Wall;
					for (int32 R = 0; R < 3; ++R)
					{
						if (R == 1 && !bBevel)
						{
							continue;
						}
						for (int32 E = 0; E < 2; ++E)
						{
							const FVector& X = E == 0 ? P : Q;
							const double Bottom = X.Z - Height;
							const double Z = R == 2 ? Bottom : FMath::Max(L.Tread(K) - (R == 1 ? double(BevelWidth) : 0.0), Bottom);
							Wall.Add({ FVector(X.X, X.Y, Z), Out + (R == 0 && bBevel ? Up : None), E == 0 ? UP : UQ, float(L.Tread(K) - Z) });
						}
					}
					Patch(Body, Layout, Wall, 2, Out, Way, false);
				}
				From = FMath::Max(From, To);
				if (K == Last)
				{
					break;
				}
			}
			Around += Length;
		}
		RMGeometry::WrapSideUV(Body, Layout, BodyFirst, BodyTri);
	}
}
