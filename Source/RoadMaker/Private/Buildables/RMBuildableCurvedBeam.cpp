#include "Buildables/RMBuildableCurvedBeam.h"
#include "RoadMakerModule.h"
#include "InstanceData.h"
#include "KismetProceduralMeshLibrary.h"
#include "ProceduralMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/Material.h"
#include "Net/UnrealNetwork.h"
#include "StaticMeshResources.h"
#include "RenderingThread.h"
#include "RHICommandList.h"
#include "Misc/App.h"

namespace
{
	FVector SquareTo(const FVector& V, const FVector& Axis, const FVector& Fallback);
}

ARMBuildableCurvedBeam::ARMBuildableCurvedBeam(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	mLODDistance = 18000.f; // beyond 180 m: a plain box (BuildFarMesh)
	mCollisionMesh = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("CollisionMesh"));
	mCollisionMesh->SetupAttachment(RootComponent);
	mCollisionMesh->SetVisibility(false);
	mCollisionMesh->SetHiddenInGame(true);
	mCollisionMesh->SetCastShadow(false);
	mCollisionMesh->bUseComplexAsSimpleCollision = true;
}

void ARMBuildableCurvedBeam::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ARMBuildableCurvedBeam, mEnd);
	DOREPLIFETIME(ARMBuildableCurvedBeam, mControl1);
	DOREPLIFETIME(ARMBuildableCurvedBeam, mControl2);
	DOREPLIFETIME(ARMBuildableCurvedBeam, mEndUp);
	DOREPLIFETIME(ARMBuildableCurvedBeam, mPathPoints);
	DOREPLIFETIME(ARMBuildableCurvedBeam, mPathUps);
}

void ARMBuildableCurvedBeam::SetShape(const FVector& End, const FVector& Control1, const FVector& Control2, const FVector& EndUp)
{
	mEnd = End;
	mControl1 = Control1;
	mControl2 = Control2;
	mEndUp = EndUp.GetSafeNormal();
	if (HasActorBegunPlay())
	{
		RebuildMesh();
	}
}

void ARMBuildableCurvedBeam::SetPath(const TArray<FVector>& Points, const TArray<FVector>& Ups)
{
	mPathPoints = Points;
	mPathUps = Ups;
	if (HasActorBegunPlay())
	{
		RebuildMesh();
	}
}

void ARMBuildableCurvedBeam::GetFrames(TArray<FRMFrame>& Out, float Step) const
{
	if (mPathPoints.Num() >= 2 && mPathUps.Num() == mPathPoints.Num())
	{
		SamplePathFrames(mPathPoints, mPathUps, Out, Step);
	}
	else
	{
		SampleFrames(mEnd, mControl1, mControl2, mEndUp, Out, Step);
	}
}

void ARMBuildableCurvedBeam::SamplePathFrames(const TArray<FVector>& Points, const TArray<FVector>& Ups, TArray<FRMFrame>& Out, float Step)
{
	Out.Reset();
	const int32 N = Points.Num();
	if (N < 2 || Ups.Num() != N)
	{
		return;
	}
	auto Tangent = [&](int32 I)
	{
		const FVector& Prev = Points[FMath::Max(I - 1, 0)];
		const FVector& Next = Points[FMath::Min(I + 1, N - 1)];
		const float Span = (I > 0 && I < N - 1) ? 0.5f : 1.f;
		return (Next - Prev) * Span;
	};
	for (int32 I = 0; I + 1 < N; ++I)
	{
		const FVector P0 = Points[I], P1 = Points[I + 1];
		const FVector M0 = Tangent(I), M1 = Tangent(I + 1);
		const int32 Pieces = FMath::Clamp(FMath::CeilToInt(FVector::Dist(P0, P1) / FMath::Max(Step, 1.f)), 1, 64);
		for (int32 K = (I == 0 ? 0 : 1); K <= Pieces; ++K)
		{
			const float T = static_cast<float>(K) / Pieces;
			const float T2 = T * T, T3 = T2 * T;
			FRMFrame F;
			F.Pos = (2.f * T3 - 3.f * T2 + 1.f) * P0 + (T3 - 2.f * T2 + T) * M0 + (-2.f * T3 + 3.f * T2) * P1 + (T3 - T2) * M1;
			const FVector D = (6.f * T2 - 6.f * T) * P0 + (3.f * T2 - 4.f * T + 1.f) * M0 + (-6.f * T2 + 6.f * T) * P1 + (3.f * T2 - 2.f * T) * M1;
			F.Fwd = D.GetSafeNormal();
			if (F.Fwd.IsNearlyZero())
			{
				F.Fwd = (P1 - P0).GetSafeNormal();
			}
			F.Up = SquareTo(FMath::Lerp(Ups[I], Ups[I + 1], T), F.Fwd, FVector::UpVector);
			F.Right = FVector::CrossProduct(F.Up, F.Fwd).GetSafeNormal();
			F.Dist = Out.Num() > 0 ? Out.Last().Dist + FVector::Dist(Out.Last().Pos, F.Pos) : 0.f;
			Out.Add(F);
		}
	}
}

void ARMBuildableCurvedBeam::GetWorldFrames(TArray<FRMFrame>& Out, float Step) const
{
	GetFrames(Out, Step);
	const FTransform& T = GetActorTransform();
	for (FRMFrame& F : Out)
	{
		F.Pos = T.TransformPosition(F.Pos);
		F.Fwd = T.TransformVectorNoScale(F.Fwd).GetSafeNormal();
		F.Up = T.TransformVectorNoScale(F.Up).GetSafeNormal();
		F.Right = T.TransformVectorNoScale(F.Right).GetSafeNormal();
	}
}

void ARMBuildableCurvedBeam::GetWorldEnd(int32 Which, FVector& OutCentre, FVector& OutOut, FVector& OutUp) const
{
	TArray<FRMFrame> Frames;
	GetWorldFrames(Frames, 100.f);
	if (Frames.Num() < 2)
	{
		OutCentre = GetActorLocation();
		OutOut = -GetActorForwardVector();
		OutUp = GetActorUpVector();
		return;
	}
	const FRMFrame& F = Which == 0 ? Frames[0] : Frames.Last();
	OutCentre = F.Pos;
	OutOut = Which == 0 ? -F.Fwd : F.Fwd;
	OutUp = F.Up;
}

// ---------------------------------------------------------------------------------------------------------------------
// The curve
// ---------------------------------------------------------------------------------------------------------------------

namespace
{
	/** Cubic Bezier starting at the origin. */
	FVector Bezier(const FVector& C1, const FVector& C2, const FVector& B, float U)
	{
		const float V = 1.f - U;
		return 3.f * V * V * U * C1 + 3.f * V * U * U * C2 + U * U * U * B;
	}

	FVector BezierDerivative(const FVector& C1, const FVector& C2, const FVector& B, float U)
	{
		const float V = 1.f - U;
		return 3.f * V * V * C1 + 6.f * V * U * (C2 - C1) + 3.f * U * U * (B - C2);
	}

	/** Signed angle (radians) turning From onto To around Axis (right hand), both square to Axis. */
	float SignedAngle(const FVector& From, const FVector& To, const FVector& Axis)
	{
		return FMath::Atan2(FVector::DotProduct(FVector::CrossProduct(From, To), Axis), FVector::DotProduct(From, To));
	}

	/** V made square to Axis (unit); Fallback if V runs along Axis. */
	FVector SquareTo(const FVector& V, const FVector& Axis, const FVector& Fallback)
	{
		const FVector P = V - Axis * FVector::DotProduct(V, Axis);
		return P.SizeSquared() > 1e-6f ? P.GetSafeNormal() : Fallback;
	}

	/** Mesh axes across the beam for each axis along it: X -> (Y, Z), Y -> (Z, X), Z -> (X, Y) (right handed). */
	constexpr int32 AcrossRight[3] = { 1, 2, 0 };
	constexpr int32 AcrossUp[3] = { 2, 0, 1 };
}

void ARMBuildableCurvedBeam::ControlPoints(const FVector& End, const FVector& EndDir, FVector& OutControl1, FVector& OutControl2)
{
	const float D = End.Size();
	const FVector Dir = EndDir.GetSafeNormal();
	// Turn between the two end directions; handles of (4/3) tan(turn/4) * radius, the radius of a circular arc with
	// this turn over this distance: d / 3 straight, 2d / 3 for a half circle.
	const float Turn = FMath::Acos(FMath::Clamp(FVector::DotProduct(FVector::ForwardVector, Dir), -1.f, 1.f));
	float Handle = D / 3.f;
	if (Turn > 0.01f)
	{
		Handle = D * (4.f / 3.f) * FMath::Tan(Turn / 4.f) / (2.f * FMath::Max(FMath::Sin(Turn / 2.f), 0.05f));
	}
	OutControl1 = FVector::ForwardVector * Handle;
	OutControl2 = End - Dir * Handle;
}

float ARMBuildableCurvedBeam::CurveLength(const FVector& End, const FVector& Control1, const FVector& Control2)
{
	float Length = 0.f;
	FVector Prev = FVector::ZeroVector;
	constexpr int32 N = 64;
	for (int32 I = 1; I <= N; ++I)
	{
		const FVector P = Bezier(Control1, Control2, End, static_cast<float>(I) / N);
		Length += FVector::Dist(Prev, P);
		Prev = P;
	}
	return Length;
}

void ARMBuildableCurvedBeam::SampleFrames(const FVector& End, const FVector& Control1, const FVector& Control2, const FVector& EndUp,
	TArray<FRMFrame>& Out, float Step)
{
	const float Length = CurveLength(End, Control1, Control2);
	const int32 N = FMath::Clamp(FMath::CeilToInt(Length / FMath::Max(Step, 1.f)), 8, 512);
	Out.Reset(N + 1);
	// Up carried along the curve without turning about it (each step: the last up made square to the new direction).
	FVector Up = FVector::UpVector;
	for (int32 I = 0; I <= N; ++I)
	{
		const float U = static_cast<float>(I) / N;
		FRMFrame F;
		F.Pos = Bezier(Control1, Control2, End, U);
		F.Fwd = BezierDerivative(Control1, Control2, End, U).GetSafeNormal();
		if (F.Fwd.IsNearlyZero())
		{
			F.Fwd = I > 0 ? Out.Last().Fwd : FVector::ForwardVector;
		}
		Up = SquareTo(Up, F.Fwd, I > 0 ? Out.Last().Up : FVector::UpVector);
		F.Up = Up;
		F.Dist = I > 0 ? Out.Last().Dist + FVector::Dist(Out.Last().Pos, F.Pos) : 0.f;
		Out.Add(F);
	}
	// The twist: what is left between the carried up and the end's up, the shortest way round (at most half a turn
	// either way: scrolling through whole turns adds nothing), spread evenly along the length.
	const FRMFrame& Last = Out.Last();
	const FVector WantUp = SquareTo(EndUp, Last.Fwd, Last.Up);
	const float Twist = SignedAngle(Last.Up, WantUp, Last.Fwd);
	const float Total = FMath::Max(Last.Dist, 1.f);
	for (FRMFrame& F : Out)
	{
		F.Up = F.Up.RotateAngleAxisRad(Twist * F.Dist / Total, F.Fwd).GetSafeNormal();
		F.Right = FVector::CrossProduct(F.Up, F.Fwd).GetSafeNormal(); // Right x Up = Fwd
	}
}

// ---------------------------------------------------------------------------------------------------------------------
// The game beam's look
// ---------------------------------------------------------------------------------------------------------------------

namespace
{
	struct FRMBeamRawMesh
	{
		TArray<FVector> Verts;
		TArray<int32> Tris;
		TArray<FVector> Normals;
		TArray<FVector2D> UVs;
		TArray<FVector> Tangents;
	};

	/** A plain box filling Box, its axis along Along (side faces only: the ends sit on surfaces). */
	void MakeBox(const FBox& Box, int32 Along, FRMBeamRawMesh& Out)
	{
		const int32 R = AcrossRight[Along];
		const int32 U = AcrossUp[Along];
		const float L = Box.Max[Along] - Box.Min[Along];
		auto Corner = [&](float A, float B, float C) { FVector V; V[R] = A; V[U] = B; V[Along] = C; return V; };
		// Faces: +up, +right, -up, -right; corners counter clockwise seen from outside.
		const float R0 = Box.Min[R], R1 = Box.Max[R], U0 = Box.Min[U], U1 = Box.Max[U];
		const FVector2D Across[4][2] = { { {R1, U1}, {R0, U1} }, { {R1, U0}, {R1, U1} }, { {R0, U0}, {R1, U0} }, { {R0, U1}, {R0, U0} } };
		const FVector2D Normals[4] = { {0, 1}, {1, 0}, {0, -1}, {-1, 0} };
		for (int32 F = 0; F < 4; ++F)
		{
			const int32 Base = Out.Verts.Num();
			FVector N; N[R] = Normals[F].X; N[U] = Normals[F].Y; N[Along] = 0.f;
			for (int32 K = 0; K < 4; ++K)
			{
				const FVector2D P = Across[F][K % 2];
				const float A = K < 2 ? Box.Min[Along] : Box.Max[Along];
				Out.Verts.Add(Corner(P.X, P.Y, A));
				Out.Normals.Add(N);
				Out.UVs.Add(FVector2D(K % 2, (A - Box.Min[Along]) / FMath::Max(L, 1.f)));
			}
			// 0,1 at the start; 2,3 at the end (2 beside 0).
			// UE's front faces: (B - A) x (C - A) points inwards (see GRMFlipWinding).
			Out.Tris.Append({ Base + 0, Base + 2, Base + 1, Base + 1, Base + 2, Base + 3 });
		}
	}
}

