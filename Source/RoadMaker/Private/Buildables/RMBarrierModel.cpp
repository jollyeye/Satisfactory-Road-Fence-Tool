#include "Buildables/RMBarrierModel.h"

namespace RMBarrierModel
{
	enum ECaps : uint8 { CapNone = 0, CapStart = 1, CapEnd = 2, CapBoth = 3 };

	/** Makes an outline run counter-clockwise. */
	static void Orient(TArray<FVector2D>& Poly)
	{
		const int32 Num = Poly.Num();
		double Area = 0.0;
		for (int32 I = 0; I < Num; ++I)
		{
			const FVector2D& A = Poly[I];
			const FVector2D& B = Poly[(I + 1) % Num];
			Area += A.X * B.Y - B.X * A.Y;
		}
		if (Area < 0.0)
		{
			for (int32 I = 0; I < Num / 2; ++I)
			{
				const FVector2D T = Poly[I];
				Poly[I] = Poly[Num - 1 - I];
				Poly[Num - 1 - I] = T;
			}
		}
	}

	/** Outline with every corner rounded over Corner cm in Seg steps: points and outward normals, counter-clockwise. */
	static void RoundOutline(TArray<FVector2D> Poly, float Corner, int32 Seg, TArray<FVector2D>& P, TArray<FVector2D>& N)
	{
		Orient(Poly);
		const int32 Num = Poly.Num();
		for (int32 I = 0; I < Num; ++I)
		{
			const FVector2D B = Poly[I];
			FVector2D D0 = B - Poly[(I + Num - 1) % Num];
			FVector2D D1 = Poly[(I + 1) % Num] - B;
			const double L0 = D0.Size(), L1 = D1.Size();
			D0 = D0 / L0;
			D1 = D1 / L1;
			const double Bend = FMath::Atan2(D0.X * D1.Y - D0.Y * D1.X, D0.X * D1.X + D0.Y * D1.Y);
			const double Tan = FMath::Max(FMath::Abs(FMath::Tan(Bend * 0.5)), 1e-6);
			const double Cut = FMath::Min(double(Corner) * Tan, 0.49 * FMath::Min(L0, L1));
			const double R = Cut / Tan;
			const double Side = Bend >= 0.0 ? 1.0 : -1.0; // an inside corner curves the other way
			const FVector2D N0(D0.Y, -D0.X);
			const FVector2D Centre = B - D0 * Cut - N0 * (R * Side);
			for (int32 K = 0; K <= Seg; ++K)
			{
				const double A = Bend * K / Seg;
				const FVector2D M(N0.X * FMath::Cos(A) - N0.Y * FMath::Sin(A), N0.X * FMath::Sin(A) + N0.Y * FMath::Cos(A));
				P.Add(Centre + M * (R * Side));
				N.Add(M);
			}
		}
	}

	/** Ear clipping of a small counter-clockwise polygon (concave ones too). */
	static void ClipEars(const TArray<FVector2D>& P, TArray<int32>& Tris)
	{
		TArray<int32> Left;
		for (int32 I = 0; I < P.Num(); ++I)
		{
			Left.Add(I);
		}
		auto Cross = [&P](int32 A, int32 B, int32 C)
		{
			return (P[B].X - P[A].X) * (P[C].Y - P[A].Y) - (P[B].Y - P[A].Y) * (P[C].X - P[A].X);
		};
		bool bFound = true;
		while (Left.Num() > 2 && bFound)
		{
			bFound = false;
			for (int32 I = 0; I < Left.Num() && !bFound; ++I)
			{
				const int32 A = Left[(I + Left.Num() - 1) % Left.Num()], B = Left[I], C = Left[(I + 1) % Left.Num()];
				const double Area = Cross(A, B, C);
				bool bEar = Area > -1e-9;
				if (Area > 1e-9)
				{
					for (const int32 Q : Left)
					{
						if (Q != A && Q != B && Q != C && Cross(A, B, Q) > 1e-9 && Cross(B, C, Q) > 1e-9 && Cross(C, A, Q) > 1e-9)
						{
							bEar = false;
							break;
						}
					}
				}
				if (bEar)
				{
					if (Area > 1e-9)
					{
						Tris.Add(A);
						Tris.Add(B);
						Tris.Add(C);
					}
					Left.RemoveAt(I);
					bFound = true;
				}
			}
		}
	}

