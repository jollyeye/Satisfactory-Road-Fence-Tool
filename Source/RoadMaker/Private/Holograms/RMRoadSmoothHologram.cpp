#include "Holograms/RMRoadSmoothHologram.h"
#include "Holograms/RMDisqualifiers.h"
#include "Holograms/RMHologramLook.h"
#include "Buildables/RMBuildableRoad.h"
#include "Buildables/RMBuildableIntersection.h"
#include "UI/RMScreenHint.h"
#include "Holograms/RMOverlayLines.h"
#include "GameFramework/PlayerController.h"
#include "Camera/PlayerCameraManager.h"
#include "FGDismantleInterface.h"
#include "RMRoadUtils.h"
#include "RMGeometry.h"
#include "RoadMakerModule.h"
#include "ProceduralMeshComponent.h"
#include "Net/UnrealNetwork.h"
#include "FGRecipe.h"
#include "Kismet/GameplayStatics.h"

namespace RMSmoothJoint
{
	constexpr float Step = 100.f;       // setback in whole metres
	constexpr float FirstSetback = 800.f;

	float SlopeOf(const FVector& Dir)
	{
		const float Flat = FVector(Dir.X, Dir.Y, 0.f).Size();
		return Flat > KINDA_SMALL_NUMBER ? Dir.Z / Flat : 0.f;
	}

	void SetTangentSlope(FVector& Tangent, float Slope)
	{
		Tangent.Z = FVector(Tangent.X, Tangent.Y, 0.f).Size() * Slope;
	}

	/** Removes a cut-away piece with what rides on it (markings, tracks; its vehicle paths go after it). */
	void RemovePiece(AActor* Piece)
	{
		if (!Piece || Piece->IsActorBeingDestroyed() || !Piece->Implements<UFGDismantleInterface>())
		{
			return;
		}
		TArray<AActor*> Children;
		IFGDismantleInterface::Execute_GetChildDismantleActors(Piece, Children);
		for (AActor* Child : Children)
		{
			if (IsValid(Child) && !Child->IsActorBeingDestroyed() && Child->Implements<UFGDismantleInterface>())
			{
				IFGDismantleInterface::Execute_Dismantle(Child);
			}
		}
		IFGDismantleInterface::Execute_Dismantle(Piece);
	}
}

ARMRoadSmoothHologram::ARMRoadSmoothHologram()
{
	mPreviewMeshC = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("PreviewMeshC"));
	if (RootComponent)
	{
		mPreviewMeshC->SetupAttachment(RootComponent);
	}
	mPreviewMeshC->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	mPreviewMeshC->SetCastShadow(false);
	mIncludeHubs = true; // three or more roads at one point: an intersection (1.7.0)
	mIncludeMouths = true; // a road joined to an intersection: the intersection rebuilt to the road's cut (1.8.0)
}

void ARMRoadSmoothHologram::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ARMRoadSmoothHologram, mSetback);
	DOREPLIFETIME(ARMRoadSmoothHologram, mMouthX);
	DOREPLIFETIME(ARMRoadSmoothHologram, mMouthIndex);
}

void ARMRoadSmoothHologram::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	RMScreenHint::Hide();
	SetMouthHidden(false);
	Super::EndPlay(EndPlayReason);
}

// ---------------------------------------------------------------------------------------------
// Picking the joint, then the setback
// ---------------------------------------------------------------------------------------------

void ARMRoadSmoothHologram::SetHologramLocationAndRotation(const FHitResult& InHit)
{
	const FHitResult Hit = RMRoadUtils::ThroughMarking(InHit);
	if (mStep == 0)
	{
		// Only joints of exactly two road ends (Adjust Joint also offers single free ends).
		RefreshEnds();
		mEnds.RemoveAll([](const FEnd& E) { return !E.Partner.IsValid() && E.Hub.Num() < 3 && !E.Mouth.IsValid(); });
		SetMouthHidden(false);
		mAimed = FindAimedEnd(Hit.Location);
		SetActorLocationAndRotation(mCircleBase, FRotator::ZeroRotator);
		if (mAimed != mDrawnAimed)
		{
			RebuildCircles();
		}
		RMScreenHint::Show(GetWorld(), NSLOCTEXT("RoadMaker", "SmoothPickHint", "Smooth Joint: click a joint where two roads meet (three or more: an intersection; a road at an intersection: the intersection reaches out to it)"));
		return;
	}
	// The setback: how far the aim is from the joint (seen from above), whole metres.
	const float Max = MaxSetback();
	const float Aimed = FMath::RoundToFloat(FVector::Dist2D(Hit.Location, mJoint) / RMSmoothJoint::Step) * RMSmoothJoint::Step;
	mSetback = FMath::Clamp(Aimed, RMSmoothJoint::Step, FMath::Max(Max, RMSmoothJoint::Step));
	UpdateCurve();
	if (IsMouth())
	{
		RMScreenHint::Show(GetWorld(), FText::Format(NSLOCTEXT("RoadMaker", "SmoothMouthHint",
			"Smooth Joint: the road cut back {0} m, the intersection rebuilt to reach it (aim nearer or further; click to build)"),
			FText::AsNumber(FMath::RoundToInt(mSetback / 100.f))), Max < RMSmoothJoint::Step);
		return;
	}
	if (IsHub())
	{
		RMScreenHint::Show(GetWorld(), FText::Format(NSLOCTEXT("RoadMaker", "SmoothHubHint",
			"Smooth Joint: an intersection, the roads cut back {0} m (aim nearer or further; click to build)"),
			FText::AsNumber(FMath::RoundToInt(mSetback / 100.f))), Max < RMSmoothJoint::Step);
		return;
	}
	RMScreenHint::Show(GetWorld(), FText::Format(NSLOCTEXT("RoadMaker", "SmoothSetbackHint", "Smooth Joint: {0} m from the joint (aim nearer or further; click to build)"),
		FText::AsNumber(FMath::RoundToInt(mSetback / 100.f))), Max < RMSmoothJoint::Step);
}