namespace
{
	/**
	 * The mesh's first section read back from the graphics card: the game keeps no CPU copy of its meshes' vertices
	 * (and the editor's copy of the game's beam is a placeholder). Once per mesh, on the render thread, waited for.
	 * Nothing on a dedicated server (no graphics): the shape there is only collision, a box does.
	 */
	bool ReadMeshFromGPU(UStaticMesh* Mesh, FRMBeamRawMesh& Out)
	{
		if (!FApp::CanEverRender() || !Mesh || !Mesh->GetRenderData() || Mesh->GetRenderData()->LODResources.Num() == 0)
		{
			return false;
		}
		FStaticMeshRenderData* RenderData = Mesh->GetRenderData();
		const int32 LODIndex = FMath::Clamp<int32>(RenderData->CurrentFirstLODIdx, 0, RenderData->LODResources.Num() - 1);
		FStaticMeshLODResources* LOD = &RenderData->LODResources[LODIndex];
		if (LOD->Sections.Num() == 0)
		{
			return false;
		}
		bool bOk = false;
		ENQUEUE_RENDER_COMMAND(RMReadBeamMesh)([LOD, &Out, &bOk](FRHICommandListImmediate& RHICmdList)
		{
			FPositionVertexBuffer& Positions = LOD->VertexBuffers.PositionVertexBuffer;
			FStaticMeshVertexBuffer& Attributes = LOD->VertexBuffers.StaticMeshVertexBuffer;
			const uint32 NV = Positions.GetNumVertices();
			FRHIBuffer* PosRHI = Positions.VertexBufferRHI.GetReference();
			FRHIBuffer* TanRHI = Attributes.TangentsVertexBuffer.VertexBufferRHI.GetReference();
			FRHIBuffer* UVRHI = Attributes.TexCoordVertexBuffer.VertexBufferRHI.GetReference();
			FRHIBuffer* IdxRHI = LOD->IndexBuffer.IndexBufferRHI.GetReference();
			if (NV == 0 || !PosRHI || !TanRHI || !UVRHI || !IdxRHI || Attributes.GetNumVertices() != NV)
			{
				return;
			}
			const bool bHighTangents = Attributes.GetUseHighPrecisionTangentBasis();
			const bool bFullUVs = Attributes.GetUseFullPrecisionUVs();
			const uint32 NumUV = Attributes.GetNumTexCoords();
			const uint32 TanStride = bHighTangents ? 16 : 8;
			const uint32 UVSize = bFullUVs ? 8 : 4;
			const bool b32 = LOD->IndexBuffer.Is32Bit();
			const uint32 NI = static_cast<uint32>(FMath::Max(LOD->IndexBuffer.GetNumIndices(), 0));
			if (NumUV == 0 || PosRHI->GetSize() < NV * 12 || TanRHI->GetSize() < NV * TanStride
				|| UVRHI->GetSize() < NV * NumUV * UVSize || IdxRHI->GetSize() < NI * (b32 ? 4u : 2u))
			{
				return;
			}
			TArray<uint8> Pos, Tan, UV, Idx;
			auto Read = [&RHICmdList](FRHIBuffer* Buffer, uint32 Size, TArray<uint8>& To)
			{
				To.SetNumUninitialized(Size);
				void* Data = RHICmdList.LockBuffer(Buffer, 0, Size, RLM_ReadOnly);
				if (Data)
				{
					FMemory::Memcpy(To.GetData(), Data, Size);
				}
				RHICmdList.UnlockBuffer(Buffer);
				return Data != nullptr;
			};
			if (!Read(PosRHI, NV * 12, Pos) || !Read(TanRHI, NV * TanStride, Tan) || !Read(UVRHI, NV * NumUV * UVSize, UV)
				|| !Read(IdxRHI, NI * (b32 ? 4 : 2), Idx))
			{
				return;
			}
			for (uint32 V = 0; V < NV; ++V)
			{
				const FVector3f* P = reinterpret_cast<const FVector3f*>(Pos.GetData() + V * 12);
				Out.Verts.Add(FVector(*P));
				FVector3f TX, TZ;
				if (bHighTangents)
				{
					const FPackedRGBA16N* T = reinterpret_cast<const FPackedRGBA16N*>(Tan.GetData() + V * 16);
					TX = T[0].ToFVector3f();
					TZ = T[1].ToFVector3f();
				}
				else
				{
					const FPackedNormal* T = reinterpret_cast<const FPackedNormal*>(Tan.GetData() + V * 8);
					TX = T[0].ToFVector3f();
					TZ = T[1].ToFVector3f();
				}
				Out.Tangents.Add(FVector(TX));
				Out.Normals.Add(FVector(TZ));
				// UVs are interleaved per vertex: NumUV channels; channel 0 first.
				const uint8* U = UV.GetData() + V * NumUV * UVSize;
				if (bFullUVs)
				{
					Out.UVs.Add(FVector2D(*reinterpret_cast<const FVector2f*>(U)));
				}
				else
				{
					const FVector2DHalf* H = reinterpret_cast<const FVector2DHalf*>(U);
					Out.UVs.Add(FVector2D(H->X.GetFloat(), H->Y.GetFloat()));
				}
			}
			const FStaticMeshSection& Section = LOD->Sections[0];
			for (uint32 I = Section.FirstIndex; I < Section.FirstIndex + Section.NumTriangles * 3 && I < NI; ++I)
			{
				const uint32 Index = b32 ? reinterpret_cast<const uint32*>(Idx.GetData())[I] : reinterpret_cast<const uint16*>(Idx.GetData())[I];
				Out.Tris.Add(static_cast<int32>(Index));
			}
			bOk = Out.Tris.Num() >= 3;
		});
		FlushRenderingCommands();
		if (bOk)
		{
			// The whole mesh in the log, so it can be copied into the mod if reading back ever fails.
			UE_LOG(LogRoadMaker, Log, TEXT("Curved beam: %s LOD %d read back: %d vertices, %d triangles"), *Mesh->GetPathName(), LODIndex, Out.Verts.Num(), Out.Tris.Num() / 3);
			for (int32 V = 0; V < Out.Verts.Num(); ++V)
			{
				UE_LOG(LogRoadMaker, Log, TEXT("  v%d P(%.2f, %.2f, %.2f) N(%.3f, %.3f, %.3f) T(%.3f, %.3f, %.3f) UV(%.4f, %.4f)"), V,
					Out.Verts[V].X, Out.Verts[V].Y, Out.Verts[V].Z, Out.Normals[V].X, Out.Normals[V].Y, Out.Normals[V].Z,
					Out.Tangents[V].X, Out.Tangents[V].Y, Out.Tangents[V].Z, Out.UVs[V].X, Out.UVs[V].Y);
			}
			FString Tris;
			for (int32 T : Out.Tris)
			{
				Tris += FString::Printf(TEXT("%d,"), T);
			}
			UE_LOG(LogRoadMaker, Log, TEXT("  tris %s"), *Tris);
		}
		else
		{
			UE_LOG(LogRoadMaker, Warning, TEXT("Curved beam: %s could not be read back from the graphics card"), *Mesh->GetPathName());
			Out = FRMBeamRawMesh();
		}
		return bOk;
	}
}

namespace
{
	/**
	 * The game's SM_BeamPainted_01 (LOD 0), read back from the graphics card in game (2026-12-08): used when reading it
	 * back fails (or on a dedicated server, for the collision). Per vertex: position, normal, tangent, UV.
	 */
	constexpr float PaintedBeamVerts[44][11] = {
		{ -50.f, 38.61f, 400.f, 0.f, 0.f, 1.f, 0.f, 1.f, 0.f, 0.7979f, 0.45f },
		{ -38.61f, -50.f, 400.f, 0.f, 0.f, 1.f, 0.f, 1.f, 0.f, 0.5986f, 0.4243f },
		{ -50.f, -38.61f, 400.f, 0.f, 0.f, 1.f, 0.f, 1.f, 0.f, 0.624f, 0.45f },
		{ -38.62f, 50.f, 400.f, 0.f, 0.f, 1.f, 0.f, 1.f, 0.f, 0.8232f, 0.4243f },
		{ -38.61f, -50.f, 400.f, 0.f, 0.f, 1.f, 0.f, 1.f, 0.f, 0.5986f, 0.4243f },
		{ 38.61f, 50.f, 400.f, 0.f, 0.f, 1.f, 0.f, 1.f, 0.f, 0.8232f, 0.2507f },
		{ 38.62f, -50.f, 400.f, 0.f, 0.f, 1.f, 0.f, 1.f, 0.f, 0.5986f, 0.2507f },
		{ 50.f, -38.61f, 400.f, 0.f, 0.f, 1.f, 0.f, 1.f, 0.f, 0.624f, 0.2253f },
		{ 50.f, 38.61f, 400.f, 0.f, 0.f, 1.f, 0.f, 1.f, 0.f, 0.7979f, 0.2253f },
		{ -38.61f, -50.f, 400.f, -0.709f, -0.709f, 0.f, -0.709f, 0.709f, 0.f, 0.0094f, 0.0922f },
		{ -38.62f, -50.f, 0.f, -0.709f, -0.709f, 0.f, -0.709f, 0.709f, 0.f, 0.0094f, 0.9902f },
		{ -50.f, -38.61f, 400.f, -0.992f, -0.126f, 0.f, -0.126f, 0.992f, 0.f, 0.0456f, 0.0922f },
		{ -50.f, -38.62f, 0.f, -0.992f, -0.126f, 0.f, -0.126f, 0.992f, 0.f, 0.0456f, 0.9902f },
		{ -50.f, 38.61f, 400.f, -1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.219f, 0.0922f },
		{ -50.f, 38.61f, 0.f, -1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.219f, 0.9902f },
		{ -50.f, -38.61f, 400.f, -0.992f, -0.126f, 0.f, -0.126f, 0.992f, 0.f, 0.0456f, 0.0922f },
		{ -50.f, 38.61f, 400.f, -0.709f, 0.709f, 0.f, 0.709f, 0.709f, 0.f, 1.0088f, 0.0922f },
		{ -50.f, 38.61f, 0.f, -0.709f, 0.709f, 0.f, 0.709f, 0.709f, 0.f, 1.0088f, 0.9902f },
		{ -38.62f, 50.f, 400.f, -0.126f, 0.992f, 0.f, 0.992f, 0.126f, 0.f, 1.0449f, 0.0922f },
		{ -38.62f, 50.f, 0.f, -0.126f, 0.992f, 0.f, 0.992f, 0.126f, 0.f, 1.0449f, 0.9902f },
		{ 38.61f, 50.f, 400.f, 0.f, 1.f, 0.f, 1.f, 0.f, 0.f, 1.2188f, 0.0922f },
		{ 38.61f, 50.f, 0.f, 0.f, 1.f, 0.f, 1.f, 0.f, 0.f, 1.2188f, 0.9902f },
		{ -38.62f, 50.f, 400.f, -0.126f, 0.992f, 0.f, 0.992f, 0.126f, 0.f, 1.0449f, 0.0922f },
		{ 50.f, -38.61f, 400.f, 0.709f, -0.709f, 0.f, -0.709f, -0.709f, 0.f, 1.0088f, 0.0922f },
		{ 50.f, -38.62f, -0.f, 0.709f, -0.709f, 0.f, -0.709f, -0.709f, 0.f, 1.0088f, 0.9902f },
		{ 38.62f, -50.f, 400.f, 0.126f, -0.992f, 0.f, -0.992f, -0.126f, 0.f, 1.0449f, 0.0922f },
		{ 38.62f, -50.f, -0.f, 0.126f, -0.992f, 0.f, -0.992f, -0.126f, 0.f, 1.0449f, 0.9902f },
		{ -38.61f, -50.f, 400.f, 0.f, -1.f, 0.f, -1.f, 0.f, 0.f, 1.2188f, 0.0922f },
		{ -38.62f, -50.f, 0.f, 0.f, -1.f, 0.f, -1.f, 0.f, 0.f, 1.2188f, 0.9902f },
		{ 38.62f, -50.f, 400.f, 0.126f, -0.992f, 0.f, -0.992f, -0.126f, 0.f, 1.0449f, 0.0922f },
		{ 38.61f, 50.f, 400.f, 0.709f, 0.709f, 0.f, 0.709f, -0.709f, 0.f, 1.0088f, 0.0922f },
		{ 38.61f, 50.f, 0.f, 0.709f, 0.709f, 0.f, 0.709f, -0.709f, 0.f, 1.0088f, 0.9902f },
		{ 50.f, 38.61f, 400.f, 0.992f, 0.126f, 0.f, 0.126f, -0.992f, 0.f, 1.0449f, 0.0922f },
		{ 50.f, 38.61f, 0.f, 0.992f, 0.126f, 0.f, 0.126f, -0.992f, 0.f, 1.0449f, 0.9902f },
		{ 50.f, -38.61f, 400.f, 1.f, 0.f, 0.f, 0.f, -1.f, 0.f, 1.2188f, 0.0922f },
		{ 50.f, -38.62f, -0.f, 1.f, 0.f, 0.f, 0.f, -1.f, 0.f, 1.2188f, 0.9902f },
		{ 38.61f, 50.f, 0.f, 0.f, 0.f, -1.f, 0.f, 1.f, 0.f, 1.8232f, 0.2507f },
		{ 50.f, -38.62f, -0.f, 0.f, 0.f, -1.f, 0.f, 1.f, 0.f, 1.624f, 0.2253f },
		{ 50.f, 38.61f, 0.f, 0.f, 0.f, -1.f, 0.f, 1.f, 0.f, 1.7979f, 0.2253f },
		{ 38.62f, -50.f, -0.f, 0.f, 0.f, -1.f, 0.f, 1.f, 0.f, 1.5986f, 0.2507f },
		{ -38.62f, -50.f, 0.f, 0.f, 0.f, -1.f, 0.f, 1.f, 0.f, 1.5986f, 0.4243f },
		{ -38.62f, 50.f, 0.f, 0.f, 0.f, -1.f, 0.f, 1.f, 0.f, 1.8232f, 0.4243f },
		{ -50.f, 38.61f, 0.f, 0.f, 0.f, -1.f, 0.f, 1.f, 0.f, 1.7979f, 0.45f },
		{ -50.f, -38.62f, 0.f, 0.f, 0.f, -1.f, 0.f, 1.f, 0.f, 1.624f, 0.45f },
	};
	constexpr int32 PaintedBeamTris[84] = { 0, 1, 2, 3, 4, 0, 5, 4, 3, 4, 5, 6, 6, 5, 7, 7, 5, 8, 9, 10, 11, 11, 10, 12, 13, 12, 14, 15, 12, 13, 16, 17, 18, 18, 17, 19, 20, 19, 21, 22, 19, 20, 23, 24, 25, 25, 24, 26, 27, 26, 28, 29, 26, 27, 30, 31, 32, 32, 31, 33, 32, 33, 34, 34, 33, 35, 36, 37, 38, 36, 39, 37, 36, 40, 39, 40, 36, 41, 40, 41, 42, 40, 42, 43 };