	static FVector2D UVFor(float Kind, const FVector& P)
	{
		return Kind >= 0.f ? FVector2D(Kind, 0.0) : FVector2D((P.X + P.Y) * 0.01, P.Z * 0.01);
	}

	// The outlines: the foot from above, the others from the side (towards the arm, up).
	static TArray<FVector2D> FootOutline() { return { FVector2D(-31.f, -20.f), FVector2D(-22.f, -31.5f), FVector2D(22.f, -31.5f), FVector2D(31.f, -20.f),
		FVector2D(31.f, 20.f), FVector2D(22.f, 31.5f), FVector2D(-22.f, 31.5f), FVector2D(-31.f, 20.f) }; }
	static TArray<FVector2D> CoreOutline() { return { FVector2D(-21.f, 8.f), FVector2D(16.f, 8.f), FVector2D(17.f, 50.f), FVector2D(25.5f, 72.f),
		FVector2D(25.5f, 103.f), FVector2D(12.f, 117.5f), FVector2D(-6.f, 117.5f), FVector2D(-11.f, 88.f), FVector2D(-19.f, 40.f) }; }
	static TArray<FVector2D> ShellOutline() { return { FVector2D(-27.f, 11.f), FVector2D(9.f, 11.f), FVector2D(13.f, 17.f), FVector2D(16.5f, 48.f),
		FVector2D(28.5f, 72.f), FVector2D(28.5f, 106.f), FVector2D(14.f, 121.5f), FVector2D(-9.5f, 121.5f), FVector2D(-14.5f, 112.f),
		FVector2D(-19.f, 66.f), FVector2D(-27.f, 34.f) }; }
	static TArray<FVector2D> VentOutline() { return { FVector2D(-21.5f, 18.5f), FVector2D(4.6f, 18.5f), FVector2D(10.4f, 50.5f), FVector2D(15.f, 62.5f),
		FVector2D(-15.f, 62.5f), FVector2D(-21.5f, 36.f) }; }

	/** One row of an extruded or turned shape. */
	struct FRow
	{
		float Inset;  // cm in from the outline
		float Height; // cm along the axis
		float Side;   // normal: this much outwards ...
		float Cap;    // ... and this much along the axis
	};

	/** Rows of vertices along an outline in the plane (U, V) at O, joined into strips; W is the axis. */
	static int32 AddRows(FRMMesh& M, const TArray<FVector2D>& P, const TArray<FVector2D>& N, const TArray<FRow>& Rows,
		const FVector& O, const FVector& U, const FVector& V, const FVector& W, float Kind)
	{
		const int32 First = M.Vertices.Num();
		const int32 Num = P.Num();
		for (const FRow& R : Rows)
		{
			for (int32 I = 0; I < Num; ++I)
			{
				const FVector2D Q = P[I] - N[I] * R.Inset;
				const FVector Out = U * N[I].X + V * N[I].Y;
				const FVector Pos = O + U * Q.X + V * Q.Y + W * R.Height;
				M.AddVertex(Pos, (Out * R.Side + W * R.Cap).GetSafeNormal(), UVFor(Kind, Pos), U * -N[I].Y + V * N[I].X);
			}
		}
		for (int32 R = 0; R + 1 < Rows.Num(); ++R)
		{
			for (int32 I = 0; I < Num; ++I)
			{
				const int32 J = (I + 1) % Num;
				const int32 A = First + R * Num + I, B = First + R * Num + J, C = A + Num, D = B + Num;
				if ((M.Vertices[A] - M.Vertices[B]).SizeSquared() < 1e-6 && (M.Vertices[C] - M.Vertices[D]).SizeSquared() < 1e-6)
				{
					continue;
				}
				const FVector Facing = M.Normals[A] + M.Normals[B] + M.Normals[C] + M.Normals[D];
				M.AddTriangle(A, B, D, Facing);
				M.AddTriangle(A, D, C, Facing);
			}
		}
		return First;
	}