bool ARMRoadSmoothHologram::DoMultiStepPlacement(bool isInputFromARelease)
{
	if (mStep == 0)
	{
		if (!mEnds.IsValidIndex(mAimed) || !mEnds[mAimed].Road.IsValid())
		{
			return false;
		}
		const FEnd& End = mEnds[mAimed];
		if (End.Mouth.IsValid())
		{
			// A road joined to an intersection: the road cut back, the intersection rebuilt to its cut.
			mHubRoads.Reset();
			mHubEnds.Reset();
			mMouthX = End.Mouth.Get();
			mMouthIndex = End.MouthIndex;
			mRoadA = End.Road.Get();
			mEndA = End.EndIndex;
			mRoadB = nullptr;
			mJoint = End.Location;
			mStep = 1;
			mSetback = FMath::Min(RMSmoothJoint::FirstSetback, FMath::Max(MaxSetback(), RMSmoothJoint::Step));
			SetMouthHidden(true);
			UpdateCurve();
			return false;
		}
		mMouthX = nullptr;
		mMouthIndex = INDEX_NONE;
		if (End.Hub.Num() >= 3)
		{
			// Three or more roads: cut back and joined by an intersection.
			mHubRoads.Reset();
			mHubEnds.Reset();
			for (const TPair<TWeakObjectPtr<ARMBuildableRoad>, int32>& H : End.Hub)
			{
				if (H.Key.IsValid())
				{
					mHubRoads.Add(H.Key.Get());
					mHubEnds.Add(H.Value);
				}
			}
			if (mHubRoads.Num() < 3)
			{
				return false;
			}
			mRoadA = nullptr;
			mRoadB = nullptr;
			mJoint = End.Location;
			mStep = 1;
			mSetback = FMath::Min(RMSmoothJoint::FirstSetback, FMath::Max(MaxSetback(), RMSmoothJoint::Step));
			UpdateCurve();
			return false;
		}
		if (!End.Partner.IsValid())
		{
			return false;
		}
		mHubRoads.Reset();
		mHubEnds.Reset();
		mRoadA = End.Road.Get();
		mEndA = End.EndIndex;
		mRoadB = End.Partner.Get();
		mEndB = End.PartnerEnd;
		mJoint = End.Location;
		mStep = 1;
		mSetback = FMath::Min(RMSmoothJoint::FirstSetback, FMath::Max(MaxSetback(), RMSmoothJoint::Step));
		SetGrabbedRoadsHidden(true);
		UpdateCurve();
		return false;
	}
	return true;
}

void ARMRoadSmoothHologram::UpdateCurve()
{
	if (mStep == 1 && IsMouth())
	{
		SetActorLocationAndRotation(mJoint, FRotator::ZeroRotator);
		RebuildMouthPreview();
		return;
	}
	if (mStep == 1 && IsHub())
	{
		SetActorLocationAndRotation(mJoint, FRotator::ZeroRotator);
		RebuildHubPreview();
		return;
	}
	if (mStep == 0 || !mRoadA || !mRoadB)
	{
		return;
	}
	SetActorLocationAndRotation(mJoint, FRotator::ZeroRotator);
	RebuildSmoothPreviews(); // also the cut marks (no outline of the old roads: the previews show what is left)
}

// ---------------------------------------------------------------------------------------------
// Geometry
// ---------------------------------------------------------------------------------------------

bool ARMRoadSmoothHologram::TrimRoad(const ARMBuildableRoad* Road, int32 JointEnd, float Setback, FTrim& Out)
{
	if (!Road)
	{
		return false;
	}
	TArray<FRMFrame> Frames;
	Road->GetWorldFrames(Frames, 25.f);
	if (Frames.Num() < 2)
	{
		return false;
	}
	Out.Length = Frames.Last().Dist;
	Out.CutDist = JointEnd == 1 ? Out.Length - Setback : Setback;
	if (Out.CutDist <= 1.f || Out.CutDist >= Out.Length - 1.f)
	{
		return false;
	}
	// The exact frame at the cut (as the Cut tool finds it).
	FRMFrame Cut = Frames.Last();
	for (int32 I = 1; I < Frames.Num(); ++I)
	{
		if (Frames[I].Dist >= Out.CutDist)
		{
			const FRMFrame& A = Frames[I - 1];
			const FRMFrame& B = Frames[I];
			const float Alpha = (Out.CutDist - A.Dist) / FMath::Max(B.Dist - A.Dist, KINDA_SMALL_NUMBER);
			Cut = A;
			Cut.Pos = FMath::Lerp(A.Pos, B.Pos, Alpha);
			Cut.Fwd = FMath::Lerp(A.Fwd, B.Fwd, Alpha).GetSafeNormal();
			Cut.Right = FMath::Lerp(A.Right, B.Right, Alpha).GetSafeNormal();
			Cut.Up = FMath::Lerp(A.Up, B.Up, Alpha).GetSafeNormal();
			Cut.Dist = Out.CutDist;
			break;
		}
	}
	// What is kept: from the far end to the cut, in the road's own direction of travel.
	TArray<FRMFrame> Kept;
	if (JointEnd == 1)
	{
		for (const FRMFrame& F : Frames)
		{
			if (F.Dist < Out.CutDist - 0.5f)
			{
				Kept.Add(F);
			}
		}
		Kept.Add(Cut);
	}
	else
	{
		Kept.Add(Cut);
		for (const FRMFrame& F : Frames)
		{
			if (F.Dist > Out.CutDist + 0.5f)
			{
				Kept.Add(F);
			}
		}
		for (FRMFrame& F : Kept)
		{
			F.Dist -= Out.CutDist;
		}
	}
	RMGeometry::OffsetCurve(Kept, 0.f, 200.f, Out.Kept);
	Out.Cut = Cut.Pos;
	Out.TowardJoint = JointEnd == 1 ? Cut.Fwd : -Cut.Fwd;
	Out.Right = Cut.Right;
	return Out.Kept.Num() >= 2;
}