	/** The game's SM_Beam_04 (the H-Beam, LOD 0), read back in game (2026-12-09). */
	constexpr float HBeamVerts[120][11] = {
		{ 5.3f, -40.95f, 100.f, 0.709f, 0.709f, 0.f, -0.709f, 0.709f, 0.f, 2.4023f, 0.5f },
		{ 5.3f, -40.95f, -0.f, 0.709f, 0.709f, 0.f, -0.709f, 0.709f, 0.f, 2.4023f, 1.f },
		{ 8.65f, -42.5f, -0.f, 0.f, 1.f, 0.f, -1.f, 0.f, 0.f, 2.3945f, 1.f },
		{ 8.65f, -42.5f, 100.f, 0.f, 1.f, 0.f, -1.f, 0.f, 0.f, 2.3945f, 0.5f },
		{ 38.69f, -42.5f, -0.f, 0.f, 1.f, 0.f, -1.f, 0.f, 0.f, 2.3184f, 1.f },
		{ 38.69f, -42.5f, 100.f, 0.f, 1.f, 0.f, -1.f, 0.f, 0.f, 2.3184f, 0.5f },
		{ 39.84f, -43.65f, 100.f, 1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 2.3145f, 0.5f },
		{ 39.84f, -43.65f, -0.f, 1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 2.3145f, 1.f },
		{ 39.84f, -48.85f, -0.f, 1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 2.3027f, 1.f },
		{ 39.84f, -48.85f, 100.f, 1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 2.3027f, 0.5f },
		{ 38.69f, -50.f, -0.f, 0.f, -1.f, 0.f, 1.f, 0.f, 0.f, 2.2969f, 1.f },
		{ 38.69f, -50.f, 100.f, 0.f, -1.f, 0.f, 1.f, 0.f, 0.f, 2.2969f, 0.5f },
		{ -38.69f, -50.f, 100.f, 0.f, -1.f, 0.f, 1.f, 0.f, 0.f, 2.1035f, 0.5f },
		{ -38.69f, -50.f, -0.f, 0.f, -1.f, 0.f, 1.f, 0.f, 0.f, 2.1035f, 1.f },
		{ -39.84f, -48.85f, 100.f, -1.f, 0.f, 0.f, 0.f, -1.f, 0.f, 2.0996f, 0.5f },
		{ -39.84f, -48.85f, -0.f, -1.f, 0.f, 0.f, 0.f, -1.f, 0.f, 2.0996f, 1.f },
		{ -39.84f, -43.65f, -0.f, -1.f, 0.f, 0.f, 0.f, -1.f, 0.f, 2.0879f, 1.f },
		{ -39.84f, -43.65f, 100.f, -1.f, 0.f, 0.f, 0.f, -1.f, 0.f, 2.0879f, 0.5f },
		{ -38.69f, -42.5f, 100.f, 0.f, 1.f, 0.f, -1.f, 0.f, 0.f, 2.084f, 0.5f },
		{ -38.69f, -42.5f, -0.f, 0.f, 1.f, 0.f, -1.f, 0.f, 0.f, 2.084f, 1.f },
		{ -8.65f, -42.5f, 100.f, 0.f, 1.f, 0.f, -1.f, 0.f, 0.f, 2.0078f, 0.5f },
		{ -8.65f, -42.5f, -0.f, 0.f, 1.f, 0.f, -1.f, 0.f, 0.f, 2.0078f, 1.f },
		{ -5.3f, -40.95f, 100.f, -0.709f, 0.709f, 0.f, -0.709f, -0.709f, 0.f, 2.f, 0.5f },
		{ -5.3f, -40.95f, -0.f, -0.709f, 0.709f, 0.f, -0.709f, -0.709f, 0.f, 2.f, 1.f },
		{ 39.84f, -48.85f, -0.f, 0.f, 0.f, -1.f, 1.f, 0.f, 0.f, 0.9287f, 0.5957f },
		{ 39.84f, -43.65f, -0.f, 0.f, 0.f, -1.f, 1.f, 0.f, 0.f, 0.9287f, 0.6118f },
		{ 38.69f, -42.5f, -0.f, 0.f, 0.f, -1.f, 1.f, 0.f, 0.f, 0.9263f, 0.6157f },
		{ 38.69f, -50.f, -0.f, 0.f, 0.f, -1.f, 1.f, 0.f, 0.f, 0.9263f, 0.5918f },
		{ 8.65f, -42.5f, -0.f, 0.f, 0.f, -1.f, 1.f, 0.f, 0.f, 0.8667f, 0.6157f },
		{ -38.69f, -50.f, -0.f, 0.f, 0.f, -1.f, 1.f, 0.f, 0.f, 0.7729f, 0.5918f },
		{ -39.84f, -43.65f, -0.f, 0.f, 0.f, -1.f, 1.f, 0.f, 0.f, 0.771f, 0.6118f },
		{ -39.84f, -48.85f, -0.f, 0.f, 0.f, -1.f, 1.f, 0.f, 0.f, 0.771f, 0.5957f },
		{ -38.69f, -42.5f, -0.f, 0.f, 0.f, -1.f, 1.f, 0.f, 0.f, 0.7729f, 0.6157f },
		{ -8.65f, -42.5f, -0.f, 0.f, 0.f, -1.f, 1.f, 0.f, 0.f, 0.8325f, 0.6157f },
		{ -5.3f, -40.95f, -0.f, 0.f, 0.f, -1.f, 1.f, 0.f, 0.f, 0.8394f, 0.6206f },
		{ 5.3f, -40.95f, -0.f, 0.f, 0.f, -1.f, 1.f, 0.f, 0.f, 0.8604f, 0.6206f },
		{ -3.75f, -37.6f, -0.f, 0.f, 0.f, -1.f, 1.f, 0.f, 0.f, 0.8423f, 0.6309f },
		{ 3.75f, -37.6f, -0.f, 0.f, 0.f, -1.f, 1.f, 0.f, 0.f, 0.8574f, 0.6309f },
		{ -3.75f, 37.6f, 0.f, 0.f, 0.f, -1.f, 1.f, 0.f, 0.f, 0.8423f, 0.8687f },
		{ 3.75f, 37.6f, 0.f, 0.f, 0.f, -1.f, 1.f, 0.f, 0.f, 0.8574f, 0.8687f },
		{ -5.3f, 40.95f, 0.f, 0.f, 0.f, -1.f, 1.f, 0.f, 0.f, 0.8394f, 0.8789f },
		{ 5.3f, 40.95f, 0.f, 0.f, 0.f, -1.f, 1.f, 0.f, 0.f, 0.8604f, 0.8789f },
		{ -8.65f, 42.5f, 0.f, 0.f, 0.f, -1.f, 1.f, 0.f, 0.f, 0.8325f, 0.8838f },
		{ 8.65f, 42.5f, 0.f, 0.f, 0.f, -1.f, 1.f, 0.f, 0.f, 0.8667f, 0.8838f },
		{ 38.69f, 50.f, 0.f, 0.f, 0.f, -1.f, 1.f, 0.f, 0.f, 0.9263f, 0.9077f },
		{ 38.69f, 42.5f, 0.f, 0.f, 0.f, -1.f, 1.f, 0.f, 0.f, 0.9263f, 0.8838f },
		{ 39.84f, 43.65f, 0.f, 0.f, 0.f, -1.f, 1.f, 0.f, 0.f, 0.9287f, 0.8877f },
		{ 39.84f, 48.85f, 0.f, 0.f, 0.f, -1.f, 1.f, 0.f, 0.f, 0.9287f, 0.9038f },
		{ -38.69f, 50.f, 0.f, 0.f, 0.f, -1.f, 1.f, 0.f, 0.f, 0.7729f, 0.9077f },
		{ -38.69f, 42.5f, 0.f, 0.f, 0.f, -1.f, 1.f, 0.f, 0.f, 0.7729f, 0.8838f },
		{ -39.84f, 43.65f, 0.f, 0.f, 0.f, -1.f, 1.f, 0.f, 0.f, 0.771f, 0.8877f },
		{ -39.84f, 48.85f, 0.f, 0.f, 0.f, -1.f, 1.f, 0.f, 0.f, 0.771f, 0.9038f },
		{ 5.3f, 40.95f, 0.f, 0.709f, -0.709f, 0.f, -0.709f, -0.709f, 0.f, 0.4341f, 1.f },
		{ 3.75f, 37.6f, 100.f, 1.f, 0.f, 0.f, 0.f, -1.f, 0.f, 0.4431f, 0.5f },
		{ 5.3f, 40.95f, 100.f, 0.709f, -0.709f, 0.f, -0.709f, -0.709f, 0.f, 0.4341f, 0.5f },
		{ 3.75f, 37.6f, 0.f, 1.f, 0.f, 0.f, 0.f, -1.f, 0.f, 0.4431f, 1.f },
		{ 3.75f, -37.6f, 100.f, 1.f, 0.f, 0.f, 0.f, -1.f, 0.f, 0.6309f, 0.5f },
		{ 3.75f, -37.6f, -0.f, 1.f, 0.f, 0.f, 0.f, -1.f, 0.f, 0.6309f, 1.f },
		{ 5.3f, -40.95f, -0.f, 0.709f, 0.709f, 0.f, 0.709f, -0.709f, 0.f, 0.6401f, 1.f },
		{ 5.3f, -40.95f, 100.f, 0.709f, 0.709f, 0.f, 0.709f, -0.709f, 0.f, 0.6401f, 0.5f },
		{ -5.3f, -40.95f, -0.f, -0.709f, 0.709f, 0.f, -0.709f, -0.709f, 0.f, 2.6387f, 1.f },
		{ -3.75f, -37.6f, 100.f, -1.f, 0.f, 0.f, 0.f, -1.f, 0.f, 2.6309f, 0.5f },
		{ -5.3f, -40.95f, 100.f, -0.709f, 0.709f, 0.f, -0.709f, -0.709f, 0.f, 2.6387f, 0.5f },
		{ -3.75f, -37.6f, -0.f, -1.f, 0.f, 0.f, 0.f, -1.f, 0.f, 2.6309f, 1.f },
		{ -3.75f, 37.6f, 100.f, -1.f, 0.f, 0.f, 0.f, -1.f, 0.f, 2.4414f, 0.5f },
		{ -3.75f, 37.6f, 0.f, -1.f, 0.f, 0.f, 0.f, -1.f, 0.f, 2.4414f, 1.f },
		{ -5.3f, 40.95f, 0.f, -0.709f, -0.709f, 0.f, 0.709f, -0.709f, 0.f, 2.4336f, 1.f },
		{ -5.3f, 40.95f, 100.f, -0.709f, -0.709f, 0.f, 0.709f, -0.709f, 0.f, 2.4336f, 0.5f },
		{ 8.65f, 42.5f, 100.f, 0.f, -1.f, 0.f, -1.f, 0.f, 0.f, 0.395f, 0.5f },
		{ 5.3f, 40.95f, 0.f, 0.709f, -0.709f, 0.f, -0.709f, -0.709f, 0.f, 0.4041f, 1.f },
		{ 5.3f, 40.95f, 100.f, 0.709f, -0.709f, 0.f, -0.709f, -0.709f, 0.f, 0.4041f, 0.5f },
		{ 8.65f, 42.5f, 0.f, 0.f, -1.f, 0.f, -1.f, 0.f, 0.f, 0.395f, 1.f },
		{ 38.69f, 42.5f, 0.f, 0.f, -1.f, 0.f, -1.f, 0.f, 0.f, 0.3198f, 1.f },
		{ 38.69f, 42.5f, 100.f, 0.f, -1.f, 0.f, -1.f, 0.f, 0.f, 0.3198f, 0.5f },
		{ 39.84f, 43.65f, 0.f, 1.f, 0.f, 0.f, 0.f, -1.f, 0.f, 0.3157f, 1.f },
		{ 39.84f, 43.65f, 100.f, 1.f, 0.f, 0.f, 0.f, -1.f, 0.f, 0.3157f, 0.5f },
		{ 39.84f, 48.85f, 100.f, 1.f, 0.f, 0.f, 0.f, -1.f, 0.f, 0.3027f, 0.5f },
		{ 39.84f, 48.85f, 0.f, 1.f, 0.f, 0.f, 0.f, -1.f, 0.f, 0.3027f, 1.f },
		{ 38.69f, 50.f, 0.f, 0.f, 1.f, 0.f, 1.f, 0.f, 0.f, 0.2986f, 1.f },
		{ 38.69f, 50.f, 100.f, 0.f, 1.f, 0.f, 1.f, 0.f, 0.f, 0.2986f, 0.5f },
		{ -38.69f, 50.f, 0.f, 0.f, 1.f, 0.f, 1.f, 0.f, 0.f, 0.1054f, 1.f },
		{ -38.69f, 50.f, 100.f, 0.f, 1.f, 0.f, 1.f, 0.f, 0.f, 0.1054f, 0.5f },
		{ -39.84f, 48.85f, 0.f, -1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.1013f, 1.f },
		{ -39.84f, 48.85f, 100.f, -1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.1013f, 0.5f },
		{ -39.84f, 43.65f, 100.f, -1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.0884f, 0.5f },
		{ -39.84f, 43.65f, 0.f, -1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.0884f, 1.f },
		{ -38.69f, 42.5f, 100.f, 0.f, -1.f, 0.f, -1.f, 0.f, 0.f, 0.0843f, 0.5f },
		{ -38.69f, 42.5f, 0.f, 0.f, -1.f, 0.f, -1.f, 0.f, 0.f, 0.0843f, 1.f },
		{ -8.65f, 42.5f, 100.f, 0.f, -1.f, 0.f, -1.f, 0.f, 0.f, 0.0092f, 0.5f },
		{ -8.65f, 42.5f, 0.f, 0.f, -1.f, 0.f, -1.f, 0.f, 0.f, 0.0092f, 1.f },
		{ -5.3f, 40.95f, 0.f, -0.709f, -0.709f, 0.f, -0.709f, 0.709f, 0.f, 0.f, 1.f },
		{ -5.3f, 40.95f, 100.f, -0.709f, -0.709f, 0.f, -0.709f, 0.709f, 0.f, 0.f, 0.5f },
		{ -38.69f, 50.f, 100.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.7729f, 0.9077f },
		{ -39.84f, 43.65f, 100.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.771f, 0.8877f },
		{ -39.84f, 48.85f, 100.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.771f, 0.9038f },
		{ -38.69f, 42.5f, 100.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.7729f, 0.8838f },
		{ -8.65f, 42.5f, 100.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.8325f, 0.8838f },
		{ 38.69f, 50.f, 100.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.9263f, 0.9077f },
		{ 39.84f, 48.85f, 100.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.9287f, 0.9038f },
		{ 39.84f, 43.65f, 100.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.9287f, 0.8877f },
		{ 38.69f, 42.5f, 100.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.9263f, 0.8838f },
		{ 8.65f, 42.5f, 100.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.8667f, 0.8838f },
		{ 5.3f, 40.95f, 100.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.8604f, 0.8789f },
		{ -5.3f, 40.95f, 100.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.8394f, 0.8789f },
		{ 3.75f, 37.6f, 100.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.8574f, 0.8687f },
		{ -3.75f, 37.6f, 100.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.8423f, 0.8687f },
		{ 3.75f, -37.6f, 100.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.8574f, 0.6309f },
		{ -3.75f, -37.6f, 100.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.8423f, 0.6309f },
		{ 5.3f, -40.95f, 100.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.8604f, 0.6206f },
		{ -5.3f, -40.95f, 100.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.8394f, 0.6206f },
		{ 8.65f, -42.5f, 100.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.8667f, 0.6157f },
		{ -8.65f, -42.5f, 100.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.8325f, 0.6157f },
		{ 38.69f, -50.f, 100.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.9263f, 0.5918f },
		{ 38.69f, -42.5f, 100.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.9263f, 0.6157f },
		{ 39.84f, -43.65f, 100.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.9287f, 0.6118f },
		{ 39.84f, -48.85f, 100.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.9287f, 0.5957f },
		{ -38.69f, -50.f, 100.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.7729f, 0.5918f },
		{ -38.69f, -42.5f, 100.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.7729f, 0.6157f },
		{ -39.84f, -43.65f, 100.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.771f, 0.6118f },
		{ -39.84f, -48.85f, 100.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.771f, 0.5957f },
	};
	constexpr int32 HBeamTris[324] = { 0, 1, 2, 0, 2, 3, 3, 2, 4, 3, 4, 5, 6, 5, 4, 6, 4, 7, 8, 6, 7, 8, 9, 6, 9, 8, 10, 9, 10, 11, 12, 11, 10, 12, 10, 13, 13, 14, 12, 13, 15, 14, 16, 14, 15, 16, 17, 14, 16, 18, 17, 16, 19, 18, 19, 20, 18, 19, 21, 20, 21, 22, 20, 21, 23, 22, 24, 25, 26, 24, 26, 27, 26, 28, 27, 28, 29, 27, 29, 30, 31, 29, 32, 30, 33, 32, 29, 28, 33, 29, 34, 33, 28, 34, 28, 35, 36, 34, 35, 36, 35, 37, 38, 36, 37, 38, 37, 39, 39, 40, 38, 39, 41, 40, 41, 42, 40, 41, 43, 42, 44, 42, 43, 45, 44, 43, 44, 45, 46, 44, 46, 47, 44, 48, 42, 42, 48, 49, 50, 49, 48, 50, 48, 51, 52, 53, 54, 52, 55, 53, 55, 56, 53, 55, 57, 56, 56, 57, 58, 56, 58, 59, 60, 61, 62, 60, 63, 61, 64, 61, 63, 64, 63, 65, 64, 65, 66, 64, 66, 67, 68, 69, 70, 68, 71, 69, 72, 71, 68, 72, 68, 73, 74, 72, 73, 74, 73, 75, 74, 75, 76, 74, 76, 77, 78, 77, 76, 78, 76, 79, 80, 78, 79, 80, 79, 81, 81, 82, 80, 81, 83, 82, 82, 83, 84, 82, 84, 85, 86, 85, 84, 86, 87, 85, 88, 87, 86, 88, 89, 87, 88, 90, 89, 88, 91, 90, 92, 93, 94, 92, 95, 93, 96, 95, 92, 96, 92, 97, 97, 98, 99, 97, 99, 100, 100, 101, 97, 96, 97, 101, 96, 101, 102, 96, 102, 103, 103, 102, 104, 103, 104, 105, 106, 105, 104, 106, 107, 105, 107, 106, 108, 107, 108, 109, 109, 108, 110, 109, 110, 111, 112, 111, 110, 113, 112, 110, 112, 113, 114, 112, 114, 115, 112, 116, 111, 111, 116, 117, 118, 117, 116, 118, 116, 119 };

