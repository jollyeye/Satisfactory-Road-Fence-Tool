#include "Holograms/RMRoadStairsHologram.h"
#include "Holograms/RMDisqualifiers.h"
#include "Holograms/RMOverlayLines.h"
#include "Buildables/RMBuildableRoad.h"
#include "Buildables/RMBuildableFill.h"
#include "FGRecipe.h"
#include "Kismet/GameplayStatics.h"
#include "Algo/Reverse.h"
#include "Buildables/RMStairs.h"
#include "UI/RMScreenHint.h"
#include "RMRoadUtils.h"
#include "RMGeometry.h"
#include "RoadMakerModule.h"
#include "ProceduralMeshComponent.h"
#include "Hologram/FGHologramBuildModeDescriptor.h"
#include "FGDismantleInterface.h"
#include "Net/UnrealNetwork.h"
#include "GameFramework/PlayerController.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/World.h"

namespace RMFill
{
	bool RingUsable(const TArray<FVector>& R); // RMFillHologram.cpp
}

namespace RMStairsTool
{
	bool Usable(const ARMBuildableProcedural* Road)
	{
		return IsValid(Road) && !Road->GetIsDismantled() && !Road->IsActorBeingDestroyed() && !Road->IsHidden();
	}

	/** A road's cross-sections as its mesh uses them, in the world. */
	void MeshFrames(const ARMBuildableRoad* Road, TArray<FRMFrame>& Out)
	{
		Road->GetWorldFrames(Out, 100.f);
		RMGeometry::ReduceRoadFrames(Out, Road->IsWalkingPath());
	}

	/** Overlay lines set up for the local player's camera; false without one. */
	bool StartOverlay(const AActor* Hologram, RMOverlayLines::FOverlay& O)
	{
		APlayerController* PC = Hologram->GetWorld() ? Hologram->GetWorld()->GetFirstPlayerController() : nullptr;
		if (!PC || !PC->PlayerCameraManager)
		{
			return false;
		}
		int32 ViewW = 0, ViewH = 0;
		PC->GetViewportSize(ViewW, ViewH);
		O.Base = Hologram->GetActorLocation();
		O.Camera = PC->PlayerCameraManager->GetCameraLocation();
		O.WorldPerPixel = 2.f * FMath::Tan(FMath::DegreesToRadians(PC->PlayerCameraManager->GetFOVAngle()) * 0.5f) / FMath::Max(ViewW, 1);
		return true;
	}

	void ShowOverlay(UProceduralMeshComponent* Mesh, int32 Section, const RMOverlayLines::FOverlay& O)
	{
		Mesh->CreateMeshSection_LinearColor(Section, O.Vertices, O.Triangles, TArray<FVector>(), TArray<FVector2D>(), O.Colors, TArray<FProcMeshTangent>(), false);
		if (UMaterialInterface* M = RMOverlayLines::OverlayMaterial())
		{
			Mesh->SetMaterial(Section, M);
		}
		Mesh->SetRenderCustomDepth(false);
	}

	/** The outline of a road's end face, as the intersection tool draws it. */
	void CapOutline(RMOverlayLines::FOverlay& O, const ARMBuildableRoad* Road, int32 End, const FLinearColor& Color)
	{
		FVector Loc, Out;
		Road->GetEndWorld(End, Loc, Out);
		Out = FVector(Out.X, Out.Y, 0.f).GetSafeNormal();
		const FVector Side = FVector::CrossProduct(FVector::UpVector, Out) * (Road->GetRoadWidth() * 0.5f);
		const FVector C = Loc + Out * 2.f;
		const FVector Down(0.f, 0.f, -FMath::Max(Road->GetRoadHeight(), 10.f));
		O.Polyline({ C - Side, C + Side, C + Side + Down, C - Side + Down, C - Side }, Color);
	}

	/** Lines along the camera cell, so an outline is drawn again when the camera has moved 3 m. */
	uint32 CellKey(const FVector& Camera)
	{
		return GetTypeHash(FIntVector(FMath::FloorToInt(Camera.X / 300.f), FMath::FloorToInt(Camera.Y / 300.f), FMath::FloorToInt(Camera.Z / 300.f)));
	}

	float LengthOf(const TArray<FVector>& L)
	{
		float Sum = 0.f;
		for (int32 I = 0; I + 1 < L.Num(); ++I)
		{
			Sum += FVector::Dist(L[I], L[I + 1]);
		}
		return Sum;
	}

	/** Num points evenly along a line, both ends included. */
	TArray<FVector> Spread(const TArray<FVector>& L, int32 Num)
	{
		TArray<FVector> Out;
		const float Total = LengthOf(L);
		int32 Seg = 0;
		float Done = 0.f; // length before segment Seg
		for (int32 K = 0; K < Num; ++K)
		{
			const float Want = Total * K / (Num - 1);
			float Len = FVector::Dist(L[Seg], L[Seg + 1]);
			while (Seg + 2 < L.Num() && Done + Len < Want)
			{
				Done += Len;
				++Seg;
				Len = FVector::Dist(L[Seg], L[Seg + 1]);
			}
			Out.Add(FMath::Lerp(L[Seg], L[Seg + 1], FMath::Clamp((Want - Done) / FMath::Max(Len, 0.01f), 0.f, 1.f)));
		}
		return Out;
	}