	/**
	 * A polygon in the plane (U, V) at O, Height along W: corners rounded over Corner, the edges to the caps cut over
	 * Bevel and lit as rounded. Missing caps are open (hidden inside something else).
	 */
	static void Extrude(FRMMesh& M, const TArray<FVector2D>& Poly, const FVector& O, const FVector& U, const FVector& V, const FVector& W,
		float Height, float Bevel, float Corner, int32 Seg, uint8 Caps, float Kind)
	{
		TArray<FVector2D> P, N;
		RoundOutline(Poly, FMath::Max(Corner, Bevel * 1.05f), Seg, P, N);
		TArray<FRow> Rows;
		if (Caps & CapStart)
		{
			Rows.Add({ Bevel, 0.f, 0.f, -1.f });
			Rows.Add({ 0.f, Bevel, 1.f, 0.f });
		}
		else
		{
			Rows.Add({ 0.f, 0.f, 1.f, 0.f });
		}
		if (Caps & CapEnd)
		{
			Rows.Add({ 0.f, Height - Bevel, 1.f, 0.f });
			Rows.Add({ Bevel, Height, 0.f, 1.f });
		}
		else
		{
			Rows.Add({ 0.f, Height, 1.f, 0.f });
		}
		const int32 First = AddRows(M, P, N, Rows, O, U, V, W, Kind);
		TArray<FVector2D> Inner;
		for (int32 I = 0; I < P.Num(); ++I)
		{
			Inner.Add(P[I] - N[I] * Bevel);
		}
		TArray<int32> Tris;
		ClipEars(Inner, Tris);
		for (int32 T = 0; T + 2 < Tris.Num(); T += 3)
		{
			// The caps use the outermost rows' vertices (their normals are the cap's).
			if (Caps & CapStart)
			{
				M.AddTriangle(First + Tris[T], First + Tris[T + 1], First + Tris[T + 2], -W);
			}
			if (Caps & CapEnd)
			{
				const int32 Row = First + (Rows.Num() - 1) * P.Num();
				M.AddTriangle(Row + Tris[T], Row + Tris[T + 1], Row + Tris[T + 2], W);
			}
		}
	}

	static TArray<FVector2D> Rect(float A, float B, float C, float D)
	{
		return { FVector2D(A, B), FVector2D(C, B), FVector2D(C, D), FVector2D(A, D) };
	}

	/** A profile (radius, cm along W) turned round W, each stretch with its own hard edges. */
	static void Turn(FRMMesh& M, const TArray<FVector2D>& Profile, const FVector& O, const FVector& U, const FVector& V, const FVector& W,
		int32 Around, float Kind)
	{
		for (int32 I = 0; I + 1 < Profile.Num(); ++I)
		{
			const FVector2D D = (Profile[I + 1] - Profile[I]).GetSafeNormal();
			const FVector2D N(D.Y, -D.X); // (outwards, along W)
			const int32 First = M.Vertices.Num();
			for (int32 K = 0; K < Around; ++K)
			{
				const double A = 2.0 * PI * K / Around;
				const FVector Out = U * FMath::Cos(A) + V * FMath::Sin(A);
				for (int32 E = 0; E < 2; ++E)
				{
					const FVector Pos = O + Out * Profile[I + E].X + W * Profile[I + E].Y;
					M.AddVertex(Pos, Out * N.X + W * N.Y, UVFor(Kind, Pos), V * FMath::Cos(A) - U * FMath::Sin(A));
				}
			}
			for (int32 K = 0; K < Around; ++K)
			{
				const int32 A = First + K * 2, B = First + ((K + 1) % Around) * 2;
				const FVector Facing = M.Normals[A] + M.Normals[B];
				M.AddTriangle(A, B, B + 1, Facing);
				M.AddTriangle(A, B + 1, A + 1, Facing);
			}
		}
	}