	/** The game's SM_Beam_01 (the Cross Beam, LOD 0), read back in game (2026-12-09). */
	constexpr float CrossBeamVerts[120][11] = {
		{ 50.f, -25.96f, -0.f, 1.f, 0.f, 0.f, 0.f, -1.f, 0.f, 2.2676f, 1.f },
		{ 50.f, 25.96f, 100.f, 1.f, 0.f, 0.f, 0.f, -1.f, 0.f, 2.0078f, 0.5f },
		{ 50.f, 25.96f, 0.f, 1.f, 0.f, 0.f, 0.f, -1.f, 0.f, 2.0078f, 1.f },
		{ 50.f, -25.96f, 100.f, 1.f, 0.f, 0.f, 0.f, -1.f, 0.f, 2.2676f, 0.5f },
		{ 43.4f, -27.f, -0.f, 0.26f, -0.969f, 0.f, -0.969f, -0.26f, 0.f, 2.3008f, 0.9995f },
		{ 43.4f, -27.f, 100.f, 0.26f, -0.969f, 0.f, -0.969f, -0.26f, 0.f, 2.3008f, 0.4998f },
		{ 37.9f, -29.2f, 0.f, 0.488f, -0.874f, 0.f, -0.874f, -0.488f, 0.f, 2.3301f, 0.9995f },
		{ 37.9f, -29.2f, 100.f, 0.488f, -0.874f, 0.f, -0.874f, -0.488f, 0.f, 2.3301f, 0.5f },
		{ 32.9f, -32.9f, -0.f, 0.709f, -0.709f, 0.f, -0.709f, -0.709f, 0.f, 2.3613f, 1.f },
		{ 32.9f, -32.9f, 100.f, 0.709f, -0.709f, 0.f, -0.709f, -0.709f, 0.f, 2.3613f, 0.5f },
		{ 29.2f, -37.9f, -0.f, 0.874f, -0.488f, 0.f, -0.488f, -0.874f, 0.f, 2.3926f, 0.9995f },
		{ 29.2f, -37.9f, 100.f, 0.874f, -0.488f, 0.f, -0.488f, -0.874f, 0.f, 2.3926f, 0.4998f },
		{ 27.f, -43.4f, 100.f, 0.969f, -0.26f, 0.f, -0.26f, -0.969f, 0.f, 2.4219f, 0.4998f },
		{ 27.f, -43.4f, -0.f, 0.969f, -0.26f, 0.f, -0.26f, -0.969f, 0.f, 2.4219f, 0.9995f },
		{ 25.96f, -50.f, 100.f, 0.f, -1.f, 0.f, -1.f, 0.f, 0.f, 2.4551f, 0.5f },
		{ 25.96f, -50.f, -0.f, 0.f, -1.f, 0.f, -1.f, 0.f, 0.f, 2.4551f, 1.f },
		{ 25.96f, 50.f, 0.f, 0.f, 1.f, 0.f, 1.f, 0.f, 0.f, 0.2683f, 1.f },
		{ -25.96f, 50.f, 100.f, 0.f, 1.f, 0.f, 1.f, 0.f, 0.f, 0.0088f, 0.5f },
		{ -25.96f, 50.f, 0.f, 0.f, 1.f, 0.f, 1.f, 0.f, 0.f, 0.0088f, 1.f },
		{ 25.96f, 50.f, 100.f, 0.f, 1.f, 0.f, 1.f, 0.f, 0.f, 0.2683f, 0.5f },
		{ 27.f, 43.4f, 0.f, 0.969f, 0.26f, 0.f, 0.26f, -0.969f, 0.f, 0.3018f, 0.9995f },
		{ 27.f, 43.4f, 100.f, 0.969f, 0.26f, 0.f, 0.26f, -0.969f, 0.f, 0.3018f, 0.4998f },
		{ 29.2f, 37.9f, 100.f, 0.874f, 0.488f, 0.f, 0.488f, -0.874f, 0.f, 0.3313f, 0.5f },
		{ 29.2f, 37.9f, 0.f, 0.874f, 0.488f, 0.f, 0.488f, -0.874f, 0.f, 0.3313f, 0.9995f },
		{ 32.9f, 32.9f, 100.f, 0.709f, 0.709f, 0.f, 0.709f, -0.709f, 0.f, 0.3623f, 0.5f },
		{ 32.9f, 32.9f, 0.f, 0.709f, 0.709f, 0.f, 0.709f, -0.709f, 0.f, 0.3623f, 1.f },
		{ 37.9f, 29.2f, 100.f, 0.488f, 0.874f, 0.f, 0.874f, -0.488f, 0.f, 0.3936f, 0.4998f },
		{ 37.9f, 29.2f, 0.f, 0.488f, 0.874f, 0.f, 0.874f, -0.488f, 0.f, 0.3936f, 0.9995f },
		{ 43.4f, 27.f, 0.f, 0.26f, 0.969f, 0.f, 0.969f, -0.26f, 0.f, 0.4231f, 0.9995f },
		{ 43.4f, 27.f, 100.f, 0.26f, 0.969f, 0.f, 0.969f, -0.26f, 0.f, 0.4231f, 0.4998f },
		{ 50.f, 25.96f, 100.f, 1.f, 0.f, 0.f, 0.f, -1.f, 0.f, 0.4565f, 0.5f },
		{ 50.f, 25.96f, 0.f, 1.f, 0.f, 0.f, 0.f, -1.f, 0.f, 0.4565f, 1.f },
		{ 50.f, 25.96f, 0.f, 0.f, 0.f, -1.f, -1.f, 0.f, 0.f, 0.4883f, 0.5981f },
		{ 43.4f, -27.f, -0.f, 0.f, 0.f, -1.f, -1.f, 0.f, 0.f, 0.5205f, 0.8569f },
		{ 50.f, -25.96f, -0.f, 0.f, 0.f, -1.f, -1.f, 0.f, 0.f, 0.4883f, 0.8516f },
		{ 43.4f, 27.f, 0.f, 0.f, 0.f, -1.f, -1.f, 0.f, 0.f, 0.5205f, 0.5933f },
		{ 37.9f, -29.2f, 0.f, 0.f, 0.f, -1.f, -1.f, 0.f, 0.f, 0.5474f, 0.8677f },
		{ 37.9f, 29.2f, 0.f, 0.f, 0.f, -1.f, -1.f, 0.f, 0.f, 0.5474f, 0.5825f },
		{ 32.9f, 32.9f, 0.f, 0.f, 0.f, -1.f, -1.f, 0.f, 0.f, 0.5718f, 0.5645f },
		{ 32.9f, -32.9f, -0.f, 0.f, 0.f, -1.f, -1.f, 0.f, 0.f, 0.5718f, 0.8857f },
		{ -32.9f, 32.9f, 0.f, 0.f, 0.f, -1.f, -1.f, 0.f, 0.f, 0.8931f, 0.5645f },
		{ -29.2f, 37.9f, 0.f, 0.f, 0.f, -1.f, -1.f, 0.f, 0.f, 0.875f, 0.54f },
		{ 29.2f, 37.9f, 0.f, 0.f, 0.f, -1.f, -1.f, 0.f, 0.f, 0.5898f, 0.54f },
		{ -27.f, 43.4f, 0.f, 0.f, 0.f, -1.f, -1.f, 0.f, 0.f, 0.8643f, 0.5132f },
		{ 27.f, 43.4f, 0.f, 0.f, 0.f, -1.f, -1.f, 0.f, 0.f, 0.6006f, 0.5132f },
		{ 25.96f, 50.f, 0.f, 0.f, 0.f, -1.f, -1.f, 0.f, 0.f, 0.6055f, 0.481f },
		{ -25.96f, 50.f, 0.f, 0.f, 0.f, -1.f, -1.f, 0.f, 0.f, 0.8594f, 0.481f },
		{ -32.9f, -32.9f, -0.f, 0.f, 0.f, -1.f, -1.f, 0.f, 0.f, 0.8931f, 0.8857f },
		{ 29.2f, -37.9f, -0.f, 0.f, 0.f, -1.f, -1.f, 0.f, 0.f, 0.5898f, 0.9102f },
		{ -37.9f, -29.2f, -0.f, 0.f, 0.f, -1.f, -1.f, 0.f, 0.f, 0.9175f, 0.8677f },
		{ -29.2f, -37.9f, -0.f, 0.f, 0.f, -1.f, -1.f, 0.f, 0.f, 0.875f, 0.9102f },
		{ -37.9f, 29.2f, 0.f, 0.f, 0.f, -1.f, -1.f, 0.f, 0.f, 0.9175f, 0.5825f },
		{ 27.f, -43.4f, -0.f, 0.f, 0.f, -1.f, -1.f, 0.f, 0.f, 0.6006f, 0.937f },
		{ -43.4f, -27.f, -0.f, 0.f, 0.f, -1.f, -1.f, 0.f, 0.f, 0.9443f, 0.8569f },
		{ -27.f, -43.4f, -0.f, 0.f, 0.f, -1.f, -1.f, 0.f, 0.f, 0.8643f, 0.937f },
		{ -43.4f, 27.f, 0.f, 0.f, 0.f, -1.f, -1.f, 0.f, 0.f, 0.9443f, 0.5933f },
		{ -25.96f, -50.f, -0.f, 0.f, 0.f, -1.f, -1.f, 0.f, 0.f, 0.8594f, 0.9692f },
		{ 25.96f, -50.f, -0.f, 0.f, 0.f, -1.f, -1.f, 0.f, 0.f, 0.6055f, 0.9692f },
		{ -50.f, 25.96f, 0.f, 0.f, 0.f, -1.f, -1.f, 0.f, 0.f, 0.9766f, 0.5981f },
		{ -50.f, -25.96f, -0.f, 0.f, 0.f, -1.f, -1.f, 0.f, 0.f, 0.9766f, 0.8516f },
		{ -27.f, -43.4f, 100.f, 0.f, 0.f, 1.f, -1.f, 0.f, 0.f, 0.8643f, 0.937f },
		{ 25.96f, -50.f, 100.f, 0.f, 0.f, 1.f, -1.f, 0.f, 0.f, 0.6055f, 0.9692f },
		{ -25.96f, -50.f, 100.f, 0.f, 0.f, 1.f, -1.f, 0.f, 0.f, 0.8594f, 0.9692f },
		{ 27.f, -43.4f, 100.f, 0.f, 0.f, 1.f, -1.f, 0.f, 0.f, 0.6006f, 0.937f },
		{ -29.2f, -37.9f, 100.f, 0.f, 0.f, 1.f, -1.f, 0.f, 0.f, 0.875f, 0.9102f },
		{ 29.2f, -37.9f, 100.f, 0.f, 0.f, 1.f, -1.f, 0.f, 0.f, 0.5898f, 0.9102f },
		{ -32.9f, -32.9f, 100.f, 0.f, 0.f, 1.f, -1.f, 0.f, 0.f, 0.8931f, 0.8857f },
		{ 32.9f, -32.9f, 100.f, 0.f, 0.f, 1.f, -1.f, 0.f, 0.f, 0.5718f, 0.8857f },
		{ -32.9f, 32.9f, 100.f, 0.f, 0.f, 1.f, -1.f, 0.f, 0.f, 0.8931f, 0.5645f },
		{ -37.9f, -29.2f, 100.f, 0.f, 0.f, 1.f, -1.f, 0.f, 0.f, 0.9175f, 0.8677f },
		{ -37.9f, 29.2f, 100.f, 0.f, 0.f, 1.f, -1.f, 0.f, 0.f, 0.9175f, 0.5825f },
		{ -43.4f, -27.f, 100.f, 0.f, 0.f, 1.f, -1.f, 0.f, 0.f, 0.9443f, 0.8569f },
		{ -43.4f, 27.f, 100.f, 0.f, 0.f, 1.f, -1.f, 0.f, 0.f, 0.9443f, 0.5933f },
		{ -50.f, 25.96f, 100.f, 0.f, 0.f, 1.f, -1.f, 0.f, 0.f, 0.9766f, 0.5981f },
		{ -50.f, -25.96f, 100.f, 0.f, 0.f, 1.f, -1.f, 0.f, 0.f, 0.9766f, 0.8516f },
		{ 32.9f, 32.9f, 100.f, 0.f, 0.f, 1.f, -1.f, 0.f, 0.f, 0.5718f, 0.5645f },
		{ -29.2f, 37.9f, 100.f, 0.f, 0.f, 1.f, -1.f, 0.f, 0.f, 0.875f, 0.54f },
		{ 37.9f, 29.2f, 100.f, 0.f, 0.f, 1.f, -1.f, 0.f, 0.f, 0.5474f, 0.5825f },
		{ 29.2f, 37.9f, 100.f, 0.f, 0.f, 1.f, -1.f, 0.f, 0.f, 0.5898f, 0.54f },
		{ 37.9f, -29.2f, 100.f, 0.f, 0.f, 1.f, -1.f, 0.f, 0.f, 0.5474f, 0.8677f },
		{ -27.f, 43.4f, 100.f, 0.f, 0.f, 1.f, -1.f, 0.f, 0.f, 0.8643f, 0.5132f },
		{ 43.4f, -27.f, 100.f, 0.f, 0.f, 1.f, -1.f, 0.f, 0.f, 0.5205f, 0.8569f },
		{ 27.f, 43.4f, 100.f, 0.f, 0.f, 1.f, -1.f, 0.f, 0.f, 0.6006f, 0.5132f },
		{ 43.4f, 27.f, 100.f, 0.f, 0.f, 1.f, -1.f, 0.f, 0.f, 0.5205f, 0.5933f },
		{ 25.96f, 50.f, 100.f, 0.f, 0.f, 1.f, -1.f, 0.f, 0.f, 0.6055f, 0.481f },
		{ -25.96f, 50.f, 100.f, 0.f, 0.f, 1.f, -1.f, 0.f, 0.f, 0.8594f, 0.481f },
		{ 50.f, 25.96f, 100.f, 0.f, 0.f, 1.f, -1.f, 0.f, 0.f, 0.4883f, 0.5981f },
		{ 50.f, -25.96f, 100.f, 0.f, 0.f, 1.f, -1.f, 0.f, 0.f, 0.4883f, 0.8516f },
		{ -43.4f, -27.f, -0.f, -0.26f, -0.969f, 0.f, -0.969f, 0.26f, 0.f, 2.4219f, 0.9995f },
		{ -50.f, -25.96f, -0.f, -1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 2.4551f, 1.f },
		{ -50.f, -25.96f, 100.f, -1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 2.4551f, 0.5f },
		{ -43.4f, -27.f, 100.f, -0.26f, -0.969f, 0.f, -0.969f, 0.26f, 0.f, 2.4219f, 0.4998f },
		{ -37.9f, -29.2f, -0.f, -0.488f, -0.874f, 0.f, -0.874f, 0.488f, 0.f, 2.3926f, 0.9995f },
		{ -37.9f, -29.2f, 100.f, -0.488f, -0.874f, 0.f, -0.874f, 0.488f, 0.f, 2.3926f, 0.4998f },
		{ -32.9f, -32.9f, -0.f, -0.709f, -0.709f, 0.f, -0.709f, 0.709f, 0.f, 2.3613f, 1.f },
		{ -32.9f, -32.9f, 100.f, -0.709f, -0.709f, 0.f, -0.709f, 0.709f, 0.f, 2.3613f, 0.5f },
		{ -29.2f, -37.9f, 100.f, -0.874f, -0.488f, 0.f, -0.488f, 0.874f, 0.f, 2.3301f, 0.5f },
		{ -29.2f, -37.9f, -0.f, -0.874f, -0.488f, 0.f, -0.488f, 0.874f, 0.f, 2.3301f, 0.9995f },
		{ -27.f, -43.4f, 100.f, -0.969f, -0.26f, 0.f, -0.26f, 0.969f, 0.f, 2.3008f, 0.4998f },
		{ -27.f, -43.4f, -0.f, -0.969f, -0.26f, 0.f, -0.26f, 0.969f, 0.f, 2.3008f, 0.9995f },
		{ -25.96f, -50.f, 100.f, 0.f, -1.f, 0.f, -1.f, 0.f, 0.f, 2.2676f, 0.5f },
		{ -25.96f, -50.f, -0.f, 0.f, -1.f, 0.f, -1.f, 0.f, 0.f, 2.2676f, 1.f },
		{ 25.96f, -50.f, -0.f, 0.f, -1.f, 0.f, -1.f, 0.f, 0.f, 2.0078f, 1.f },
		{ 25.96f, -50.f, 100.f, 0.f, -1.f, 0.f, -1.f, 0.f, 0.f, 2.0078f, 0.5f },
		{ -50.f, -25.96f, -0.f, -1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 2.0078f, 1.f },
		{ -50.f, 25.96f, 100.f, -1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 2.2676f, 0.5f },
		{ -50.f, -25.96f, 100.f, -1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 2.0078f, 0.5f },
		{ -50.f, 25.96f, 0.f, -1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 2.2676f, 1.f },
		{ -43.4f, 27.f, 0.f, -0.26f, 0.969f, 0.f, 0.969f, 0.26f, 0.f, 2.3008f, 0.9995f },
		{ -43.4f, 27.f, 100.f, -0.26f, 0.969f, 0.f, 0.969f, 0.26f, 0.f, 2.3008f, 0.4998f },
		{ -37.9f, 29.2f, 100.f, -0.488f, 0.874f, 0.f, 0.874f, 0.488f, 0.f, 2.3301f, 0.5f },
		{ -37.9f, 29.2f, 0.f, -0.488f, 0.874f, 0.f, 0.874f, 0.488f, 0.f, 2.3301f, 0.9995f },
		{ -32.9f, 32.9f, 0.f, -0.709f, 0.709f, 0.f, 0.709f, 0.709f, 0.f, 2.3613f, 1.f },
		{ -32.9f, 32.9f, 100.f, -0.709f, 0.709f, 0.f, 0.709f, 0.709f, 0.f, 2.3613f, 0.5f },
		{ -29.2f, 37.9f, 100.f, -0.874f, 0.488f, 0.f, 0.488f, 0.874f, 0.f, 2.3926f, 0.4998f },
		{ -29.2f, 37.9f, 0.f, -0.874f, 0.488f, 0.f, 0.488f, 0.874f, 0.f, 2.3926f, 0.9995f },
		{ -27.f, 43.4f, 0.f, -0.969f, 0.26f, 0.f, 0.26f, 0.969f, 0.f, 2.4219f, 0.9995f },
		{ -27.f, 43.4f, 100.f, -0.969f, 0.26f, 0.f, 0.26f, 0.969f, 0.f, 2.4219f, 0.4998f },
		{ -25.96f, 50.f, 100.f, 0.f, 1.f, 0.f, 1.f, 0.f, 0.f, 2.4551f, 0.5f },
		{ -25.96f, 50.f, 0.f, 0.f, 1.f, 0.f, 1.f, 0.f, 0.f, 2.4551f, 1.f },
	};
	constexpr int32 CrossBeamTris[324] = { 0, 1, 2, 0, 3, 1, 3, 0, 4, 3, 4, 5, 5, 4, 6, 5, 6, 7, 7, 6, 8, 7, 8, 9, 9, 8, 10, 9, 10, 11, 10, 12, 11, 10, 13, 12, 13, 14, 12, 13, 15, 14, 16, 17, 18, 16, 19, 17, 19, 16, 20, 19, 20, 21, 22, 21, 20, 22, 20, 23, 24, 22, 23, 24, 23, 25, 25, 26, 24, 25, 27, 26, 26, 27, 28, 26, 28, 29, 28, 30, 29, 28, 31, 30, 32, 33, 34, 32, 35, 33, 35, 36, 33, 35, 37, 36, 36, 37, 38, 36, 38, 39, 39, 38, 40, 38, 41, 40, 38, 42, 41, 42, 43, 41, 42, 44, 43, 43, 44, 45, 43, 45, 46, 39, 40, 47, 48, 39, 47, 40, 49, 47, 48, 47, 50, 40, 51, 49, 52, 48, 50, 51, 53, 49, 52, 50, 54, 51, 55, 53, 56, 52, 54, 56, 57, 52, 53, 55, 58, 53, 58, 59, 60, 61, 62, 60, 63, 61, 64, 63, 60, 64, 65, 63, 66, 65, 64, 66, 67, 65, 68, 67, 66, 69, 68, 66, 69, 70, 68, 71, 70, 69, 71, 72, 70, 71, 73, 72, 71, 74, 73, 68, 75, 67, 76, 75, 68, 67, 75, 77, 76, 78, 75, 67, 77, 79, 80, 78, 76, 81, 79, 77, 80, 82, 78, 81, 77, 83, 80, 84, 82, 80, 85, 84, 81, 83, 86, 81, 86, 87, 88, 89, 90, 88, 90, 91, 92, 88, 91, 92, 91, 93, 94, 92, 93, 94, 93, 95, 96, 94, 95, 96, 97, 94, 98, 97, 96, 98, 99, 97, 100, 99, 98, 100, 101, 99, 102, 101, 100, 102, 100, 103, 104, 105, 106, 104, 107, 105, 105, 107, 108, 105, 108, 109, 110, 109, 108, 110, 108, 111, 110, 111, 112, 110, 112, 113, 112, 114, 113, 112, 115, 114, 114, 115, 116, 114, 116, 117, 116, 118, 117, 116, 119, 118 };