bool ARMRoadSmoothHologram::ComputeSmooth(FTrim& OutA, FTrim& OutB, TArray<FRMSplinePoint>& OutCurve) const
{
	OutCurve.Reset();
	if (!mRoadA || !mRoadB || !TrimRoad(mRoadA, mEndA, mSetback, OutA) || !TrimRoad(mRoadB, mEndB, mSetback, OutB))
	{
		return false;
	}
	// From road A's cut towards the joint, round the old corner (the control point where both lines cross), out
	// along road B: flush with both.
	const FVector StartDir = OutA.TowardJoint;
	const FVector EndDir = -OutB.TowardJoint;
	// One circle-like piece where it can (no two-piece "dune"), leaving and arriving with each road's slope, the
	// heights one smooth curve (1.7.0, matched to the 3D testbed).
	RMGeometry::MakeFillet(OutA.Cut, StartDir, OutB.Cut, EndDir, OutCurve);
	return OutCurve.Num() >= 2;
}

float ARMRoadSmoothHologram::MaxSetback() const
{
	if (IsMouth())
	{
		const float A = mRoadA ? mRoadA->GetLength() - FMath::Max(mRoadA->mMinLength, 100.f) : 0.f;
		return FMath::FloorToFloat(FMath::Min(A, 3000.f) / RMSmoothJoint::Step) * RMSmoothJoint::Step;
	}
	if (IsHub())
	{
		float Max = TNumericLimits<float>::Max();
		for (const ARMBuildableRoad* Road : mHubRoads)
		{
			if (Road)
			{
				Max = FMath::Min(Max, Road->GetLength() - Road->mMinLength - 100.f);
			}
		}
		return FMath::Min(Max, 3000.f);
	}
	if (!mRoadA || !mRoadB)
	{
		return 0.f;
	}
	const float A = mRoadA->GetLength() - FMath::Max(mRoadA->mMinLength, 100.f);
	const float B = mRoadB->GetLength() - FMath::Max(mRoadB->mMinLength, 100.f);
	return FMath::FloorToFloat(FMath::Min(A, B) / RMSmoothJoint::Step) * RMSmoothJoint::Step;
}

// ---------------------------------------------------------------------------------------------
// Preview and checks
// ---------------------------------------------------------------------------------------------

void ARMRoadSmoothHologram::RebuildSmoothPreviews()
{
	for (UProceduralMeshComponent* Mesh : { mPreviewMesh, mPreviewMeshB, mPreviewMeshC, mCircleMesh })
	{
		Mesh->ClearAllMeshSections();
	}
	FTrim A, B;
	TArray<FRMSplinePoint> Curve;
	if (!ComputeSmooth(A, B, Curve))
	{
		return;
	}
	RebuildCutMarks(A, B);
	auto Build = [this](const ARMBuildableRoad* Road, const TArray<FRMSplinePoint>& Points, UProceduralMeshComponent* Mesh)
	{
		TArray<FRMFrame> Frames;
		RMGeometry::SampleSpline(Points, 100.f, Frames);
		RMGeometry::ReduceRoadFrames(Frames, Road->IsWalkingPath()); // as the built road
		if (Frames.Num() < 2)
		{
			return;
		}
		for (FRMFrame& F : Frames)
		{
			F.Pos -= mJoint; // the actor sits at the joint
		}
		FRMMesh Top, Body;
		RMGeometry::BuildRoad(Frames, Road->GetRoadWidth(), Road->GetRoadHeight(), 400.f, Road->GetMarkings(), Road->mEdgeLineInset, Top, Body);
		Top.ApplyToSection(Mesh, 0, false);
		Body.ApplyToSection(Mesh, 1, false);
		Mesh->SetCustomPrimitiveDataFloat(ARMBuildableRoad::DashScaleIndex, ARMBuildableRoad::DashScaleFor(Frames.Last().Dist - Frames[0].Dist));
	};
	Build(mRoadA, A.Kept, mPreviewMesh);
	Build(mRoadB, B.Kept, mPreviewMeshB);
	Build(mRoadA, Curve, mPreviewMeshC); // the new curve is made like road A
	ApplyRoadSurfaces();
}