	/** The lens glass: a shallow dome; UV1 = cm from its middle (along the wall, up), for the glow behind the glass. */
	static void AddLens(FRMMesh& Trim, float Side, float Base, int32 Around, int32 Rings)
	{
		const FVector Out(Side, 0.f, 0.f), Along(0.f, Side, 0.f), Up = FVector::UpVector; // Along: Out turned 90 degrees about up
		const FVector Centre(Side * (Base + LensRise - LensSphere), LensY, LensZ);
		const double Edge = FMath::Asin(LensRadius / LensSphere);
		Trim.MarkUV1.SetNumZeroed(Trim.Vertices.Num());
		auto Add = [&](double Tilt, double A)
		{
			const FVector N = Out * FMath::Cos(Tilt) + (Along * FMath::Cos(A) + Up * FMath::Sin(A)) * FMath::Sin(Tilt);
			Trim.MarkUV1.Add(FVector2D(FMath::Cos(A), FMath::Sin(A)) * (FMath::Sin(Tilt) * LensSphere));
			return Trim.AddVertex(Centre + N * LensSphere, N, FVector2D(TrimLens, 0.0), Along);
		};
		const int32 Middle = Add(0.0, 0.0);
		for (int32 R = 1; R <= Rings; ++R)
		{
			for (int32 K = 0; K < Around; ++K)
			{
				Add(Edge * R / Rings, 2.0 * PI * K / Around);
			}
		}
		for (int32 K = 0; K < Around; ++K)
		{
			const int32 Next = (K + 1) % Around;
			Trim.AddTriangle(Middle, Middle + 1 + K, Middle + 1 + Next, Out);
			for (int32 R = 1; R < Rings; ++R)
			{
				const int32 A = Middle + 1 + (R - 1) * Around, B = A + Around;
				Trim.AddTriangle(A + K, B + K, B + Next, Out);
				Trim.AddTriangle(A + K, B + Next, A + Next, Out);
			}
		}
	}

	/** The vent on a shell's face (at Face cm from the middle): raised frame, black behind, tilted slats cut to the opening. */
	static void AddVent(FRMMesh& Trim, float Side, float Face, bool bFar)
	{
		const FVector Out(Side, 0.f, 0.f), Y = FVector::RightVector, Z = FVector::UpVector;
		const FVector O = Out * Face;
		const TArray<FVector2D> Poly = VentOutline();
		constexpr float Rim = 2.f;
		if (bFar)
		{
			Extrude(Trim, Poly, O, Y, Z, Out, 1.8f, 0.4f, 2.f, 1, CapEnd, TrimDark);
			// The slats as flat strips, so the vent doesn't change much where the versions switch.
			for (int32 K = 0; K < 5; ++K)
			{
				const float H = 22.5f + K * 7.8f;
				const float Left = H < 36.f ? -19.f : -19.f + (H - 36.f) * 0.245f;
				const float Right = 3.f + (H - 18.5f) * 0.181f;
				const FVector2D UV(TrimMetal, 0.0);
				const FVector P = O + Out * 2.6f + Z * H;
				Trim.AddQuad(P + Y * Left, P + Y * Right, P + Y * Right + Z * 4.f, P + Y * Left + Z * 4.f, Out, UV, UV, UV, UV);
			}
			return;
		}
		constexpr float High = 2.4f;
		TArray<FVector2D> P, N;
		RoundOutline(Poly, 3.f, 2, P, N);
		AddRows(Trim, P, N, { { 0.f, 0.f, 1.f, 0.f }, { 0.f, High - 0.6f, 1.f, 0.f }, { 0.6f, High, 0.f, 1.f }, { Rim - 0.5f, High, 0.f, 1.f },
			{ Rim, High - 0.5f, -1.f, 0.f }, { Rim, 0.4f, -1.f, 0.f } }, O, Y, Z, Out, TrimDark);
		Extrude(Trim, Poly, O + Out * 0.1f, Y, Z, Out, 0.5f, 1.f, 3.f, 1, CapEnd, TrimBlack);
		// The opening's sides at a height.
		auto Span = [&Poly](float H, float& Left, float& Right)
		{
			Left = 1000.f;
			Right = -1000.f;
			for (int32 I = 0; I < Poly.Num(); ++I)
			{
				const FVector2D& A = Poly[I];
				const FVector2D& B = Poly[(I + 1) % Poly.Num()];
				if (FMath::Abs(B.Y - A.Y) < 0.01 || H < FMath::Min(A.Y, B.Y) || H > FMath::Max(A.Y, B.Y))
				{
					continue;
				}
				const float S = float(A.X + (B.X - A.X) * (H - A.Y) / (B.Y - A.Y));
				Left = FMath::Min(Left, S);
				Right = FMath::Max(Right, S);
			}
			Left += Rim - 0.2f;
			Right -= Rim - 0.2f;
		};
		constexpr int32 Slats = 9;
		constexpr float Low = 21.2f, Top = 60.6f, Step = (Top - Low) / Slats;
		for (int32 K = 0; K < Slats; ++K)
		{
			// Seen from the side (cm out, share of the step up): the sloped front, the lip, the underside.
			const FVector2D Shape[4] = { FVector2D(0.6f, 1.02f), FVector2D(1.95f, 0.62f), FVector2D(2.1f, 0.36f), FVector2D(0.6f, 0.76f) };
			for (int32 E = 0; E < 3; ++E)
			{
				const float H0 = FMath::Clamp(Low + (K + float(Shape[E].Y)) * Step, 20.6f, 60.4f);
				const float H1 = FMath::Clamp(Low + (K + float(Shape[E + 1].Y)) * Step, 20.6f, 60.4f);
				float L0, R0, L1, R1;
				Span(H0, L0, R0);
				Span(H1, L1, R1);
				const FVector A = O + Out * Shape[E].X, B = O + Out * Shape[E + 1].X;
				const FVector2D D(Shape[E + 1].X - Shape[E].X, H1 - H0);
				const FVector Normal = (Out * -D.Y + Z * D.X).GetSafeNormal();
				const FVector2D UV(TrimMetal, 0.0);
				Trim.AddQuad(A + Y * L0 + Z * H0, A + Y * R0 + Z * H0, B + Y * R1 + Z * H1, B + Y * L1 + Z * H1, Normal, UV, UV, UV, UV);
			}
		}
	}