	/** The part of Long that lies opposite Short (between the places nearest to its ends); all of it if that is too little. */
	TArray<FVector> PartOpposite(const TArray<FVector>& Long, const TArray<FVector>& Short)
	{
		int32 SegA = 0, SegB = 0;
		float TA = 0.f, TB = 0.f;
		FVector PA, PB;
		if (!RMOverlayLines::Nearest2D(Long, Short[0], SegA, TA, PA) || !RMOverlayLines::Nearest2D(Long, Short.Last(), SegB, TB, PB))
		{
			return Long;
		}
		if (SegA + TA > SegB + TB)
		{
			Swap(SegA, SegB);
			Swap(PA, PB);
		}
		TArray<FVector> Out = { PA };
		for (int32 I = SegA + 1; I <= SegB; ++I)
		{
			Out.Add(Long[I]);
		}
		Out.Add(PB);
		return LengthOf(Out) >= 100.f ? Out : Long;
	}

	/** Train tracks or lane markings on the road (the steps would cut through them). */
	bool HasRiders(AActor* Road)
	{
		TArray<AActor*> Riders;
		IFGDismantleInterface::Execute_GetChildDismantleActors(Road, Riders);
		return Riders.Num() > 0;
	}
}

ARMRoadStairsHologram::ARMRoadStairsHologram()
{
	mIncludeHubs = false; // free ends only
	mIncludeMouths = false;
	mCanLockHologram = false;
	mCanNudgeHologram = false;
}

void ARMRoadStairsHologram::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ARMRoadStairsHologram, mMode);
	DOREPLIFETIME(ARMRoadStairsHologram, mFill);
	DOREPLIFETIME(ARMRoadStairsHologram, mFillOutline);
	DOREPLIFETIME(ARMRoadStairsHologram, mFillOrigin);
	DOREPLIFETIME(ARMRoadStairsHologram, mFillHeight);
	DOREPLIFETIME(ARMRoadStairsHologram, mFillSource);
	DOREPLIFETIME(ARMRoadStairsHologram, mMakeStairs);
}

void ARMRoadStairsHologram::BeginPlay()
{
	if (mBuildModeStairsConnect)
	{
		mDefaultBuildMode = mBuildModeStairsConnect; // our own default mode, with its name (as Side Slopes)
	}
	Super::BeginPlay();
}

void ARMRoadStairsHologram::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	RMScreenHint::Hide();
	Super::EndPlay(EndPlayReason);
}

void ARMRoadStairsHologram::GetSupportedBuildModes_Implementation(TArray<TSubclassOf<UFGBuildGunModeDescriptor>>& out_buildmodes) const
{
	Super::GetSupportedBuildModes_Implementation(out_buildmodes);
	if (mBuildModeStairsConnect)
	{
		out_buildmodes.AddUnique(TSubclassOf<UFGBuildGunModeDescriptor>(mBuildModeStairsConnect.Get()));
	}
	if (mBuildModeStairsCurves)
	{
		out_buildmodes.AddUnique(TSubclassOf<UFGBuildGunModeDescriptor>(mBuildModeStairsCurves.Get()));
	}
	if (mBuildModeStairsConvert)
	{
		out_buildmodes.AddUnique(TSubclassOf<UFGBuildGunModeDescriptor>(mBuildModeStairsConvert.Get()));
	}
}

void ARMRoadStairsHologram::ResetPick()
{
	mRoadA = nullptr;
	mRoadB = nullptr;
	mFill = nullptr;
	mHasFirst = false;
	mHasHover = false;
	mFillOutline.Reset();
	mFillSource = nullptr;
	mAimed = INDEX_NONE;
	mEndsTime = -100.0;
	mDrawnKey = 0;
	mPreviewMesh->ClearAllMeshSections();
	mCircleMesh->ClearAllMeshSections();
}

void ARMRoadStairsHologram::SetHologramLocationAndRotation(const FHitResult& InHit)
{
	const FHitResult Hit = RMRoadUtils::ThroughMarking(InHit); // aiming at a lane marking = at its road
	const uint8 Mode = mBuildModeStairsConvert && IsCurrentBuildMode(mBuildModeStairsConvert) ? ModeConvert
		: mBuildModeStairsCurves && IsCurrentBuildMode(mBuildModeStairsCurves) ? ModeCurves : ModeConnect;
	if (Mode != mMode)
	{
		mMode = Mode;
		ResetPick();
	}
	if (mMode == ModeConvert)
	{
		AimAtPiece(Hit);
	}
	else if (mMode == ModeCurves)
	{
		AimAtCurves(Hit);
	}
	else
	{
		AimAtEnds(Hit);
	}
}