void ARMRoadSmoothHologram::SetMaterialState(EHologramMaterialState state)
{
	Super::SetMaterialState(state); // the game's hologram material ...
	ApplyRoadSurfaces();            // ... replaced by the roads' own surfaces, the state shown by the outline
}

void ARMRoadSmoothHologram::ApplyRoadSurfaces()
{
	const uint8 Stencil = GetStencilForHologramMaterialState(mPlacementMaterialState);
	auto Surface = [Stencil](UProceduralMeshComponent* Mesh, const ARMBuildableRoad* Road)
	{
		if (!Mesh || !IsValid(Road) || Mesh->GetNumSections() == 0)
		{
			return;
		}
		Mesh->SetMaterial(0, Road->GetLookMaterialFor(Road->GetShownLook(), true, Road->mTopMaterial));
		if (Mesh->GetNumSections() > 1)
		{
			Mesh->SetMaterial(1, Road->GetLookMaterialFor(Road->GetShownLook(), false, Road->mBodyMaterial));
		}
		// Its paint (lane line colours, the cyberpunk glow), as the road's own mesh has it.
		if (const UPrimitiveComponent* Source = Road->GetProceduralMesh())
		{
			const TArray<float>& Data = Source->GetCustomPrimitiveData().Data;
			for (int32 I = 0; I < Data.Num() && I < ARMBuildableRoad::DashScaleIndex; ++I) // the dash scale is the preview's own
			{
				Mesh->SetCustomPrimitiveDataFloat(I, Data[I]);
			}
		}
		RMHologramLook::Apply(Mesh, nullptr, Stencil);
	};
	Surface(mPreviewMesh, mRoadA);
	Surface(mPreviewMeshB, mRoadB);
	Surface(mPreviewMeshC, mRoadA);
}

void ARMRoadSmoothHologram::RebuildCutMarks(const FTrim& A, const FTrim& B)
{
	APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
	if (!PC || !PC->PlayerCameraManager || !mRoadA || !mRoadB)
	{
		return;
	}
	int32 ViewW = 0, ViewH = 0;
	PC->GetViewportSize(ViewW, ViewH);
	RMOverlayLines::FOverlay O;
	O.Base = GetActorLocation();
	O.Camera = PC->PlayerCameraManager->GetCameraLocation();
	O.WorldPerPixel = 2.f * FMath::Tan(FMath::DegreesToRadians(PC->PlayerCameraManager->GetFOVAngle()) * 0.5f) / FMath::Max(ViewW, 1);
	const FLinearColor Color(1.f, 0.55f, 0.f); // the tool's orange
	for (const TPair<const FTrim*, const ARMBuildableRoad*>& Cut : { TPair<const FTrim*, const ARMBuildableRoad*>(&A, mRoadA), TPair<const FTrim*, const ARMBuildableRoad*>(&B, mRoadB) })
	{
		const float Half = Cut.Value->GetRoadWidth() * 0.5f;
		const FVector Left = Cut.Key->Cut - Cut.Key->Right * Half;
		const FVector Right = Cut.Key->Cut + Cut.Key->Right * Half;
		O.Line(Left, Right, Color);
		O.Line(Left, Left + FVector(0.f, 0.f, 250.f), Color);
		O.Line(Right, Right + FVector(0.f, 0.f, 250.f), Color);
	}
	mCircleMesh->CreateMeshSection_LinearColor(0, O.Vertices, O.Triangles, TArray<FVector>(), TArray<FVector2D>(), O.Colors, TArray<FProcMeshTangent>(), false);
	if (UMaterialInterface* Overlay = RMOverlayLines::OverlayMaterial())
	{
		mCircleMesh->SetMaterial(0, Overlay);
	}
	mCircleMesh->SetRenderCustomDepth(false);
}