	/** A plain prism for the low-poly version: flat sides, Height along W, only the end cap if asked. */
	static void Prism(FRMMesh& M, TArray<FVector2D> P, const FVector& O, const FVector& U, const FVector& V, const FVector& W, float Height,
		uint8 Caps, float Kind)
	{
		Orient(P);
		const FVector2D UV = UVFor(Kind, FVector::ZeroVector);
		auto At = [&](int32 I, float H) { return O + U * P[I].X + V * P[I].Y + W * H; };
		for (int32 I = 0; Height > 0.f && I < P.Num(); ++I)
		{
			const int32 J = (I + 1) % P.Num();
			const FVector2D D = (P[J] - P[I]).GetSafeNormal();
			M.AddQuad(At(I, 0.f), At(J, 0.f), At(J, Height), At(I, Height), U * D.Y - V * D.X, UV, UV, UV, UV);
		}
		TArray<int32> Tris;
		ClipEars(P, Tris);
		for (const uint8 Cap : { uint8(CapStart), uint8(CapEnd) })
		{
			if (!(Caps & Cap))
			{
				continue;
			}
			const FVector N = Cap == CapEnd ? W : -W;
			const int32 First = M.Vertices.Num();
			for (int32 I = 0; I < P.Num(); ++I)
			{
				M.AddVertex(At(I, Cap == CapEnd ? Height : 0.f), N, UV, U);
			}
			for (int32 T = 0; T + 2 < Tris.Num(); T += 3)
			{
				M.AddTriangle(First + Tris[T], First + Tris[T + 1], First + Tris[T + 2], N);
			}
		}
	}