	/** The game's SM_Beam_02 (the Metal Beam, LOD 0), read back in game (2026-12-09). */
	constexpr float MetalBeamVerts[67][11] = {
		{ -39.83f, 41.85f, 0.f, 0.f, 0.f, -1.f, 0.f, -1.f, 0.f, 1.6172f, 0.0276f },
		{ 29.94f, 32.13f, 0.f, 0.f, 0.f, -1.f, 0.f, -1.f, 0.f, 1.6387f, 0.1842f },
		{ 39.83f, 41.85f, 0.f, 0.f, 0.f, -1.f, 0.f, -1.f, 0.f, 1.6172f, 0.2064f },
		{ -39.83f, 50.f, 400.f, 0.f, 1.f, 0.f, -1.f, 0.f, 0.f, 0.4167f, 0.9902f },
		{ -39.83f, 50.f, 0.f, 0.f, 1.f, 0.f, -1.f, 0.f, 0.f, 0.4167f, 0.0922f },
		{ 39.83f, 50.f, 400.f, 0.f, 1.f, 0.f, -1.f, 0.f, 0.f, 0.2379f, 0.9902f },
		{ 39.83f, 50.f, 0.f, 0.f, 1.f, 0.f, -1.f, 0.f, 0.f, 0.2379f, 0.0922f },
		{ 39.83f, -50.f, 400.f, 0.f, -1.f, 0.f, -1.f, 0.f, 0.f, 1.2373f, 0.9902f },
		{ -39.83f, -50.f, 0.f, 0.f, -1.f, 0.f, -1.f, 0.f, 0.f, 1.416f, 0.0922f },
		{ -39.83f, -50.f, 400.f, 0.f, -1.f, 0.f, -1.f, 0.f, 0.f, 1.416f, 0.9902f },
		{ 39.83f, -50.f, 0.f, 0.f, -1.f, 0.f, -1.f, 0.f, 0.f, 1.2373f, 0.0922f },
		{ 29.94f, 32.13f, 400.f, 1.f, 0.f, 0.f, 0.f, -1.f, 0.f, 0.4355f, 0.0922f },
		{ 29.94f, -32.13f, 0.f, 1.f, 0.f, 0.f, 0.f, -1.f, 0.f, 0.5796f, 0.9902f },
		{ 29.94f, -32.13f, 400.f, 1.f, 0.f, 0.f, 0.f, -1.f, 0.f, 0.5796f, 0.0922f },
		{ 29.94f, 32.13f, 0.f, 1.f, 0.f, 0.f, 0.f, -1.f, 0.f, 0.4355f, 0.9902f },
		{ -29.94f, -32.13f, 400.f, -1.f, 0.f, 0.f, 0.f, -1.f, 0.f, 1.5791f, 0.0922f },
		{ -29.94f, 32.13f, 0.f, -1.f, 0.f, 0.f, 0.f, -1.f, 0.f, 1.4355f, 0.9902f },
		{ -29.94f, 32.13f, 400.f, -1.f, 0.f, 0.f, 0.f, -1.f, 0.f, 1.4355f, 0.0922f },
		{ -29.94f, -32.13f, 0.f, -1.f, 0.f, 0.f, 0.f, -1.f, 0.f, 1.5791f, 0.9902f },
		{ 29.94f, -32.13f, 400.f, 0.701f, 0.717f, 0.f, -0.717f, 0.701f, 0.f, 0.9219f, 0.9902f },
		{ 29.94f, -32.13f, 0.f, 0.701f, 0.717f, 0.f, -0.717f, 0.701f, 0.f, 0.9219f, 0.0922f },
		{ 39.83f, -41.85f, 400.f, 0.874f, 0.48f, 0.f, -0.48f, 0.874f, 0.f, 0.8906f, 0.9902f },
		{ 39.83f, -41.85f, 0.f, 0.874f, 0.48f, 0.f, -0.48f, 0.874f, 0.f, 0.8906f, 0.0922f },
		{ 39.83f, -50.f, 400.f, 1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.8726f, 0.9902f },
		{ 39.83f, -50.f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.8726f, 0.0922f },
		{ -29.94f, -32.13f, 0.f, -0.701f, 0.717f, 0.f, 0.717f, 0.701f, 0.f, 1.9219f, 0.0922f },
		{ -29.94f, -32.13f, 400.f, -0.701f, 0.717f, 0.f, 0.717f, 0.701f, 0.f, 1.9219f, 0.9902f },
		{ -39.83f, -41.85f, 400.f, -0.874f, 0.48f, 0.f, 0.48f, 0.874f, 0.f, 1.8906f, 0.9902f },
		{ -39.83f, -41.85f, 0.f, -0.874f, 0.48f, 0.f, 0.48f, 0.874f, 0.f, 1.8906f, 0.0922f },
		{ -39.83f, -50.f, 400.f, -1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 1.8721f, 0.9902f },
		{ -39.83f, -50.f, 0.f, -1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 1.8721f, 0.0922f },
		{ -39.83f, 50.f, 400.f, 0.f, 0.f, 1.f, 0.f, -1.f, 0.f, 0.5986f, 0.0276f },
		{ 39.83f, 50.f, 400.f, 0.f, 0.f, 1.f, 0.f, -1.f, 0.f, 0.5986f, 0.2064f },
		{ -39.83f, 41.85f, 400.f, 0.f, 0.f, 1.f, 0.f, -1.f, 0.f, 0.6172f, 0.0276f },
		{ 39.83f, 41.85f, 400.f, 0.f, 0.f, 1.f, 0.f, -1.f, 0.f, 0.6172f, 0.2064f },
		{ -29.94f, 32.13f, 400.f, 0.f, 0.f, 1.f, 0.f, -1.f, 0.f, 0.6387f, 0.0498f },
		{ 29.94f, 32.13f, 400.f, 0.f, 0.f, 1.f, 0.f, -1.f, 0.f, 0.6387f, 0.1842f },
		{ -29.94f, -32.13f, 400.f, 0.f, 0.f, 1.f, 0.f, -1.f, 0.f, 0.7832f, 0.0498f },
		{ 29.94f, -32.13f, 400.f, 0.f, 0.f, 1.f, 0.f, -1.f, 0.f, 0.7832f, 0.1842f },
		{ 39.83f, -41.85f, 400.f, 0.f, 0.f, 1.f, 0.f, -1.f, 0.f, 0.8052f, 0.2064f },
		{ -39.83f, -41.85f, 400.f, 0.f, 0.f, 1.f, 0.f, -1.f, 0.f, 0.8052f, 0.0276f },
		{ -39.83f, -50.f, 400.f, 0.f, 0.f, 1.f, 0.f, -1.f, 0.f, 0.8232f, 0.0276f },
		{ 39.83f, -50.f, 400.f, 0.f, 0.f, 1.f, 0.f, -1.f, 0.f, 0.8232f, 0.2064f },
		{ 39.83f, 50.f, 0.f, 0.f, 0.f, -1.f, 0.f, -1.f, 0.f, 1.5986f, 0.2064f },
		{ -39.83f, 50.f, 0.f, 0.f, 0.f, -1.f, 0.f, -1.f, 0.f, 1.5986f, 0.0276f },
		{ -39.83f, 41.85f, 0.f, 0.f, 0.f, -1.f, 0.f, -1.f, 0.f, 1.6172f, 0.0276f },
		{ 39.83f, 41.85f, 0.f, 0.f, 0.f, -1.f, 0.f, -1.f, 0.f, 1.6172f, 0.2064f },
		{ 29.94f, 32.13f, 0.f, 0.f, 0.f, -1.f, 0.f, -1.f, 0.f, 1.6387f, 0.1842f },
		{ -29.94f, 32.13f, 0.f, 0.f, 0.f, -1.f, 0.f, -1.f, 0.f, 1.6387f, 0.0498f },
		{ -29.94f, -32.13f, 0.f, 0.f, 0.f, -1.f, 0.f, -1.f, 0.f, 1.7832f, 0.0498f },
		{ 29.94f, -32.13f, 0.f, 0.f, 0.f, -1.f, 0.f, -1.f, 0.f, 1.7832f, 0.1842f },
		{ 39.83f, -41.85f, 0.f, 0.f, 0.f, -1.f, 0.f, -1.f, 0.f, 1.8047f, 0.2064f },
		{ -39.83f, -41.85f, 0.f, 0.f, 0.f, -1.f, 0.f, -1.f, 0.f, 1.8047f, 0.0276f },
		{ -39.83f, -50.f, 0.f, 0.f, 0.f, -1.f, 0.f, -1.f, 0.f, 1.8232f, 0.0276f },
		{ 39.83f, -50.f, 0.f, 0.f, 0.f, -1.f, 0.f, -1.f, 0.f, 1.8232f, 0.2064f },
		{ 39.83f, 50.f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.9902f, 0.0922f },
		{ 39.83f, 41.85f, 400.f, 0.874f, -0.48f, 0.f, 0.48f, 0.874f, 0.f, 0.9722f, 0.9902f },
		{ 39.83f, 50.f, 400.f, 1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.9902f, 0.9902f },
		{ 39.83f, 41.85f, 0.f, 0.874f, -0.48f, 0.f, 0.48f, 0.874f, 0.f, 0.9722f, 0.0922f },
		{ 29.94f, 32.13f, 400.f, 0.701f, -0.717f, 0.f, 0.717f, 0.701f, 0.f, 0.9409f, 0.9902f },
		{ 29.94f, 32.13f, 0.f, 0.701f, -0.717f, 0.f, 0.717f, 0.701f, 0.f, 0.9409f, 0.0922f },
		{ -39.83f, 50.f, 400.f, -1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 1.9902f, 0.9902f },
		{ -39.83f, 41.85f, 0.f, -0.874f, -0.48f, 0.f, -0.48f, 0.874f, 0.f, 1.9717f, 0.0922f },
		{ -39.83f, 50.f, 0.f, -1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 1.9902f, 0.0922f },
		{ -39.83f, 41.85f, 400.f, -0.874f, -0.48f, 0.f, -0.48f, 0.874f, 0.f, 1.9717f, 0.9902f },
		{ -29.94f, 32.13f, 400.f, -0.701f, -0.717f, 0.f, -0.717f, 0.701f, 0.f, 1.9404f, 0.9902f },
		{ -29.94f, 32.13f, 0.f, -0.701f, -0.717f, 0.f, -0.717f, 0.701f, 0.f, 1.9404f, 0.0922f },
	};
	constexpr int32 MetalBeamTris[132] = { 0, 1, 2, 3, 4, 5, 5, 4, 6, 7, 8, 9, 8, 7, 10, 11, 12, 13, 12, 11, 14, 15, 16, 17, 16, 15, 18, 19, 20, 21, 21, 20, 22, 21, 22, 23, 23, 22, 24, 25, 26, 27, 27, 28, 25, 28, 27, 29, 29, 30, 28, 31, 32, 33, 34, 33, 32, 33, 34, 35, 35, 34, 36, 37, 35, 36, 38, 37, 36, 39, 37, 38, 37, 39, 40, 40, 39, 41, 42, 41, 39, 43, 44, 45, 43, 45, 46, 47, 45, 48, 47, 48, 49, 47, 49, 50, 49, 51, 50, 51, 49, 52, 51, 52, 53, 51, 53, 54, 55, 56, 57, 56, 55, 58, 56, 58, 59, 59, 58, 60, 61, 62, 63, 64, 62, 61, 65, 62, 64, 62, 65, 66 };