// ---------------------------------------------------------------------------------------------
// Connect two ends
// ---------------------------------------------------------------------------------------------

bool ARMRoadStairsHologram::IsAimedAtPicked() const
{
	return mRoadA && mEnds.IsValidIndex(mAimed) && mEnds[mAimed].Road.Get() == mRoadA && mEnds[mAimed].EndIndex == mEndA;
}

void ARMRoadStairsHologram::AimAtEnds(const FHitResult& Hit)
{
	mMakeStairs = true;
	if (mRoadA && !RMStairsTool::Usable(mRoadA))
	{
		ResetPick(); // gone meanwhile
	}
	RefreshEnds();
	// Free ends only; once one is picked, the ends stairs can reach from it (another road, as wide, the same kind).
	mEnds.RemoveAll([this](const FEnd& E)
	{
		const ARMBuildableRoad* Road = E.Road.Get();
		if (!Road || E.Partner.IsValid() || E.Hub.Num() > 0 || E.Mouth.IsValid())
		{
			return true;
		}
		if (!mRoadA || (Road == mRoadA && E.EndIndex == mEndA))
		{
			return false;
		}
		return Road == mRoadA || Road->IsWalkingPath() != mRoadA->IsWalkingPath()
			|| !FMath::IsNearlyEqual(Road->GetRoadWidth(), mRoadA->GetRoadWidth(), 1.f);
	});
	if (mRoadA && !mEnds.ContainsByPredicate([this](const FEnd& E) { return E.Road.Get() == mRoadA && E.EndIndex == mEndA; })
		&& RMRoadUtils::IsEndOccupied(GetWorld(), mRoadA, mEndA))
	{
		ResetPick(); // joined meanwhile (on a client: the stairs just built)
		return;
	}
	mAimed = FindAimedEnd(Hit.Location);
	mRoadB = nullptr;
	if (mRoadA && mEnds.IsValidIndex(mAimed) && !IsAimedAtPicked())
	{
		mRoadB = mEnds[mAimed].Road.Get();
		mEndB = mEnds[mAimed].EndIndex;
	}
	SetActorLocationAndRotation(mCircleBase, FRotator::ZeroRotator);

	TArray<FRMSplinePoint> Curve;
	TArray<FRMFrame> Frames;
	const bool bCurve = ComputeStairs(Curve);
	if (bCurve)
	{
		RMGeometry::SampleSpline(Curve, 100.f, Frames);
		RMGeometry::ReduceRoadFrames(Frames, mRoadA->IsWalkingPath()); // as the built piece
	}
	if (mAimed != mDrawnAimed) // also after every refresh of the ends (RefreshEnds)
	{
		mDrawnAimed = mAimed;
		mPreviewMesh->ClearAllMeshSections();
		if (Frames.Num() >= 2)
		{
			TArray<FRMFrame> Here = Frames;
			for (FRMFrame& F : Here)
			{
				F.Pos -= GetActorLocation();
			}
			FRMMesh Steps, Body;
			RMStairs::Build(Here, mRoadA->GetRoadWidth(), mRoadA->GetRoadHeight(), true, true, nullptr, nullptr, true, Steps, Body);
			Steps.ApplyToSection(mPreviewMesh, 0, false);
			Body.ApplyToSection(mPreviewMesh, 1, false);
			UpdateHologramLook();
		}
	}

	// The aimed end outlined in orange, the picked one in white with an arrow: as the intersection tool shows them.
	mCircleMesh->ClearAllMeshSections();
	RMOverlayLines::FOverlay O;
	if ((mRoadA || mEnds.IsValidIndex(mAimed)) && RMStairsTool::StartOverlay(this, O))
	{
		if (mRoadA)
		{
			FVector Loc, Out;
			mRoadA->GetEndWorld(mEndA, Loc, Out);
			O.Arrow(Loc, FLinearColor::White);
			if (!IsAimedAtPicked())
			{
				RMStairsTool::CapOutline(O, mRoadA, mEndA, FLinearColor::White);
			}
		}
		if (mEnds.IsValidIndex(mAimed) && mEnds[mAimed].Road.IsValid())
		{
			RMStairsTool::CapOutline(O, mEnds[mAimed].Road.Get(), mEnds[mAimed].EndIndex, FLinearColor(1.f, 0.35f, 0.f));
		}
		RMStairsTool::ShowOverlay(mCircleMesh, 0, O);
	}

	if (!mRoadA)
	{
		RMScreenHint::Show(GetWorld(), NSLOCTEXT("RoadMaker", "StairsPickFirstHint", "Stairs: click a free road end"));
	}
	else if (IsAimedAtPicked())
	{
		RMScreenHint::Show(GetWorld(), NSLOCTEXT("RoadMaker", "StairsDropHint", "Stairs: click the picked end again to drop it"));
	}
	else if (!mRoadB || Frames.Num() < 2)
	{
		RMScreenHint::Show(GetWorld(), NSLOCTEXT("RoadMaker", "StairsPickSecondHint", "Stairs: click the end of another road, as wide as the first"));
	}
	else
	{
		const int32 Steps = RMStairs::CountSteps(Frames);
		RMScreenHint::Show(GetWorld(), FText::Format(NSLOCTEXT("RoadMaker", "StairsConnectHint", "Stairs: {0} steps, {1} degrees at the steepest (click to build)"),
			FText::AsNumber(Steps), FText::AsNumber(FMath::RoundToInt(RMGeometry::Analyze(Frames).MaxGradeDegrees))), Steps == 0);
	}
}