	/** Far away: the same outlines as plain prisms, flat plates for the vent, ring and slot; no steel (two materials). */
	static void BuildLow(FRMMesh& Body, FRMMesh& Trim)
	{
		const FVector X = FVector::ForwardVector, Y = FVector::RightVector, Z = FVector::UpVector;
		Prism(Trim, FootOutline(), FVector::ZeroVector, X, Y, Z, 8.f, CapBoth, TrimMetal);
		Prism(Trim, CoreOutline(), X * -9.7f, Y, Z, X, 19.4f, CapBoth, TrimDark);
		// The two light lines as one of the same width, a little out from the core.
		TArray<FVector2D> P, N;
		RoundOutline(CoreOutline(), 0.5f, 1, P, N);
		AddRows(Trim, P, N, { { -1.f, 0.f, 1.f, 0.f }, { -1.f, 4.f, 1.f, 0.f } }, X * -2.f, Y, Z, X, TrimLight);
		constexpr int32 Around = 8;
		TArray<FVector2D> Ring;
		for (int32 K = 0; K < Around; ++K)
		{
			Ring.Add(FVector2D(LensY + 12.8 * FMath::Cos(2.0 * PI * K / Around), LensZ + 12.8 * FMath::Sin(2.0 * PI * K / Around)));
		}
		for (const float Side : { 1.f, -1.f })
		{
			const FVector Out = X * Side;
			Prism(Body, ShellOutline(), Out * 9.6f, Y, Z, Out, 9.f, CapBoth, 0.f);
			Prism(Trim, VentOutline(), Out * 20.f, Y, Z, Out, 0.f, CapEnd, TrimDark);
			Prism(Trim, Ring, Out * 20.f, Y, Z, Out, 0.f, CapEnd, TrimLight);
			AddLens(Trim, Side, 21.f, Around, 1);
		}
		Prism(Trim, Rect(72.f, -9.5f, 104.f, 9.5f), Y * 20.f, Z, X, Y, 9.f, CapEnd, TrimDark);
		Prism(Trim, Rect(78.6f, -6.1f, 97.4f, 6.1f), Y * 30.4f, Z, X, Y, 0.f, CapEnd, TrimLight);
		Prism(Trim, Rect(79.5f, -5.2f, 96.5f, 5.2f), Y * 31.6f, Z, X, Y, 0.f, CapEnd, TrimBlack);
		Trim.MarkUV1.SetNumZeroed(Trim.Vertices.Num());
	}