	/** The game beam meshes kept in the mod (when reading back fails, and on dedicated servers). */
	bool PaintedBeamFallback(const UStaticMesh* Mesh, FRMBeamRawMesh& Out)
	{
		auto Copy = [&Out](const float (*Verts)[11], int32 NumVerts, const int32* Tris, int32 NumTris)
		{
			for (int32 I = 0; I < NumVerts; ++I)
			{
				const float* V = Verts[I];
				Out.Verts.Add(FVector(V[0], V[1], V[2]));
				Out.Normals.Add(FVector(V[3], V[4], V[5]));
				Out.Tangents.Add(FVector(V[6], V[7], V[8]));
				Out.UVs.Add(FVector2D(V[9], V[10]));
			}
			Out.Tris.Append(Tris, NumTris);
			return true;
		};
		if (!Mesh)
		{
			return false;
		}
		if (Mesh->GetName().Equals(TEXT("SM_BeamPainted_01")))
		{
			return Copy(PaintedBeamVerts, UE_ARRAY_COUNT(PaintedBeamVerts), PaintedBeamTris, UE_ARRAY_COUNT(PaintedBeamTris));
		}
		if (Mesh->GetName().Equals(TEXT("SM_Beam_04")))
		{
			return Copy(HBeamVerts, UE_ARRAY_COUNT(HBeamVerts), HBeamTris, UE_ARRAY_COUNT(HBeamTris));
		}
		if (Mesh->GetName().Equals(TEXT("SM_Beam_01")))
		{
			return Copy(CrossBeamVerts, UE_ARRAY_COUNT(CrossBeamVerts), CrossBeamTris, UE_ARRAY_COUNT(CrossBeamTris));
		}
		if (Mesh->GetName().Equals(TEXT("SM_Beam_02")))
		{
			return Copy(MetalBeamVerts, UE_ARRAY_COUNT(MetalBeamVerts), MetalBeamTris, UE_ARRAY_COUNT(MetalBeamTris));
		}
		return false;
	}
}