bool ARMRoadStairsHologram::ComputeStairs(TArray<FRMSplinePoint>& OutCurve) const
{
	OutCurve.Reset();
	if (!IsValid(mRoadA) || !IsValid(mRoadB) || mRoadA == mRoadB)
	{
		return false;
	}
	FVector From, FromOut, To, ToOut;
	mRoadA->GetEndWorld(mEndA, From, FromOut);
	mRoadB->GetEndWorld(mEndB, To, ToOut);
	const FVector StartDir = FVector(FromOut.X, FromOut.Y, 0.f).GetSafeNormal();
	const FVector EndDir = -FVector(ToOut.X, ToOut.Y, 0.f).GetSafeNormal();
	if (StartDir.IsNearlyZero() || EndDir.IsNearlyZero() || FVector::Dist2D(From, To) < 10.f)
	{
		return false;
	}
	// The road tool's curve between two snapped ends, climbing evenly.
	RMGeometry::MakeQuadratic(From, StartDir, To, EndDir, OutCurve);
	return OutCurve.Num() >= 2;
}

// ---------------------------------------------------------------------------------------------
// Between two curves
// ---------------------------------------------------------------------------------------------

bool ARMRoadStairsHologram::FindAimedCurve(const FHitResult& Hit, FRMFillPick& Out)
{
	if (!ARMFillHologram::FindAimedEdge(Hit, Out))
	{
		return false;
	}
	// Near a road's end (within 3 m, nearer to it than to the side): the end itself.
	const ARMBuildableRoad* Road = Cast<ARMBuildableRoad>(Hit.GetActor());
	for (int32 End = 0; Road && End < 2; ++End)
	{
		FVector Loc, Dir;
		Road->GetEndWorld(End, Loc, Dir);
		Dir = FVector(Dir.X, Dir.Y, 0.f).GetSafeNormal();
		const FVector Side = FVector::CrossProduct(FVector::UpVector, Dir);
		const FVector From = FVector(Hit.Location) - Loc;
		const float Half = Road->GetRoadWidth() * 0.5f;
		const float Along = -FVector::DotProduct(From, Dir), Across = FMath::Abs(FVector::DotProduct(From, Side));
		if (Along > -100.f && Along < 300.f && Across < Half + 50.f && Along < FMath::Max(Half - Across, 50.f))
		{
			Out.Key = 10 + End;
			Out.Curve = { Loc - Side * Half, Loc + Side * Half };
			return true;
		}
	}
	return true;
}

bool ARMRoadStairsHologram::ComputeLoft(TArray<FVector> A, TArray<FVector> B, bool bOpposite, TArray<FVector>& OutRing)
{
	OutRing.Reset();
	if (A.Num() < 2 || B.Num() < 2)
	{
		return false;
	}
	if (bOpposite)
	{
		if (RMStairsTool::LengthOf(A) > RMStairsTool::LengthOf(B))
		{
			A = RMStairsTool::PartOpposite(A, B);
		}
		else
		{
			B = RMStairsTool::PartOpposite(B, A);
		}
	}
	// Both the same way round: the sides that join their ends must not cross.
	if (FVector::Dist2D(A[0], B.Last()) + FVector::Dist2D(A.Last(), B[0]) < FVector::Dist2D(A[0], B[0]) + FVector::Dist2D(A.Last(), B.Last()))
	{
		Algo::Reverse(B);
	}
	// As many points on each, about one a metre.
	const float Longest = FMath::Max(RMStairsTool::LengthOf(A), RMStairsTool::LengthOf(B));
	const int32 Num = FMath::Clamp(FMath::CeilToInt(Longest / 100.f) + 1, 2, 200);
	OutRing = RMStairsTool::Spread(A, Num);
	const TArray<FVector> Other = RMStairsTool::Spread(B, Num);
	for (int32 I = Num - 1; I >= 0; --I)
	{
		OutRing.Add(Other[I]);
	}
	return true;
}