void ARMRoadSmoothHologram::CheckValidPlacement()
{
	// By what was picked, not mStep: mStep is not sent with the click, on the server it is always 0 (issue #39).
	if (IsMouth())
	{
		TArray<FRMRoadEnd> Local;
		FTrim Trim;
		if (MaxSetback() < RMSmoothJoint::Step || !ComputeMouth(Local, Trim))
		{
			AddConstructDisqualifier(URMCD_TooShort::StaticClass());
			return;
		}
		FRMMesh Top, Body;
		if (!RMGeometry::BuildIntersection(Local, mMouthX->GetSlabHeight(), 400.f, 4, Top, Body))
		{
			AddConstructDisqualifier(URMCD_BadIntersection::StaticClass()); // that setback: try another
		}
		return;
	}
	if (IsHub())
	{
		TArray<FRMRoadEnd> Ends;
		TArray<FTrim> Trims;
		if (MaxSetback() < RMSmoothJoint::Step || !ComputeHubEnds(Ends, Trims))
		{
			AddConstructDisqualifier(URMCD_TooShort::StaticClass());
		}
		else
		{
			FVector Origin;
			TArray<FRMRoadEnd> Local;
			float Height = 0.f;
			HubLocalEnds(Ends, Origin, Local, Height);
			FRMMesh Top, Body;
			if (mHubRoads.Num() > 6 || !RMGeometry::BuildIntersection(Local, Height, 400.f, 4, Top, Body))
			{
				AddConstructDisqualifier(URMCD_BadIntersection::StaticClass());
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
		return;
	}
	FTrim A, B;
	TArray<FRMSplinePoint> Curve;
	if (MaxSetback() < RMSmoothJoint::Step || !ComputeSmooth(A, B, Curve))
	{
		AddConstructDisqualifier(URMCD_TooShort::StaticClass());
		return;
	}
	TArray<FRMFrame> Frames;
	RMGeometry::SampleSpline(Curve, 50.f, Frames);
	const FRMSplineStats Stats = RMGeometry::Analyze(Frames);
	if (Stats.Length < mRoadA->mMinLength)
	{
		AddConstructDisqualifier(URMCD_TooShort::StaticClass());
	}
	if (Stats.Length > mRoadA->mMaxLength)
	{
		AddConstructDisqualifier(URMCD_TooLong::StaticClass());
	}
	if (Stats.MinTurnRadius < mRoadA->GetEffectiveMinTurnRadius() * 0.95f)
	{
		AddConstructDisqualifier(URMCD_TurnTooTight::StaticClass());
	}
	if (Stats.MaxGradeDegrees > mRoadA->mMaxGradeDegrees)
	{
		AddConstructDisqualifier(URMCD_TooSteep::StaticClass());
	}
}

// ---------------------------------------------------------------------------------------------
// Build
// ---------------------------------------------------------------------------------------------

AActor* ARMRoadSmoothHologram::Construct(TArray<AActor*>& out_children, FNetConstructionID constructionID)
{
	if (IsMouth())
	{
		ARMBuildableIntersection* X = mMouthX;
		ARMBuildableRoad* Road = mRoadA;
		AActor* Built = X ? static_cast<AActor*>(X) : static_cast<AActor*>(Road);
		TArray<FRMRoadEnd> Local;
		FTrim Trim;
		SetMouthHidden(false);
		if (IsValid(X) && IsValid(Road) && !X->GetIsDismantled() && !Road->GetIsDismantled() && ComputeMouth(Local, Trim))
		{
			// The road cut like the Cut tool does, the piece at the old joint removed with what rides on it; the
			// intersection keeps everything else (look, paint, side lines, banks, what is built on it) and reaches out.
			ARMBuildableSpline* Second = nullptr;
			ARMBuildableSpline* Kept = Road->CutAt(Trim.CutDist, &Second);
			if (Kept && Second)
			{
				RMSmoothJoint::RemovePiece(mEndA == 1 ? Second : Kept);
				X->SetEnds(Local, X->GetSlabHeight());
				X->ForceNetUpdate();
				ARMBuildableRoad::RevalidateVehiclePathsSoon(X);
				UE_LOG(LogRoadMaker, Verbose, TEXT("Smooth Joint: %s cut back %.0f cm, %s rebuilt to it (mouth %d)"), *Road->GetName(), mSetback,
					*X->GetName(), mMouthIndex);
			}
			else
			{
				UE_LOG(LogRoadMaker, Warning, TEXT("Smooth Joint: could not cut %s back by %.0f cm"), *Road->GetName(), mSetback);
			}
		}
		else
		{
			UE_LOG(LogRoadMaker, Warning, TEXT("Smooth Joint: nothing built at the intersection (%s, road %s, mouth %d, setback %.0f cm)"),
				*GetNameSafe(X), *GetNameSafe(Road), mMouthIndex, mSetback);
		}
		mMouthX = nullptr;
		mMouthIndex = INDEX_NONE;
		mRoadA = nullptr;
		mStep = 0;
		for (UProceduralMeshComponent* Mesh : { mPreviewMesh, mPreviewMeshB, mPreviewMeshC, mCircleMesh })
		{
			Mesh->ClearAllMeshSections();
		}
		return Built;
	}
	if (IsHub())
	{
		AActor* Built = nullptr;
		TArray<FRMRoadEnd> Ends;
		TArray<FTrim> Trims;
		UWorld* World = GetWorld();
		UClass* XClass = LoadClass<ARMBuildableIntersection>(nullptr, TEXT("/RoadMaker/Buildables/Build_RoadIntersection.Build_RoadIntersection_C"));
		UClass* XRecipe = LoadClass<UFGRecipe>(nullptr, TEXT("/RoadMaker/Unlocks/Recipe_RoadIntersection.Recipe_RoadIntersection_C"));
		bool bAlive = true;
		for (const ARMBuildableRoad* Road : mHubRoads)
		{
			bAlive &= IsValid(Road) && !Road->GetIsDismantled();
		}
		if (World && XClass && bAlive && ComputeHubEnds(Ends, Trims))
		{
			FVector Origin;
			TArray<FRMRoadEnd> Local;
			float Height = 0.f;
			HubLocalEnds(Ends, Origin, Local, Height);
			ARMBuildableRoad* First = mHubRoads[0];
			const uint8 Look = First->GetLook();
			const FFactoryCustomizationData Paint = First->GetCustomizationData_Native();
			bool bSideLines = false;
			for (const ARMBuildableRoad* Road : mHubRoads)
			{
				bSideLines |= Road->GetMarkings().bEdgeLines;
			}
			// Each road cut like the Cut tool does (its tracks and vehicle paths split there too), the piece at the old
			// joint removed with what rides on it.
			for (int32 I = 0; I < mHubRoads.Num(); ++I)
			{
				ARMBuildableSpline* Second = nullptr;
				ARMBuildableSpline* Kept = mHubRoads[I]->CutAt(Trims[I].CutDist, &Second);
				if (Kept && Second)
				{
					RMSmoothJoint::RemovePiece(mHubEnds[I] == 1 ? Second : Kept);
				}
			}
			const FTransform T(FRotator::ZeroRotator, Origin);
			ARMBuildableIntersection* X = World->SpawnActorDeferred<ARMBuildableIntersection>(XClass, T, nullptr, nullptr,
				ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
			if (X)
			{
				if (XRecipe)
				{
					X->SetBuiltWithRecipe(XRecipe);
				}
				X->SetCostMultiplier(Local.Num());
				X->SetSideLines(bSideLines);
				X->SetLook(Look);
				X->SetCustomizationData_Native(Paint);
				X->SetEnds(Local, Height);
				ARMBuildableProcedural::JoinDesignerBefore(X, First);
				UGameplayStatics::FinishSpawningActor(X, T);
				ARMBuildableProcedural::JoinDesignerAfter(X);
				Built = X;
			}
			UE_LOG(LogRoadMaker, Verbose, TEXT("Smooth Joint: %d roads cut back %.0f cm, intersection %s"), mHubRoads.Num(), mSetback, *GetNameSafe(X));
		}
		if (!Built && mHubRoads.Num() > 0)
		{
			UE_LOG(LogRoadMaker, Warning, TEXT("Smooth Joint: no intersection built (%d roads, all there: %d, setback %.0f cm)"), mHubRoads.Num(),
				bAlive ? 1 : 0, mSetback);
			Built = mHubRoads[0]; // never nothing (the build gun expects an actor)
		}
		mHubRoads.Reset();
		mHubEnds.Reset();
		mStep = 0;
		for (UProceduralMeshComponent* Mesh : { mPreviewMesh, mPreviewMeshB, mPreviewMeshC, mCircleMesh })
		{
			Mesh->ClearAllMeshSections();
		}
		return Built;
	}
	ARMBuildableSpline* NewCurve = nullptr;
	FTrim A, B;
	TArray<FRMSplinePoint> Curve;
	ARMBuildableRoad* RoadA = mRoadA;
	ARMBuildableRoad* RoadB = mRoadB;
	if (RoadA && RoadB && !RoadA->GetIsDismantled() && !RoadB->GetIsDismantled() && ComputeSmooth(A, B, Curve))
	{
		// The curve costs what road A costs for its length.
		TArray<FRMFrame> CurveFrames;
		RMGeometry::SampleSpline(Curve, 100.f, CurveFrames);
		const float CurveLength = CurveFrames.Num() > 0 ? CurveFrames.Last().Dist : 0.f;
		const int32 CurveCost = FMath::Max(1, FMath::RoundToInt(RoadA->GetCostMultiplier() * CurveLength / FMath::Max(RoadA->GetLength(), 1.f)));
		const TSubclassOf<ARMBuildableSpline> CurveClass = RoadA->GetClass();
		const TSubclassOf<UFGRecipe> CurveRecipe = RoadA->GetBuiltWithRecipe();
		SetGrabbedRoadsHidden(false);

		// Each road is cut like the Cut tool does (its tracks and vehicle paths split there too); the piece at the
		// joint goes, with what rides on it.
		auto CutBack = [](ARMBuildableRoad* Road, int32 JointEnd, float CutDist) -> ARMBuildableSpline*
		{
			ARMBuildableSpline* Second = nullptr;
			ARMBuildableSpline* First = Road->CutAt(CutDist, &Second);
			if (!First || !Second)
			{
				return nullptr;
			}
			RMSmoothJoint::RemovePiece(JointEnd == 1 ? Second : First);
			return JointEnd == 1 ? First : Second;
		};
		ARMBuildableSpline* KeptA = CutBack(RoadA, mEndA, A.CutDist);
		ARMBuildableSpline* KeptB = KeptA ? CutBack(RoadB, mEndB, B.CutDist) : nullptr;
		if (KeptA && KeptB)
		{
			// Built from the old corner outwards.
			NewCurve = KeptA->SpawnLike(CurveClass, CurveRecipe, Curve, CurveCost, ERMRevealFrom::NearestPoint, mJoint);
			UE_LOG(LogRoadMaker, Verbose, TEXT("Smooth Joint: %s and %s cut back %.0f cm, curve %s (%.0f cm)"), *RoadA->GetName(), *RoadB->GetName(),
				mSetback, *GetNameSafe(NewCurve), CurveLength);
		}
		else
		{
			UE_LOG(LogRoadMaker, Warning, TEXT("Smooth Joint: could not cut %s / %s back by %.0f cm"), *GetNameSafe(RoadA), *GetNameSafe(RoadB), mSetback);
		}
	}
	else
	{
		UE_LOG(LogRoadMaker, Warning, TEXT("Smooth Joint: nothing built (road A %s, road B %s, setback %.0f cm)"), *GetNameSafe(RoadA),
			*GetNameSafe(RoadB), mSetback);
	}
	mRoadsHidden = false;
	mRoadA = nullptr;
	mRoadB = nullptr;
	mStep = 0;
	for (UProceduralMeshComponent* Mesh : { mPreviewMesh, mPreviewMeshB, mPreviewMeshC, mCircleMesh })
	{
		Mesh->ClearAllMeshSections();
	}
	return NewCurve;
}

// ---------------------------------------------------------------------------------------------
// Three or more roads at one point: an intersection (1.7.0)
// ---------------------------------------------------------------------------------------------

bool ARMRoadSmoothHologram::ComputeHubEnds(TArray<FRMRoadEnd>& OutEnds, TArray<FTrim>& OutTrims) const
{
	OutEnds.Reset();
	OutTrims.Reset();
	for (int32 I = 0; I < mHubRoads.Num(); ++I)
	{
		const ARMBuildableRoad* Road = mHubRoads[I];
		FTrim Trim;
		if (!Road || !mHubEnds.IsValidIndex(I) || !TrimRoad(Road, mHubEnds[I], mSetback, Trim))
		{
			return false;
		}
		FRMRoadEnd E;
		E.Center = Trim.Cut;
		E.Inward = FVector(Trim.TowardJoint.X, Trim.TowardJoint.Y, 0.f).GetSafeNormal();
		E.Width = Road->GetRoadWidth();
		E.Slope = FMath::Clamp(RMSmoothJoint::SlopeOf(Trim.TowardJoint), -0.6f, 0.6f);
		OutEnds.Add(E);
		OutTrims.Add(Trim);
	}
	return OutEnds.Num() >= 3;
}

void ARMRoadSmoothHologram::HubLocalEnds(const TArray<FRMRoadEnd>& WorldEnds, FVector& OutOrigin, TArray<FRMRoadEnd>& OutLocal, float& OutHeight) const
{
	OutOrigin = FVector::ZeroVector;
	for (const FRMRoadEnd& E : WorldEnds)
	{
		OutOrigin += E.Center / WorldEnds.Num();
	}
	OutHeight = 0.f;
	for (const ARMBuildableRoad* Road : mHubRoads)
	{
		OutHeight = FMath::Max(OutHeight, Road ? Road->GetRoadHeight() : 0.f); // as thick as the thickest road
	}
	OutLocal.Reset();
	for (FRMRoadEnd E : WorldEnds)
	{
		E.Center -= OutOrigin;
		OutLocal.Add(E);
	}
}

void ARMRoadSmoothHologram::RebuildHubPreview()
{
	for (UProceduralMeshComponent* Mesh : { mPreviewMesh, mPreviewMeshB, mPreviewMeshC })
	{
		Mesh->ClearAllMeshSections();
	}
	TArray<FRMRoadEnd> Ends;
	TArray<FTrim> Trims;
	if (!ComputeHubEnds(Ends, Trims))
	{
		return;
	}
	FVector Origin;
	TArray<FRMRoadEnd> Local;
	float Height = 0.f;
	HubLocalEnds(Ends, Origin, Local, Height);
	// The intersection, in actor space (the actor sits at the old joint).
	for (FRMRoadEnd& E : Local)
	{
		E.Center += Origin - mJoint;
	}
	FRMMesh Top, Body;
	if (!RMGeometry::BuildIntersection(Local, Height, 400.f, 10, Top, Body))
	{
		return;
	}
	Top.ApplyToSection(mPreviewMeshC, 0, false);
	Body.ApplyToSection(mPreviewMeshC, 1, false);
	// Its surface like the first road's; orange bars where the roads are cut.
	const ARMBuildableRoad* First = mHubRoads.Num() > 0 ? mHubRoads[0] : nullptr;
	if (IsValid(First))
	{
		mPreviewMeshC->SetMaterial(0, First->GetLookMaterialFor(First->GetShownLook(), true, First->mTopMaterial));
		mPreviewMeshC->SetMaterial(1, First->GetLookMaterialFor(First->GetShownLook(), false, First->mBodyMaterial));
		RMHologramLook::Apply(mPreviewMeshC, nullptr, GetStencilForHologramMaterialState(mPlacementMaterialState));
	}
	APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
	if (PC && PC->PlayerCameraManager)
	{
		int32 ViewW = 0, ViewH = 0;
		PC->GetViewportSize(ViewW, ViewH);
		RMOverlayLines::FOverlay O;
		O.Base = GetActorLocation();
		O.Camera = PC->PlayerCameraManager->GetCameraLocation();
		O.WorldPerPixel = 2.f * FMath::Tan(FMath::DegreesToRadians(PC->PlayerCameraManager->GetFOVAngle()) * 0.5f) / FMath::Max(ViewW, 1);
		const FLinearColor Color(1.f, 0.55f, 0.f);
		for (int32 I = 0; I < Trims.Num(); ++I)
		{
			const float Half = Ends[I].Width * 0.5f;
			const FVector L = Trims[I].Cut - Trims[I].Right * Half;
			const FVector R = Trims[I].Cut + Trims[I].Right * Half;
			O.Line(L, R, Color);
			O.Line(L, L + FVector(0.f, 0.f, 250.f), Color);
			O.Line(R, R + FVector(0.f, 0.f, 250.f), Color);
		}
		mCircleMesh->ClearAllMeshSections();
		mCircleMesh->CreateMeshSection_LinearColor(0, O.Vertices, O.Triangles, TArray<FVector>(), TArray<FVector2D>(), O.Colors, TArray<FProcMeshTangent>(), false);
		if (UMaterialInterface* Overlay = RMOverlayLines::OverlayMaterial())
		{
			mCircleMesh->SetMaterial(0, Overlay);
		}
		mCircleMesh->SetRenderCustomDepth(false);
	}
}

// ---------------------------------------------------------------------------------------------
// A road joined to an intersection (1.8.0, issue #18): the intersection rebuilt to the road's cut
// ---------------------------------------------------------------------------------------------

bool ARMRoadSmoothHologram::ComputeMouth(TArray<FRMRoadEnd>& OutLocal, FTrim& OutTrim) const
{
	OutLocal.Reset();
	if (!IsValid(mMouthX) || !mRoadA || !TrimRoad(mRoadA, mEndA, mSetback, OutTrim))
	{
		return false;
	}
	TArray<FRMRoadEnd> World;
	mMouthX->GetWorldEnds(World);
	if (!World.IsValidIndex(mMouthIndex))
	{
		return false;
	}
	// The road's mouth moves to its cut, facing along the road into the intersection, with the road's grade there.
	FRMRoadEnd& M = World[mMouthIndex];
	M.Center = OutTrim.Cut;
	M.Inward = FVector(OutTrim.TowardJoint.X, OutTrim.TowardJoint.Y, 0.f).GetSafeNormal();
	M.Width = mRoadA->GetRoadWidth();
	M.Slope = FMath::Clamp(RMSmoothJoint::SlopeOf(OutTrim.TowardJoint), -0.6f, 0.6f);
	const FTransform& T = mMouthX->GetActorTransform();
	for (FRMRoadEnd E : World)
	{
		E.Center = T.InverseTransformPosition(E.Center);
		E.Inward = T.InverseTransformVectorNoScale(E.Inward);
		OutLocal.Add(E);
	}
	return true;
}

void ARMRoadSmoothHologram::SetMouthHidden(bool bHide)
{
	ARMBuildableIntersection* X = bHide ? mMouthX : mHiddenX.Get();
	if (bHide && mHiddenX.IsValid() && mHiddenX.Get() != X)
	{
		mHiddenX->SetActorHiddenInGame(false);
	}
	if (IsValid(X))
	{
		X->SetActorHiddenInGame(bHide); // here only: its preview stands in for it
	}
	mHiddenX = bHide ? X : nullptr;
}

void ARMRoadSmoothHologram::RebuildMouthPreview()
{
	for (UProceduralMeshComponent* Mesh : { mPreviewMesh, mPreviewMeshB, mPreviewMeshC })
	{
		Mesh->ClearAllMeshSections();
	}
	TArray<FRMRoadEnd> Local;
	FTrim Trim;
	if (!ComputeMouth(Local, Trim))
	{
		return;
	}
	// The rebuilt intersection, in this hologram's space (it sits at the old joint, not turned).
	const FTransform& T = mMouthX->GetActorTransform();
	TArray<FRMRoadEnd> Here;
	for (FRMRoadEnd E : Local)
	{
		E.Center = T.TransformPosition(E.Center) - mJoint;
		E.Inward = T.TransformVectorNoScale(E.Inward);
		Here.Add(E);
	}
	FRMMesh Top, Body;
	if (RMGeometry::BuildIntersection(Here, mMouthX->GetSlabHeight(), 400.f, 10, Top, Body))
	{
		Top.ApplyToSection(mPreviewMeshC, 0, false);
		Body.ApplyToSection(mPreviewMeshC, 1, false);
		mPreviewMeshC->SetMaterial(0, mMouthX->GetLookMaterialFor(mMouthX->GetShownLook(), true, mMouthX->mTopMaterial));
		mPreviewMeshC->SetMaterial(1, mMouthX->GetLookMaterialFor(mMouthX->GetShownLook(), false, mMouthX->mBodyMaterial));
		RMHologramLook::Apply(mPreviewMeshC, nullptr, GetStencilForHologramMaterialState(mPlacementMaterialState));
	}
	// An orange bar where the road is cut.
	APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
	if (PC && PC->PlayerCameraManager)
	{
		int32 ViewW = 0, ViewH = 0;
		PC->GetViewportSize(ViewW, ViewH);
		RMOverlayLines::FOverlay O;
		O.Base = GetActorLocation();
		O.Camera = PC->PlayerCameraManager->GetCameraLocation();
		O.WorldPerPixel = 2.f * FMath::Tan(FMath::DegreesToRadians(PC->PlayerCameraManager->GetFOVAngle()) * 0.5f) / FMath::Max(ViewW, 1);
		const FLinearColor Color(1.f, 0.55f, 0.f);
		const float Half = mRoadA->GetRoadWidth() * 0.5f;
		const FVector L = Trim.Cut - Trim.Right * Half;
		const FVector R = Trim.Cut + Trim.Right * Half;
		O.Line(L, R, Color);
		O.Line(L, L + FVector(0.f, 0.f, 250.f), Color);
		O.Line(R, R + FVector(0.f, 0.f, 250.f), Color);
		mCircleMesh->ClearAllMeshSections();
		mCircleMesh->CreateMeshSection_LinearColor(0, O.Vertices, O.Triangles, TArray<FVector>(), TArray<FVector2D>(), O.Colors, TArray<FProcMeshTangent>(), false);
		if (UMaterialInterface* Overlay = RMOverlayLines::OverlayMaterial())
		{
			mCircleMesh->SetMaterial(0, Overlay);
		}
		mCircleMesh->SetRenderCustomDepth(false);
	}
}