const FRMGameBeamMesh& ARMBuildableCurvedBeam::GetGameBeamMesh(TSubclassOf<ARMBuildableCurvedBeam> BeamClass)
{
	static TMap<UClass*, FRMGameBeamMesh> Cache;
	if (const FRMGameBeamMesh* Found = Cache.Find(BeamClass.Get()))
	{
		return *Found;
	}
	FRMGameBeamMesh& Out = Cache.Add(BeamClass.Get());
	const ARMBuildableCurvedBeam* CDO = BeamClass ? BeamClass->GetDefaultObject<ARMBuildableCurvedBeam>() : nullptr;

	// The game's beams are lightweight buildables: their mesh and how it lies in the actor are in the class's
	// instance data. The game beam runs along its actor's X; its up is the actor's Z.
	UStaticMesh* Mesh = nullptr;
	FTransform Rel = FTransform::Identity;
	bool bHaveRel = false;
	if (const AFGBuildable* Game = CDO && CDO->mGameBeamClass ? CDO->mGameBeamClass->GetDefaultObject<AFGBuildable>() : nullptr)
	{
		if (UAbstractInstanceDataObject* Data = Game->GetLightweightInstanceData())
		{
			for (const FInstanceData& I : Data->GetInstanceData())
			{
				if (I.StaticMesh)
				{
					Mesh = I.StaticMesh;
					Rel = I.RelativeTransform;
					bHaveRel = true;
					if (I.OverridenMaterials.Num() > 0 && I.OverridenMaterials[0])
					{
						Out.Material = I.OverridenMaterials[0];
					}
					break;
				}
			}
		}
	}
	if (!Mesh)
	{
		Mesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Game/FactoryGame/Buildable/Building/Pillars/Mesh/SM_BeamPainted_01.SM_BeamPainted_01"));
	}
	if (!Mesh)
	{
		UE_LOG(LogRoadMaker, Warning, TEXT("Curved beam: no game beam mesh found"));
		return Out;
	}
	Mesh->AddToRoot(); // shared by every curved beam, kept for good
	if (!Out.Material)
	{
		Out.Material = Mesh->GetMaterial(0);
	}

	// Mesh axis along the beam (and which way), the mesh's up, its scale.
	const FQuat ToMesh = Rel.GetRotation().Inverse();
	const FVector AlongMesh = bHaveRel ? ToMesh.RotateVector(FVector::ForwardVector) : FVector(0, 0, 1);
	const FVector UpMesh = bHaveRel ? ToMesh.RotateVector(FVector::UpVector) : FVector(0, 1, 0);
	const FVector Scale = Rel.GetScale3D().GetAbs();
	const FVector AbsAlong = AlongMesh.GetAbs();
	const int32 F = AbsAlong.X >= AbsAlong.Y && AbsAlong.X >= AbsAlong.Z ? 0 : (AbsAlong.Y >= AbsAlong.Z ? 1 : 2);
	const int32 R = AcrossRight[F];
	const int32 U = AcrossUp[F];
	const float Sign = AlongMesh[F] >= 0.f ? 1.f : -1.f;
	const FBox Box = Mesh->GetBoundingBox();
	const float L = FMath::Max(Box.Max[F] - Box.Min[F], 1.f);
	// Across: (right, up) = mesh (R, U) scaled and centred, mirrored if the mesh runs backwards (keeps it right
	// handed), then turned so the mesh's up is the beam's up.
	const float Mirror = Sign;
	const FVector2D Centre(Box.GetCenter()[R] * Scale[R], Box.GetCenter()[U] * Scale[U]);
	const float Theta = FMath::Atan2(UpMesh[R] * Mirror, UpMesh[U]);
	const float CosT = FMath::Cos(Theta), SinT = FMath::Sin(Theta);
	auto Turn = [&](float X, float Y) { return FVector2D(X * CosT - Y * SinT, X * SinT + Y * CosT); };
	auto AcrossPos = [&](const FVector& V) { return Turn((V[R] * Scale[R] - Centre.X) * Mirror, V[U] * Scale[U] - Centre.Y); };
	auto AcrossDir = [&](const FVector& V) { return Turn(V[R] * Mirror, V[U]).GetSafeNormal(); };
	auto AlongOf = [&](const FVector& V) { return Sign > 0.f ? V[F] - Box.Min[F] : Box.Max[F] - V[F]; };

	// The mesh's vertices: copied in the editor (asset script), or read now if the game keeps them, or a box.
	FRMBeamRawMesh Raw;
	if (CDO && CDO->mBakedVertices.Num() > 0 && CDO->mBakedTriangles.Num() > 0
		&& CDO->mBakedNormals.Num() == CDO->mBakedVertices.Num() && CDO->mBakedUVs.Num() == CDO->mBakedVertices.Num())
	{
		Raw.Verts = CDO->mBakedVertices;
		Raw.Tris = CDO->mBakedTriangles;
		Raw.Normals = CDO->mBakedNormals;
		Raw.UVs = CDO->mBakedUVs;
		Raw.Tangents = CDO->mBakedTangents;
		Out.Source = TEXT("copied in the editor");
	}
	else if (Mesh->bAllowCPUAccess)
	{
		TArray<FProcMeshTangent> Tangents;
		UKismetProceduralMeshLibrary::GetSectionFromStaticMesh(Mesh, 0, 0, Raw.Verts, Raw.Tris, Raw.Normals, Raw.UVs, Tangents);
		for (const FProcMeshTangent& T : Tangents)
		{
			Raw.Tangents.Add(T.TangentX);
		}
		Out.Source = TEXT("read from the mesh");
	}
	else if (ReadMeshFromGPU(Mesh, Raw))
	{
		Out.Source = TEXT("read back from the graphics card");
	}
	else if (PaintedBeamFallback(Mesh, Raw))
	{
		Out.Source = TEXT("copy kept in the mod");
	}

	// Ring (side faces) and caps from the raw mesh. Every side vertex must be at one end or the other.
	auto Extract = [&](const FRMBeamRawMesh& M) -> bool
	{
		Out.Ring.Reset();
		Out.SideTris.Reset();
		Out.CapVerts.Reset();
		Out.StartCapTris.Reset();
		Out.EndCapTris.Reset();
		const int32 NV = M.Verts.Num();
		if (NV == 0 || M.Normals.Num() != NV || M.UVs.Num() != NV)
		{
			return false;
		}
		TArray<int32> RingOf;
		RingOf.Init(INDEX_NONE, NV);
		TArray<uint8> AtEnd; // 0 start, 1 end
		AtEnd.Init(0, NV);
		auto IsSide = [&](int32 V) { return FMath::Abs(M.Normals[V].GetSafeNormal()[F]) < 0.5f; };
		for (int32 V = 0; V < NV; ++V)
		{
			const float A = AlongOf(M.Verts[V]);
			AtEnd[V] = A > L * 0.5f ? 1 : 0;
			if (IsSide(V) && FMath::Min(A, L - A) > 1.f)
			{
				return false; // a ring in the middle of the mesh: not handled
			}
		}
		// Start ring.
		for (int32 V = 0; V < NV; ++V)
		{
			if (IsSide(V) && AtEnd[V] == 0)
			{
				FRMGameBeamMesh::FRingVert E;
				E.Pos = AcrossPos(M.Verts[V]);
				E.Normal = AcrossDir(M.Normals[V]);
				E.UV = M.UVs[V];
				E.UVPerCm = FVector2D::ZeroVector;
				const FVector T = M.Tangents.IsValidIndex(V) ? M.Tangents[V] : FVector::ZeroVector;
				const FVector2D TA = Turn(T[R] * Mirror, T[U]);
				E.Tangent = T.IsNearlyZero() ? FVector(0, 0, 1) : FVector(TA.X, TA.Y, T[F] * Sign).GetSafeNormal();
				RingOf[V] = Out.Ring.Add(E);
			}
		}
		// End vertices: the start vertex in the same place with the same normal (the nearest UV).
		TArray<bool> HasPartner;
		HasPartner.Init(false, Out.Ring.Num());
		for (int32 V = 0; V < NV; ++V)
		{
			if (!IsSide(V) || AtEnd[V] == 0)
			{
				continue;
			}
			const FVector2D P = AcrossPos(M.Verts[V]);
			const FVector2D N = AcrossDir(M.Normals[V]);
			int32 Best = INDEX_NONE;
			float BestUV = TNumericLimits<float>::Max();
			for (int32 S = 0; S < NV; ++S)
			{
				if (RingOf[S] == INDEX_NONE || AtEnd[S] != 0)
				{
					continue;
				}
				const FRMGameBeamMesh::FRingVert& E = Out.Ring[RingOf[S]];
				if (FVector2D::Distance(E.Pos, P) < 0.5f && FVector2D::DotProduct(E.Normal, N) > 0.99f)
				{
					const float D = FVector2D::Distance(E.UV, M.UVs[V]);
					if (D < BestUV)
					{
						BestUV = D;
						Best = RingOf[S];
					}
				}
			}
			if (Best == INDEX_NONE)
			{
				return false;
			}
			RingOf[V] = Best;
			if (!HasPartner[Best])
			{
				HasPartner[Best] = true;
				Out.Ring[Best].UVPerCm = (M.UVs[V] - Out.Ring[Best].UV) / L;
			}
		}
		// Triangles.
		for (int32 T = 0; T + 2 < M.Tris.Num(); T += 3)
		{
			const int32 V0 = M.Tris[T], V1 = M.Tris[T + 1], V2 = M.Tris[T + 2];
			if (!M.Verts.IsValidIndex(V0) || !M.Verts.IsValidIndex(V1) || !M.Verts.IsValidIndex(V2))
			{
				continue;
			}
			const bool bSide = IsSide(V0) && IsSide(V1) && IsSide(V2);
			if (bSide)
			{
				for (int32 V : { V0, V1, V2 })
				{
					Out.SideTris.Add(FIntPoint(RingOf[V], AtEnd[V]));
				}
			}
			else if (!IsSide(V0) && !IsSide(V1) && !IsSide(V2))
			{
				TArray<int32>& Cap = AtEnd[V0] ? Out.EndCapTris : Out.StartCapTris;
				for (int32 V : { V0, V1, V2 })
				{
					FRMGameBeamMesh::FCapVert C;
					C.Pos = AcrossPos(M.Verts[V]);
					C.UV = M.UVs[V];
					Cap.Add(Out.CapVerts.Add(C));
				}
			}
		}
		return Out.IsValid();
	};

	if (!Extract(Raw))
	{
		if (Raw.Verts.Num() > 0 && Raw.Tris.Num() >= 3 && Raw.Normals.Num() == Raw.Verts.Num() && Raw.UVs.Num() == Raw.Verts.Num())
		{
			// Its shape changes along a piece: bent piece by piece, every point (BuildMesh).
			for (int32 V = 0; V < Raw.Verts.Num(); ++V)
			{
				FRMGameBeamMesh::FTileVert TV;
				TV.Pos = AcrossPos(Raw.Verts[V]);
				TV.Along = AlongOf(Raw.Verts[V]);
				const FVector& N = Raw.Normals[V];
				const FVector2D NA = Turn(N[R] * Mirror, N[U]);
				TV.Normal = FVector(NA.X, NA.Y, N[F] * Sign).GetSafeNormal();
				const FVector Tn = Raw.Tangents.IsValidIndex(V) ? Raw.Tangents[V] : FVector::ZeroVector;
				const FVector2D TA = Turn(Tn[R] * Mirror, Tn[U]);
				TV.Tangent = Tn.IsNearlyZero() ? FVector(0, 0, 1) : FVector(TA.X, TA.Y, Tn[F] * Sign).GetSafeNormal();
				TV.UV = Raw.UVs[V];
				Out.TileVerts.Add(TV);
			}
			for (int32 T : Raw.Tris)
			{
				Out.TileTris.Add(T);
			}
			// Which triangles are the piece's end faces (facing straight along it, at its start or its end).
			for (int32 T = 0; T + 2 < Out.TileTris.Num(); T += 3)
			{
				uint8 Cap = 0;
				const FRMGameBeamMesh::FTileVert* V[3] = { &Out.TileVerts[Out.TileTris[T]], &Out.TileVerts[Out.TileTris[T + 1]], &Out.TileVerts[Out.TileTris[T + 2]] };
				if (V[0]->Normal.Z < -0.9f && V[1]->Normal.Z < -0.9f && V[2]->Normal.Z < -0.9f
					&& FMath::Max3(V[0]->Along, V[1]->Along, V[2]->Along) < 1.f)
				{
					Cap = 1; // start
				}
				else if (V[0]->Normal.Z > 0.9f && V[1]->Normal.Z > 0.9f && V[2]->Normal.Z > 0.9f
					&& FMath::Min3(V[0]->Along, V[1]->Along, V[2]->Along) > L - 1.f)
				{
					Cap = 2; // end
				}
				Out.TileTriCap.Add(Cap);
			}
			Out.Source += TEXT(", bent piece by piece");
		}
		else
		{
			if (Raw.Verts.Num() > 0)
			{
				UE_LOG(LogRoadMaker, Warning, TEXT("Curved beam: the mesh's shape (%s, %d vertices) can't be used, using a plain box"), *Out.Source, Raw.Verts.Num());
			}
			FRMBeamRawMesh BoxMesh;
			MakeBox(Box, F, BoxMesh);
			Out.Source = TEXT("plain box");
			Extract(BoxMesh);
		}
	}
	FVector2D Half(0.f, 0.f);
	for (const FRMGameBeamMesh::FRingVert& E : Out.Ring)
	{
		Half.X = FMath::Max(Half.X, FMath::Abs(E.Pos.X));
		Half.Y = FMath::Max(Half.Y, FMath::Abs(E.Pos.Y));
	}
	for (const FRMGameBeamMesh::FTileVert& E : Out.TileVerts)
	{
		Half.X = FMath::Max(Half.X, FMath::Abs(E.Pos.X));
		Half.Y = FMath::Max(Half.Y, FMath::Abs(E.Pos.Y));
	}
	Out.HalfSection = Half;
	Out.TileLength = L;

	UE_LOG(LogRoadMaker, Log, TEXT("Curved beam: %s (%s), material %s: along mesh axis %d (%s), turned %.0f deg, %.0f x %.0f cm, %d ring vertices, %d side and %d + %d cap triangles"),
		*Mesh->GetPathName(), *Out.Source, *GetPathNameSafe(Out.Material), F, Sign > 0.f ? TEXT("+") : TEXT("-"),
		FMath::RadiansToDegrees(Theta), Half.X * 2.f, Half.Y * 2.f, Out.Ring.Num(), Out.SideTris.Num() / 3,
		Out.StartCapTris.Num() / 3, Out.EndCapTris.Num() / 3);
	return Out;
}

// ---------------------------------------------------------------------------------------------------------------------
// The mesh
// ---------------------------------------------------------------------------------------------------------------------