	void Build(FRMMesh& Steel, FRMMesh& Body, FRMMesh& Trim, EDetail Detail)
	{
		if (Detail == EDetail::Low)
		{
			BuildLow(Body, Trim);
			return;
		}
		const bool bFar = Detail == EDetail::Medium;
		const FVector X = FVector::ForwardVector, Y = FVector::RightVector, Z = FVector::UpVector;
		const int32 Seg = bFar ? 1 : 2;

		// The foot: a steel plate with cut corners, a bolt at each, a dark step on it.
		TArray<FVector2D> StepOutline;
		for (const FVector2D& P : FootOutline())
		{
			StepOutline.Add(P * 0.86f);
		}
		Extrude(Steel, FootOutline(), FVector::ZeroVector, X, Y, Z, 5.f, 1.f, 1.5f, 1, CapEnd, -1.f);
		Prism(Steel, FootOutline(), FVector::ZeroVector, X, Y, Z, 0.f, CapStart, -1.f); // seen where it hangs over an edge
		Extrude(Trim, StepOutline, Z * 5.f, X, Y, Z, 6.f, 1.8f, 2.f, 1, CapEnd, TrimDark);
		if (!bFar)
		{
			for (const FVector2D& C : { FVector2D(24.8f, 23.9f), FVector2D(-24.8f, 23.9f), FVector2D(24.8f, -23.9f), FVector2D(-24.8f, -23.9f) })
			{
				TArray<FVector2D> Hex;
				for (int32 K = 0; K < 6; ++K)
				{
					Hex.Add(FVector2D(FMath::Cos(K * PI / 3.0), FMath::Sin(K * PI / 3.0)) * 1.5);
				}
				Extrude(Steel, Hex, FVector(C.X, C.Y, 5.f), X, Y, Z, 1.4f, 0.3f, 0.35f, 1, CapEnd, -1.f);
			}
		}

		// The dark core (closed: its sides show past the shells' rounded edges and at the bottom) and the two light lines round it.
		Extrude(Trim, CoreOutline(), X * -9.7f, Y, Z, X, 19.4f, 0.f, 3.f, Seg, CapBoth, TrimDark);
		for (const float At : { -5.4f, 3.4f })
		{
			TArray<FVector2D> P, N;
			RoundOutline(CoreOutline(), 3.f, Seg, P, N);
			AddRows(Trim, P, N, { { -0.35f, 0.f, 1.f, 0.f }, { -0.35f, 2.f, 1.f, 0.f } }, X * At, Y, Z, X, TrimLight);
		}
		// The shells, and on each the lens in its light ring over the vent.
		const int32 Around = bFar ? 14 : 32;
		for (const float Side : { 1.f, -1.f })
		{
			const FVector Out = X * Side;
			Extrude(Body, ShellOutline(), Out * 9.6f, Y, Z, Out, 9.f, 2.6f, 3.2f, Seg, CapBoth, 0.f);
			AddVent(Trim, Side, 18.2f, bFar);
			const FVector O(0.f, LensY, LensZ);
			if (bFar)
			{
				Turn(Trim, { FVector2D(14.2f, 18.f), FVector2D(13.4f, 20.f), FVector2D(12.4f, 20.f) }, O, Y, Z, Out, Around, TrimDark);
				Turn(Trim, { FVector2D(12.4f, 20.f), FVector2D(10.2f, 20.f) }, O, Y, Z, Out, Around, TrimLight);
				Turn(Steel, { FVector2D(10.2f, 20.f), FVector2D(8.3f, 19.2f) }, O, Y, Z, Out, Around, -1.f);
				AddLens(Trim, Side, 19.1f, Around, 1);
				continue;
			}
			Turn(Trim, { FVector2D(14.2f, 18.f), FVector2D(14.2f, 19.6f), FVector2D(13.7f, 20.1f), FVector2D(12.5f, 20.1f), FVector2D(12.5f, 19.6f) },
				O, Y, Z, Out, Around, TrimDark);
			Turn(Trim, { FVector2D(12.5f, 19.6f), FVector2D(10.6f, 19.6f) }, O, Y, Z, Out, Around, TrimLight);
			Turn(Steel, { FVector2D(10.6f, 19.6f), FVector2D(10.6f, 20.2f), FVector2D(10.2f, 20.6f), FVector2D(9.6f, 20.6f), FVector2D(9.2f, 20.2f) },
				O, Y, Z, Out, Around, -1.f);
			Turn(Trim, { FVector2D(9.2f, 20.2f), FVector2D(8.9f, 19.7f), FVector2D(8.6f, 19.7f), FVector2D(8.2f, 19.1f) }, O, Y, Z, Out, Around, TrimDark);
			AddLens(Trim, Side, 19.f, Around, 3);
		}
		// The steel bridge on top: its ends well inside the shells, past their rounded edges.
		Extrude(Steel, { FVector2D(-7.f, 117.f), FVector2D(11.f, 117.f), FVector2D(8.5f, 120.f), FVector2D(-5.5f, 120.f) }, X * -13.f, Y, Z, X,
			26.f, 0.f, 0.5f, 1, CapNone, -1.f);

		// The arm's slot between the shells: dark block, steel rim, status light line, black slot (its face where the arm starts).
		constexpr float Arm = 88.f;
		Extrude(Trim, Rect(72.f, -9.5f, 104.f, 9.5f), Y * 20.f, Z, X, Y, 9.6f, 0.6f, 2.f, 1, CapEnd, TrimDark);
		Extrude(Steel, Rect(Arm - 11.1f, -7.8f, Arm + 11.1f, 7.8f), Y * 29.f, Z, X, Y, 2.2f, 0.6f, 2.2f, Seg, CapEnd, -1.f);
		Extrude(Trim, Rect(Arm - 9.4f, -6.1f, Arm + 9.4f, 6.1f), Y * 31.f, Z, X, Y, 0.45f, 0.1f, 1.4f, Seg, CapEnd, TrimLight);
		Extrude(Trim, Rect(Arm - 8.5f, -5.2f, Arm + 8.5f, 5.2f), Y * 31.2f, Z, X, Y, 0.6f, 0.2f, 1.f, 1, CapEnd, TrimBlack);

		Trim.MarkUV1.SetNumZeroed(Trim.Vertices.Num());
		RMGeometry::MapToPoleChrome(Steel);
	}
}