void ARMRoadStairsHologram::AimAtCurves(const FHitResult& Hit)
{
	mMakeStairs = true;
	if (mHasFirst && !RMStairsTool::Usable(Cast<ARMBuildableProcedural>(mFirst.Source.Get())))
	{
		ResetPick(); // gone meanwhile
	}
	mHasHover = FindAimedCurve(Hit, mHover);
	const bool bOnFirst = mHasFirst && mHasHover && mFirst.Source == mHover.Source && mFirst.Key == mHover.Key;
	TArray<FVector> Ring;
	if (mHasFirst && mHasHover && !bOnFirst && ComputeLoft(mFirst.Curve, mHover.Curve, mSnapToGuideLines, Ring))
	{
		FVector Mid = FVector::ZeroVector;
		for (const FVector& P : Ring)
		{
			Mid += P / Ring.Num();
		}
		mFillOrigin = Mid;
		for (FVector& P : Ring)
		{
			P -= Mid;
		}
		mFillHeight = FMath::Max(mFirst.Height, mHover.Height);
		mFillSource = Cast<ARMBuildableProcedural>(mFirst.Source.Get());
	}
	SetActorLocationAndRotation(Ring.Num() > 0 ? mFillOrigin : FVector(Hit.Location), FRotator::ZeroRotator);

	uint32 Key = GetTypeHash(Ring.Num());
	for (const FVector& P : Ring)
	{
		Key = HashCombine(Key, GetTypeHash(P));
	}
	Key = HashCombine(Key, GetTypeHash(mFillOrigin));
	mFillOutline = Ring;
	TArray<FVector> Points;
	TArray<int32> Tris;
	const bool bSurface = RMStairs::LoftSurface(Ring, Ring.Num() / 2, Points, Tris);
	if (Key != mDrawnKey)
	{
		mDrawnKey = Key;
		mPreviewMesh->ClearAllMeshSections();
		mFillBad = false;
		if (bSurface)
		{
			// Checked on a point every 2 m, like Gap Fill.
			TArray<FVector> Coarse;
			for (int32 I = 0; I < Ring.Num(); ++I)
			{
				const bool bCorner = I == 0 || I == Ring.Num() - 1 || I == Ring.Num() / 2 || I == Ring.Num() / 2 - 1;
				const bool bCurveStart = I == 0 || I == Ring.Num() / 2;
				if (bCorner && !bCurveStart && Coarse.Num() > 1 && I != 1 && I != Ring.Num() / 2 + 1 && FVector::Dist2D(Ring[I], Coarse.Last()) < 100.f)
				{
					Coarse.Pop(); // no tiny side before the curve's last point
				}
				if (bCorner || FVector::Dist2D(Ring[I], Coarse.Last()) > 200.f)
				{
					Coarse.Add(Ring[I]);
				}
			}
			mFillBad = !RMFill::RingUsable(Coarse);
			TArray<FVector> World;
			for (const FVector& P : Ring)
			{
				World.Add(P + mFillOrigin);
			}
			ARMBuildableFill::FindStepsBeside(GetWorld(), World, mFillOrigin.Z, mPreviewTreads);
			FRMMesh Steps, Body;
			RMStairs::BuildOnSurface(Points, Tris, Ring, mFillHeight, true, Steps, Body, &mPreviewTreads);
			Steps.ApplyToSection(mPreviewMesh, 0, false);
			Body.ApplyToSection(mPreviewMesh, 1, false);
			UpdateHologramLook();
		}
	}

	// The aimed curve in orange, the picked one in white.
	mCircleMesh->ClearAllMeshSections();
	RMOverlayLines::FOverlay O;
	if ((mHasFirst || mHasHover) && RMStairsTool::StartOverlay(this, O))
	{
		if (mHasFirst && !bOnFirst)
		{
			O.Polyline(mFirst.Curve, FLinearColor::White);
		}
		if (mHasHover)
		{
			O.Polyline(mHover.Curve, FLinearColor(1.f, 0.35f, 0.f));
		}
		RMStairsTool::ShowOverlay(mCircleMesh, 0, O);
	}

	if (!mHasFirst)
	{
		RMScreenHint::Show(GetWorld(), NSLOCTEXT("RoadMaker", "StairsCurveFirstHint", "Stairs: click the first curve (a road or walking path edge, a road's end, an intersection curb)"));
	}
	else if (bOnFirst)
	{
		RMScreenHint::Show(GetWorld(), NSLOCTEXT("RoadMaker", "StairsCurveDropHint", "Stairs: click the picked curve again to drop it"));
	}
	else if (!bSurface)
	{
		RMScreenHint::Show(GetWorld(), NSLOCTEXT("RoadMaker", "StairsCurveSecondHint", "Stairs: click the second curve, higher or lower than the first"));
	}
	else
	{
		const int32 Steps = RMStairs::CountSurfaceSteps(Points, &mPreviewTreads);
		RMScreenHint::Show(GetWorld(), FText::Format(NSLOCTEXT("RoadMaker", "StairsCurveBuildHint", "Stairs: {0} steps (click to build; hold the snap key to use only the part of the longer curve opposite the shorter one)"),
			FText::AsNumber(Steps)), Steps == 0 || mFillBad);
	}
}