void ARMBuildableCurvedBeam::KeepNeededFrames(TArray<FRMFrame>& Frames, float MaxTurnDeg, float MaxRollDeg, float MaxGap)
{
	if (Frames.Num() < 3)
	{
		return;
	}
	const float CosTurn = FMath::Cos(FMath::DegreesToRadians(MaxTurnDeg));
	const float CosRoll = FMath::Cos(FMath::DegreesToRadians(MaxRollDeg));
	TArray<FRMFrame> Kept;
	Kept.Add(Frames[0]);
	for (int32 I = 1; I + 1 < Frames.Num(); ++I)
	{
		const FRMFrame& Last = Kept.Last();
		const FRMFrame& Next = Frames[I + 1];
		// Keep this one if going on to the next would be too far, or bend or twist too much, from the last kept.
		if (Next.Dist - Last.Dist > MaxGap || FVector::DotProduct(Next.Fwd, Last.Fwd) < CosTurn
			|| FVector::DotProduct(SquareTo(Next.Up, Last.Fwd, Last.Up), Last.Up) < CosRoll)
		{
			Kept.Add(Frames[I]);
		}
	}
	Kept.Add(Frames.Last());
	Frames = MoveTemp(Kept);
}

void ARMBuildableCurvedBeam::BuildFarMesh(const FRMGameBeamMesh& Beam, const TArray<FRMFrame>& InFrames, FRMMesh& Out)
{
	if (InFrames.Num() < 2)
	{
		return;
	}
	TArray<FRMFrame> Frames = InFrames;
	KeepNeededFrames(Frames, 10.f, 15.f, 1600.f);
	// Four faces (up, right, down, left), each one colour: the UV of the beam's side vertex facing most that way,
	// half way along its piece.
	const FVector2D Half = Beam.HalfSection;
	const FVector2D Dirs[4] = { FVector2D(0, 1), FVector2D(1, 0), FVector2D(0, -1), FVector2D(-1, 0) };
	for (int32 Face = 0; Face < 4; ++Face)
	{
		FVector2D UV(0.5f, 0.5f);
		float Best = -2.f;
		for (const FRMGameBeamMesh::FRingVert& E : Beam.Ring)
		{
			const float D = FVector2D::DotProduct(E.Normal, Dirs[Face]);
			if (D > Best)
			{
				Best = D;
				UV = E.UV + E.UVPerCm * (Beam.TileLength * 0.5f);
			}
		}
		for (const FRMGameBeamMesh::FTileVert& E : Beam.TileVerts)
		{
			const float D = FVector2D::DotProduct(FVector2D(E.Normal.X, E.Normal.Y), Dirs[Face]);
			if (D > Best)
			{
				Best = D;
				UV = E.UV;
			}
		}
		const FVector2D A = Dirs[Face] * Half + FVector2D(-Dirs[Face].Y, Dirs[Face].X) * Half; // corners of the face
		const FVector2D B = Dirs[Face] * Half - FVector2D(-Dirs[Face].Y, Dirs[Face].X) * Half;
		const int32 First = Out.Vertices.Num();
		for (const FRMFrame& F : Frames)
		{
			const FVector N = F.Right * Dirs[Face].X + F.Up * Dirs[Face].Y;
			Out.AddVertex(F.Pos + F.Right * A.X + F.Up * A.Y, N, UV, F.Fwd);
			Out.AddVertex(F.Pos + F.Right * B.X + F.Up * B.Y, N, UV, F.Fwd);
		}
		for (int32 I = 0; I + 1 < Frames.Num(); ++I)
		{
			const int32 V = First + I * 2;
			// UE's front faces: (B - A) x (C - A) points inwards. Here B - A runs across the face (corner A to B) and
			// C - A along the beam; across x along points inwards on every face (top: Right x Fwd = -Up).
			Out.Triangles.Append({ V, V + 1, V + 2, V + 1, V + 3, V + 2 });
		}
	}
}

void ARMBuildableCurvedBeam::BuildCollision(const FRMGameBeamMesh& Beam, const TArray<FRMFrame>& InFrames, FRMMesh& Out)
{
	TArray<FRMFrame> Frames = InFrames;
	KeepNeededFrames(Frames, 10.f, 15.f, 1600.f);
	for (int32 I = 0; I + 1 < Frames.Num(); ++I)
	{
		const FRMFrame& A = Frames[I];
		const FRMFrame& B = Frames[I + 1];
		const FVector Fwd = (B.Pos - A.Pos).GetSafeNormal();
		if (Fwd.IsNearlyZero())
		{
			continue;
		}
		const FVector Up = SquareTo(A.Up + B.Up, Fwd, A.Up);
		const FVector Right = FVector::CrossProduct(Up, Fwd);
		const float HalfLen = FVector::Dist(A.Pos, B.Pos) * 0.5f;
		Out.AddBox((A.Pos + B.Pos) * 0.5f, Fwd, Right, Up, FVector(HalfLen, Beam.HalfSection.X, Beam.HalfSection.Y), 100.f);
	}
}

void ARMBuildableCurvedBeam::BuildMesh(const FRMGameBeamMesh& Beam, const TArray<FRMFrame>& InFrames, FRMMesh& Out)
{
	if (!Beam.IsValid() || InFrames.Num() < 2)
	{
		return;
	}
	if (Beam.IsTiled() && Beam.Ring.Num() < 3)
	{
		// Every piece of the game mesh bent along the curve point by point: each point goes to the frame at its
		// distance (its place along its piece, the pieces squeezed to fit the length), across by the frame's axes.
		const float Length = InFrames.Last().Dist;
		const int32 Pieces = FMath::Max(1, FMath::RoundToInt(Length / FMath::Max(Beam.TileLength, 1.f)));
		const float Piece = Length / Pieces;
		const float Scale = Piece / FMath::Max(Beam.TileLength, 1.f);
		int32 Cursor = 0;
		auto FrameAt = [&](float Dist, FVector& Pos, FVector& Fwd, FVector& Up, FVector& Right)
		{
			// Frames are in order and the points mostly come in order: walk from the last place, back if needed.
			while (Cursor > 0 && InFrames[Cursor].Dist > Dist)
			{
				--Cursor;
			}
			while (Cursor < InFrames.Num() - 2 && InFrames[Cursor + 1].Dist < Dist)
			{
				++Cursor;
			}
			const FRMFrame& A = InFrames[Cursor];
			const FRMFrame& B = InFrames[Cursor + 1];
			const float T = FMath::Clamp((Dist - A.Dist) / FMath::Max(B.Dist - A.Dist, 0.01f), 0.f, 1.f);
			Pos = FMath::Lerp(A.Pos, B.Pos, T);
			Fwd = FMath::Lerp(A.Fwd, B.Fwd, T).GetSafeNormal();
			Up = SquareTo(FMath::Lerp(A.Up, B.Up, T), Fwd, A.Up);
			Right = FVector::CrossProduct(Up, Fwd).GetSafeNormal();
		};
		for (int32 K = 0; K < Pieces; ++K)
		{
			const int32 First = Out.Vertices.Num();
			for (const FRMGameBeamMesh::FTileVert& V : Beam.TileVerts)
			{
				FVector Pos, Fwd, Up, Right;
				FrameAt(FMath::Clamp(Piece * K + V.Along * Scale, 0.f, Length), Pos, Fwd, Up, Right);
				const FVector N = (Right * V.Normal.X + Up * V.Normal.Y + Fwd * V.Normal.Z).GetSafeNormal();
				const FVector Tg = Right * V.Tangent.X + Up * V.Tangent.Y + Fwd * V.Tangent.Z;
				Out.AddVertex(Pos + Right * V.Pos.X + Up * V.Pos.Y, N, V.UV, Tg);
			}
			for (int32 T = 0; T + 2 < Beam.TileTris.Num(); T += 3)
			{
				// The end faces between two pieces are inside the beam: only the beam's own two ends keep theirs.
				const uint8 Cap = Beam.TileTriCap.IsValidIndex(T / 3) ? Beam.TileTriCap[T / 3] : 0;
				if ((Cap == 1 && K > 0) || (Cap == 2 && K < Pieces - 1))
				{
					continue;
				}
				Out.Triangles.Add(First + Beam.TileTris[T]);
				Out.Triangles.Add(First + Beam.TileTris[T + 1]);
				Out.Triangles.Add(First + Beam.TileTris[T + 2]);
			}
		}
		return;
	}
	// Cross-sections only where the beam bends (3 degrees) or twists (5 degrees), else at least every 4 m; each 4 m
	// piece's joint gets its own below.
	TArray<FRMFrame> Frames = InFrames;
	KeepNeededFrames(Frames, 3.f, 5.f, 400.f);
	// Whole pieces of the game mesh (each piece's texture is one band of the texture, not a repeating one): the
	// beam's length split into pieces of about the mesh's length, the texture starting over at each piece (a ring
	// twice at each joint: the end of one piece and the start of the next), as the game's own beam repeats its mesh.
	const float Length = Frames.Last().Dist;
	const int32 Pieces = FMath::Max(1, FMath::RoundToInt(Length / FMath::Max(Beam.TileLength, 1.f)));
	const float Piece = Length / Pieces;
	const float UVScale = Beam.TileLength / FMath::Max(Piece, 1.f);

	struct FRow
	{
		FRMFrame Frame;
		float Local;   // cm into its piece
		bool bJoined;  // triangles to the row before
	};
	TArray<FRow> Rows;
	Rows.Reserve(Frames.Num() + Pieces * 2);
	Rows.Add({ Frames[0], 0.f, false });
	int32 NextJoint = 1;
	for (int32 I = 1; I < Frames.Num(); ++I)
	{
		const FRMFrame& A = Frames[I - 1];
		const FRMFrame& B = Frames[I];
		while (NextJoint < Pieces && Piece * NextJoint < B.Dist - 0.5f)
		{
			const float D = Piece * NextJoint;
			const float T = FMath::Clamp((D - A.Dist) / FMath::Max(B.Dist - A.Dist, 0.01f), 0.f, 1.f);
			FRMFrame J;
			J.Pos = FMath::Lerp(A.Pos, B.Pos, T);
			J.Fwd = FMath::Lerp(A.Fwd, B.Fwd, T).GetSafeNormal();
			J.Up = SquareTo(FMath::Lerp(A.Up, B.Up, T), J.Fwd, A.Up);
			J.Right = FVector::CrossProduct(J.Up, J.Fwd).GetSafeNormal();
			J.Dist = D;
			Rows.Add({ J, Piece, true });
			Rows.Add({ J, 0.f, false });
			++NextJoint;
		}
		const float PieceStart = Piece * (NextJoint - 1);
		Rows.Add({ B, FMath::Clamp(B.Dist - PieceStart, 0.f, Piece), true });
	}

	const int32 RingNum = Beam.Ring.Num();
	const int32 First = Out.Vertices.Num();
	for (const FRow& Row : Rows)
	{
		const FRMFrame& Fr = Row.Frame;
		for (const FRMGameBeamMesh::FRingVert& E : Beam.Ring)
		{
			const FVector P = Fr.Pos + Fr.Right * E.Pos.X + Fr.Up * E.Pos.Y;
			const FVector N = (Fr.Right * E.Normal.X + Fr.Up * E.Normal.Y).GetSafeNormal();
			const FVector T = Fr.Right * E.Tangent.X + Fr.Up * E.Tangent.Y + Fr.Fwd * E.Tangent.Z;
			Out.AddVertex(P, N, E.UV + E.UVPerCm * (Row.Local * UVScale), T);
		}
	}
	for (int32 I = 1; I < Rows.Num(); ++I)
	{
		if (!Rows[I].bJoined)
		{
			continue;
		}
		for (const FIntPoint& V : Beam.SideTris)
		{
			Out.Triangles.Add(First + (I - 1 + V.Y) * RingNum + V.X);
		}
	}
	auto AddCap = [&](const TArray<int32>& Tris, const FRMFrame& Fr, const FVector& N)
	{
		for (int32 C : Tris)
		{
			const FRMGameBeamMesh::FCapVert& V = Beam.CapVerts[C];
			Out.Triangles.Add(Out.AddVertex(Fr.Pos + Fr.Right * V.Pos.X + Fr.Up * V.Pos.Y, N, V.UV, Fr.Right));
		}
	};
	AddCap(Beam.StartCapTris, Frames[0], -Frames[0].Fwd);
	AddCap(Beam.EndCapTris, Frames.Last(), Frames.Last().Fwd);
}

void ARMBuildableCurvedBeam::RebuildMesh()
{
	if (mDismantling)
	{
		return; // the dismantle effect holds the meshes as they are (issue #27)
	}
	const FRMGameBeamMesh& Beam = GetGameBeamMesh(GetClass());
	TArray<FRMFrame> Frames;
	GetFrames(Frames);
	FRMMesh Mesh;
	BuildMesh(Beam, Frames, Mesh);
	mMesh->ClearAllMeshSections();
	ClearFarMesh();
	Mesh.ApplyToSection(mMesh, 0, false);
	ApplyMaterial(0, Beam.Material);
	FRMMesh Far;
	BuildFarMesh(Beam, Frames, Far);
	ApplyFarSection(Far, 0, Beam.Material);
	// Collision: plain boxes on their own hidden mesh (a few dozen triangles instead of the whole beam's).
	FRMMesh Boxes;
	BuildCollision(Beam, Frames, Boxes);
	mCollisionMesh->ClearAllMeshSections();
	Boxes.ApplyToSection(mCollisionMesh, 0, true);
	// A material on it even though it's hidden: the game's build effect reads every mesh's materials and crashed on
	// an empty one (UFGMaterialEffectComponent::InitializeMaterials).
	UMaterialInterface* CollisionMaterial = Beam.Material ? Beam.Material : mMesh->GetMaterial(0);
	mCollisionMesh->SetMaterial(0, CollisionMaterial ? CollisionMaterial : UMaterial::GetDefaultMaterial(MD_Surface));
	mCollisionMesh->SetCollisionProfileName(mMesh->GetCollisionProfileName());
	mCollisionMesh->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
}
