#include "Holograms/RMRoadStairsHologram.h"
#include "Holograms/RMDisqualifiers.h"
#include "Holograms/RMOverlayLines.h"
#include "Buildables/RMBuildableRoad.h"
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

namespace RMStairsTool
{
	bool Usable(const ARMBuildableRoad* Road)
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

	/** Train tracks or lane markings on the road (the steps would cut through them). */
	bool HasRiders(ARMBuildableRoad* Road)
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
	DOREPLIFETIME(ARMRoadStairsHologram, mConvert);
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
	if (mBuildModeStairsConvert)
	{
		out_buildmodes.AddUnique(TSubclassOf<UFGBuildGunModeDescriptor>(mBuildModeStairsConvert.Get()));
	}
}

void ARMRoadStairsHologram::ResetPick()
{
	mRoadA = nullptr;
	mRoadB = nullptr;
	mAimed = INDEX_NONE;
	mEndsTime = -100.0;
	mDrawnKey = 0;
	mPreviewMesh->ClearAllMeshSections();
	mCircleMesh->ClearAllMeshSections();
}

void ARMRoadStairsHologram::SetHologramLocationAndRotation(const FHitResult& InHit)
{
	const FHitResult Hit = RMRoadUtils::ThroughMarking(InHit); // aiming at a lane marking = at its road
	const bool bConvert = mBuildModeStairsConvert && IsCurrentBuildMode(mBuildModeStairsConvert);
	if (bConvert != mConvert)
	{
		mConvert = bConvert;
		ResetPick();
	}
	if (mConvert)
	{
		AimAtRoad(Hit);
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
		RebuildCircles();
		RMOverlayLines::FOverlay O;
		if (mRoadA && RMStairsTool::StartOverlay(this, O))
		{
			FVector Loc, Out;
			mRoadA->GetEndWorld(mEndA, Loc, Out);
			O.Arrow(Loc, FLinearColor(0.f, 1.f, 0.f)); // the picked end
			RMStairsTool::ShowOverlay(mCircleMesh, 1, O);
		}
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

	if (!mRoadA)
	{
		RMScreenHint::Show(GetWorld(), NSLOCTEXT("RoadMaker", "StairsPickFirstHint", "Stairs: click a free road end (orange circle)"));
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
// Convert a road
// ---------------------------------------------------------------------------------------------

void ARMRoadStairsHologram::AimAtRoad(const FHitResult& Hit)
{
	ARMBuildableRoad* Road = Cast<ARMBuildableRoad>(Hit.GetActor());
	mRoadA = RMStairsTool::Usable(Road) ? Road : nullptr;
	mRoadB = nullptr;
	if (!mRoadA)
	{
		SetActorLocationAndRotation(Hit.Location, FRotator::ZeroRotator);
		mCircleMesh->ClearAllMeshSections();
		mDrawnKey = 0;
		RMScreenHint::Show(GetWorld(), NSLOCTEXT("RoadMaker", "StairsAimHint", "Stairs: aim at a sloped road or walking path"));
		return;
	}
	mMakeStairs = !mRoadA->HasStairs();
	SetActorLocationAndRotation(mRoadA->GetActorLocation(), FRotator::ZeroRotator);
	TArray<FRMFrame> Frames;
	RMStairsTool::MeshFrames(mRoadA, Frames);
	const int32 Steps = RMStairs::CountSteps(Frames);
	if (!mMakeStairs)
	{
		RMScreenHint::Show(GetWorld(), NSLOCTEXT("RoadMaker", "StairsBackHint", "Stairs: click to turn these stairs back into a road"));
	}
	else if (Steps == 0)
	{
		RMScreenHint::Show(GetWorld(), NSLOCTEXT("RoadMaker", "StairsLevelHint", "Stairs: this road rises less than one step (25 cm)"), true);
	}
	else
	{
		RMScreenHint::Show(GetWorld(), FText::Format(NSLOCTEXT("RoadMaker", "StairsConvertHint", "Stairs: click to turn this road into stairs ({0} steps)"),
			FText::AsNumber(Steps)));
	}
	// Its steps' edges (cyan; red when they go), drawn again when the road changes or the camera has moved 3 m.
	RMOverlayLines::FOverlay O;
	if (!RMStairsTool::StartOverlay(this, O))
	{
		return;
	}
	const FIntVector Cell(FMath::FloorToInt(O.Camera.X / 300.f), FMath::FloorToInt(O.Camera.Y / 300.f), FMath::FloorToInt(O.Camera.Z / 300.f));
	const uint32 Key = HashCombine(HashCombine(GetTypeHash(mRoadA), mRoadA->SlopeShapeKey()), HashCombine(GetTypeHash(Cell), mMakeStairs ? 1u : 2u));
	if (Key == mDrawnKey)
	{
		return;
	}
	mDrawnKey = Key;
	const FLinearColor Color = mMakeStairs ? FLinearColor(0.f, 0.9f, 1.f) : FLinearColor(1.f, 0.05f, 0.05f);
	TArray<FVector> Left, Right;
	RMStairs::StepEdges(Frames, mRoadA->GetRoadWidth(), Left, Right);
	const float CullSq = FMath::Square(30000.f);
	for (int32 I = 0; I < Left.Num(); ++I)
	{
		if (FVector::DistSquared(Left[I], O.Camera) > CullSq)
		{
			continue;
		}
		O.Line(Left[I], Right[I], Color);
		if (I > 0)
		{
			O.Line(Left[I - 1], Left[I], Color);
			O.Line(Right[I - 1], Right[I], Color);
		}
	}
	mCircleMesh->ClearAllMeshSections();
	RMStairsTool::ShowOverlay(mCircleMesh, 0, O);
}

// ---------------------------------------------------------------------------------------------
// Clicks, checks, building
// ---------------------------------------------------------------------------------------------

bool ARMRoadStairsHologram::DoMultiStepPlacement(bool isInputFromARelease)
{
	if (mConvert)
	{
		return mRoadA != nullptr;
	}
	// One action per click, even if the game reports the click twice (press and release).
	const double Now = FPlatformTime::Seconds();
	const bool bNewClick = Now - mLastClickTime > 0.25;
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
	if (mConvert)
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
			AddConstructDisqualifier(URMCD_AimAtRoadEnd::StaticClass());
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
	if (mConvert)
	{
		if (RMStairsTool::Usable(mRoadA))
		{
			mRoadA->SetStairs(mMakeStairs);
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