// ---------------------------------------------------------------------------------------------
// Convert a road or gap fill
// ---------------------------------------------------------------------------------------------

void ARMRoadStairsHologram::AimAtPiece(const FHitResult& Hit)
{
	ARMBuildableRoad* Road = Cast<ARMBuildableRoad>(Hit.GetActor());
	ARMBuildableFill* Fill = Cast<ARMBuildableFill>(Hit.GetActor());
	mRoadA = RMStairsTool::Usable(Road) ? Road : nullptr;
	mFill = RMStairsTool::Usable(Fill) ? Fill : nullptr;
	mRoadB = nullptr;
	if (!mRoadA && !mFill)
	{
		SetActorLocationAndRotation(Hit.Location, FRotator::ZeroRotator);
		mCircleMesh->ClearAllMeshSections();
		mDrawnKey = 0;
		RMScreenHint::Show(GetWorld(), NSLOCTEXT("RoadMaker", "StairsAimHint", "Stairs: aim at a sloped road, walking path or gap fill"));
		return;
	}
	mMakeStairs = mRoadA ? !mRoadA->HasStairs() : !mFill->HasStairs();
	const AActor* Piece = mRoadA ? static_cast<const AActor*>(mRoadA) : static_cast<const AActor*>(mFill);
	SetActorLocationAndRotation(Piece->GetActorLocation(), FRotator::ZeroRotator);
	RMOverlayLines::FOverlay O;
	const bool bOverlay = RMStairsTool::StartOverlay(this, O);
	const uint32 Shape = mRoadA ? mRoadA->SlopeShapeKey() : mFill->GetShapeKey();
	const uint32 Key = HashCombine(HashCombine(GetTypeHash(Piece), Shape), HashCombine(RMStairsTool::CellKey(O.Camera), mMakeStairs ? 1u : 2u));
	if (Key != mDrawnKey)
	{
		// Its steps' edges (cyan; red when they go), drawn again when the piece changes or the camera has moved 3 m.
		mDrawnKey = Key;
		mPieceSteps = 0;
		TArray<FVector> Lines; // pairs
		if (mRoadA)
		{
			TArray<FRMFrame> Frames;
			RMStairsTool::MeshFrames(mRoadA, Frames);
			mPieceSteps = RMStairs::CountSteps(Frames);
			TArray<FVector> Left, Right;
			RMStairs::StepEdges(Frames, mRoadA->GetRoadWidth(), Left, Right);
			for (int32 I = 0; I < Left.Num(); ++I)
			{
				Lines.Append({ Left[I], Right[I] });
				if (I > 0)
				{
					Lines.Append({ Left[I - 1], Left[I], Right[I - 1], Right[I] });
				}
			}
		}
		else
		{
			mPieceSteps = mFill->GetStepEdges(Lines);
			for (FVector& P : Lines)
			{
				P = mFill->GetActorTransform().TransformPosition(P);
			}
			TArray<FVector> Ring;
			mFill->GetWorldOutline(Ring);
			for (int32 I = 0; I < Ring.Num(); ++I)
			{
				Lines.Append({ Ring[I], Ring[(I + 1) % Ring.Num()] });
			}
		}
		mCircleMesh->ClearAllMeshSections();
		if (bOverlay)
		{
			const FLinearColor Color = mMakeStairs ? FLinearColor(0.f, 0.9f, 1.f) : FLinearColor(1.f, 0.05f, 0.05f);
			const float CullSq = FMath::Square(30000.f);
			for (int32 I = 0; I + 1 < Lines.Num(); I += 2)
			{
				if (FVector::DistSquared(Lines[I], O.Camera) < CullSq)
				{
					O.Line(Lines[I], Lines[I + 1], Color);
				}
			}
			RMStairsTool::ShowOverlay(mCircleMesh, 0, O);
		}
	}
	if (!mMakeStairs)
	{
		RMScreenHint::Show(GetWorld(), mRoadA ? NSLOCTEXT("RoadMaker", "StairsBackHint", "Stairs: click to turn these stairs back into a road")
			: NSLOCTEXT("RoadMaker", "StairsBackFillHint", "Stairs: click to turn these stairs back into a gap fill"));
	}
	else if (mPieceSteps == 0)
	{
		RMScreenHint::Show(GetWorld(), NSLOCTEXT("RoadMaker", "StairsLevelHint", "Stairs: not enough height here for a step (25 cm)"), true);
	}
	else
	{
		RMScreenHint::Show(GetWorld(), FText::Format(mRoadA ? NSLOCTEXT("RoadMaker", "StairsConvertHint", "Stairs: click to turn this road into stairs ({0} steps)")
			: NSLOCTEXT("RoadMaker", "StairsConvertFillHint", "Stairs: click to turn this gap fill into stairs ({0} steps)"), FText::AsNumber(mPieceSteps)));
	}
}

// ---------------------------------------------------------------------------------------------
// Clicks, checks, building
// ---------------------------------------------------------------------------------------------

bool ARMRoadStairsHologram::DoMultiStepPlacement(bool isInputFromARelease)
{
	if (mMode == ModeConvert)
	{
		return mRoadA || mFill;
	}
	// One action per click, even if the game reports the click twice (press and release).
	const double Now = FPlatformTime::Seconds();
	const bool bNewClick = Now - mLastClickTime > 0.25;
	if (mMode == ModeCurves)
	{
		if (!bNewClick || !mHasHover)
		{
			return false;
		}
		mLastClickTime = Now;
		if (!mHasFirst)
		{
			mFirst = mHover;
			mHasFirst = true;
			return false;
		}
		if (mFirst.Source == mHover.Source && mFirst.Key == mHover.Key)
		{
			ResetPick(); // dropped
			return false;
		}
		return mFillOutline.Num() >= 4;
	}
	if (!mRoadA)
	{
		if (bNewClick && mEnds.IsValidIndex(mAimed) && mEnds[mAimed].Road.IsValid())
		{
			mLastClickTime = Now;
			mRoadA = mEnds[mAimed].Road.Get();
			mEndA = mEnds[mAimed].EndIndex;
			mRoadB = nullptr;
			mEndsTime = -100.0; // list the ends that fit it
		}
		return false;
	}
	if (IsAimedAtPicked())
	{
		if (bNewClick)
		{
			mLastClickTime = Now;
			ResetPick();
		}
		return false;
	}
	return bNewClick && mRoadB != nullptr;
}

void ARMRoadStairsHologram::CheckValidPlacement()
{
	// No Super: nothing is placed on a surface. By what was picked (sent with the click), so the server checks the same.
	if (mMode == ModeCurves)
	{
		if (mFillOutline.Num() < 4)
		{
			if (!mHasHover)
			{
				AddConstructDisqualifier(URMCD_StairsAimAtCurve::StaticClass());
			}
			return; // the click picks (or drops) the aimed curve
		}
		TArray<FVector> Points;
		TArray<int32> Tris;
		if (mFillBad || !RMStairs::LoftSurface(mFillOutline, mFillOutline.Num() / 2, Points, Tris))
		{
			AddConstructDisqualifier(URMCD_FillCrosses::StaticClass());
			return;
		}
		if (RMStairs::CountSurfaceSteps(Points) == 0)
		{
			AddConstructDisqualifier(URMCD_StairsLevel::StaticClass());
		}
		const int32 Num = mFillOutline.Num();
		for (int32 I = 0; I < Num / 2; ++I)
		{
			const FVector& A = mFillOutline[I];
			const FVector& B = mFillOutline[Num - 1 - I];
			if (FMath::Abs(A.Z - B.Z) > FVector::Dist2D(A, B) * 1.02f + 1.f) // MaxStairsGrade
			{
				AddConstructDisqualifier(URMCD_StairsTooSteep::StaticClass());
				break;
			}
		}
		return;
	}
	if (mMode == ModeConvert && mFill)
	{
		if (!RMStairsTool::Usable(mFill))
		{
			AddConstructDisqualifier(URMCD_AimAtRoad::StaticClass());
			return;
		}
		if (mMakeStairs)
		{
			TArray<FVector> Ring; // its lowest and highest places are the surface's
			mFill->GetWorldOutline(Ring);
			if (RMStairs::CountSurfaceSteps(Ring) == 0)
			{
				AddConstructDisqualifier(URMCD_StairsLevel::StaticClass());
			}
			else if (RMStairsTool::HasRiders(mFill))
			{
				AddConstructDisqualifier(URMCD_StairsRiders::StaticClass());
			}
		}
		return;
	}
	if (mMode == ModeConvert)
	{
		if (!RMStairsTool::Usable(mRoadA))
		{
			AddConstructDisqualifier(URMCD_AimAtRoad::StaticClass());
			return;
		}
		if (mMakeStairs)
		{
			TArray<FRMFrame> Frames;
			RMStairsTool::MeshFrames(mRoadA, Frames);
			if (RMStairs::CountSteps(Frames) == 0)
			{
				AddConstructDisqualifier(URMCD_StairsLevel::StaticClass());
			}
			else if (RMStairsTool::HasRiders(mRoadA))
			{
				AddConstructDisqualifier(URMCD_StairsRiders::StaticClass());
			}
		}
		return;
	}
	if (!mRoadA || !mRoadB)
	{
		if (!mEnds.IsValidIndex(mAimed))
		{
			AddConstructDisqualifier(URMCD_StairsAimAtEnd::StaticClass());
		}
		return; // the click picks (or drops) the aimed end
	}
	if (!FMath::IsNearlyEqual(mRoadA->GetRoadWidth(), mRoadB->GetRoadWidth(), 1.f) || mRoadA->IsWalkingPath() != mRoadB->IsWalkingPath())
	{
		AddConstructDisqualifier(URMCD_JoinWidth::StaticClass());
		return;
	}
	TArray<FRMSplinePoint> Curve;
	if (!ComputeStairs(Curve))
	{
		AddConstructDisqualifier(URMCD_TooShort::StaticClass());
		return;
	}
	TArray<FRMFrame> Frames;
	RMGeometry::SampleSpline(Curve, 50.f, Frames);
	const FRMSplineStats Stats = RMGeometry::Analyze(Frames);
	if (RMStairs::CountSteps(Frames) == 0)
	{
		AddConstructDisqualifier(URMCD_StairsLevel::StaticClass());
	}
	if (Stats.Length < 50.f)
	{
		AddConstructDisqualifier(URMCD_TooShort::StaticClass());
	}
	if (Stats.Length > 100000.f)
	{
		AddConstructDisqualifier(URMCD_LongCurveTooLong::StaticClass());
	}
	if (Stats.MinTurnRadius < mRoadA->GetEffectiveMinTurnRadius() * 0.95f)
	{
		AddConstructDisqualifier(URMCD_TurnTooTight::StaticClass());
	}
	if (Stats.MaxGradeDegrees > MaxStairsGrade + 0.5f)
	{
		AddConstructDisqualifier(URMCD_StairsTooSteep::StaticClass());
	}
}

AActor* ARMRoadStairsHologram::Construct(TArray<AActor*>& out_children, FNetConstructionID constructionID)
{
	// The build gun reads the returned actor: the converted road, the new stairs, or at least the picked road.
	AActor* Built = mRoadA;
	if (mMode == ModeCurves)
	{
		Built = mFillSource;
		UWorld* World = GetWorld();
		UClass* FillClass = LoadClass<ARMBuildableFill>(nullptr, TEXT("/RoadMaker/Buildables/Build_RoadFill.Build_RoadFill_C"));
		UClass* FillRecipe = LoadClass<UFGRecipe>(nullptr, TEXT("/RoadMaker/Unlocks/Recipe_RoadFill.Recipe_RoadFill_C"));
		const FTransform T(FRotator::ZeroRotator, mFillOrigin);
		ARMBuildableFill* New = World && FillClass && mFillOutline.Num() >= 4 && RMStairsTool::Usable(mFillSource)
			? World->SpawnActorDeferred<ARMBuildableFill>(FillClass, T, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn) : nullptr;
		if (New)
		{
			if (FillRecipe)
			{
				New->SetBuiltWithRecipe(FillRecipe);
			}
			New->SetCostMultiplier(1);
			New->SetLook(mFillSource->GetLook());
			New->SetCustomizationData_Native(mFillSource->GetCustomizationData_Native());
			New->SetLoft(mFillOutline.Num() / 2);
			New->SetStairs(true);
			New->SetOutline(mFillOutline, mFillHeight);
			New->MatchSteps(World, T); // stairs roads beside it
			ARMBuildableProcedural::JoinDesignerBefore(New, mFillSource);
			UGameplayStatics::FinishSpawningActor(New, T);
			ARMBuildableProcedural::JoinDesignerAfter(New);
			Built = New;
		}
		else
		{
			UE_LOG(LogRoadMaker, Warning, TEXT("Stairs: nothing built between two curves (%d points, first curve of %s)"), mFillOutline.Num(), *GetNameSafe(mFillSource));
		}
	}
	else if (mMode == ModeConvert && mFill)
	{
		Built = mFill;
		if (RMStairsTool::Usable(mFill))
		{
			mFill->SetStairs(mMakeStairs);
		}
	}
	else if (mMode == ModeConvert)
	{
		if (RMStairsTool::Usable(mRoadA))
		{
			mRoadA->SetStairs(mMakeStairs);
			ARMBuildableFill::MatchStepsBeside(mRoadA);
		}
	}
	else
	{
		TArray<FRMSplinePoint> Curve;
		if (RMStairsTool::Usable(mRoadA) && RMStairsTool::Usable(mRoadB) && ComputeStairs(Curve))
		{
			TArray<FRMFrame> Frames;
			RMGeometry::SampleSpline(Curve, 100.f, Frames);
			const float Length = Frames.Num() > 0 ? Frames.Last().Dist : 0.f;
			const int32 Cost = FMath::Max(1, FMath::RoundToInt(mRoadA->GetCostMultiplier() * Length / FMath::Max(mRoadA->GetLength(), 1.f)));
			if (ARMBuildableRoad* Stairs = mRoadA->SpawnStairs(Curve, Cost))
			{
				Built = Stairs;
			}
		}
		if (Built == mRoadA)
		{
			UE_LOG(LogRoadMaker, Warning, TEXT("Stairs: nothing built (road A %s, road B %s)"), *GetNameSafe(mRoadA), *GetNameSafe(mRoadB));
		}
	}
	ResetPick();
	return Built;
}
