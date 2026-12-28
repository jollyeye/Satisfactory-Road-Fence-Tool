#include "Buildables/RMBuildableRoad.h"
#include "FGRecipe.h"
#include "Algo/Reverse.h"
#include "RoadMakerModule.h"
#include "FGDismantleInterface.h"
#include "Kismet/GameplayStatics.h"
#include "Buildables/FGBuildableRailroadTrack.h"
#include "WheeledVehicles/FGVehiclePathSegment.h"
#include "Components/SplineComponent.h"
#include "ProceduralMeshComponent.h"
#include "Math/RotationMatrix.h"
#include "Net/UnrealNetwork.h"
#include "FGFactoryColoringTypes.h"
#include "Buildables/RMSwatchGroupRoads.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/Pawn.h"
#include "Engine/World.h"
#include "RMPerf.h"
#include "Buildables/RMStairs.h"
#include "WheeledVehicles/FGVehicleSubsystem.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Buildables/RMBuildableIntersection.h"
#include "RMRoadUtils.h"
#include "EngineUtils.h"

namespace
{
	/** The road piece class (and its recipe) of a width: roads by foundations, walking paths by metres. */
	void RoadClassFor(bool bWalking, float WidthCm, UClass*& OutClass, UClass*& OutRecipe)
	{
		if (bWalking)
		{
			const int32 M = FMath::RoundToInt(WidthCm / 100.f);
			OutClass = LoadClass<ARMBuildableRoad>(nullptr, *FString::Printf(TEXT("/RoadMaker/Buildables/Build_WalkingPath_%dm.Build_WalkingPath_%dm_C"), M, M));
			OutRecipe = LoadClass<UFGRecipe>(nullptr, *FString::Printf(TEXT("/RoadMaker/Unlocks/Recipe_WalkingPath_%dm.Recipe_WalkingPath_%dm_C"), M, M));
			return;
		}
		const int32 F = FMath::RoundToInt(WidthCm / RM::FoundationSize);
		OutClass = LoadClass<ARMBuildableRoad>(nullptr, *FString::Printf(TEXT("/RoadMaker/Buildables/Build_Road_%dx.Build_Road_%dx_C"), F, F));
		OutRecipe = LoadClass<UFGRecipe>(nullptr, *FString::Printf(TEXT("/RoadMaker/Unlocks/Recipe_Road_%dx.Recipe_Road_%dx_C"), F, F));
	}
}

ARMBuildableRoad::ARMBuildableRoad(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	// Paintable with the customizer, with its own default-swatch group ("Roads").
	mAllowColoring = true;
	mSwatchGroup = URMSwatchGroup_Roads::StaticClass();

	mStartAnchor = CreateDefaultSubobject<USceneComponent>(TEXT("StartAnchor"));
	mStartAnchor->SetupAttachment(mMesh);
	mStartAnchor->ComponentTags.Add(TEXT("RMRoadAnchor"));

	mEndAnchor = CreateDefaultSubobject<USceneComponent>(TEXT("EndAnchor"));
	mEndAnchor->SetupAttachment(mMesh);
	mEndAnchor->ComponentTags.Add(TEXT("RMRoadAnchor"));
}

void ARMBuildableRoad::RebuildMesh()
{
	if (mDismantling)
	{
		return; // the dismantle effect holds the meshes as they are (issue #27)
	}
	RMPerf::FScope Perf(TEXT("road mesh rebuild"), GetName());
	// Long roads are drawn in sections (each switches detail on its own); every detail level gets a
	// ring exactly on each section boundary, so the sections meet without a gap.
	UpdateChunkLayout();
	TArray<FRMFrame> Frames;
	GetLocalFrames(Frames, mMeshStep);
	RMGeometry::ReduceRoadFrames(Frames, IsWalkingPath()); // fewer quads (a flat strip: the curve stays round enough)
	if (Frames.Num() < 2)
	{
		mMesh->ClearAllMeshSections();
		ClearFarMesh();
		return;
	}
	AddChunkBoundaries(Frames);
	if (mStairs)
	{
		RMStairs::AddRiserFrames(Frames);
	}
	PrepareChunks();
	FRMMesh Top, Body;
	TArray<bool> CoveredL, CoveredR;
	SlopeCovered(Frames, CoveredL, CoveredR);
	UMaterialInterface* TopMat = LookMaterial(mLookTopMaterials, mTopMaterial);
	UMaterialInterface* BodyMat = LookMaterial(mLookBodyMaterials, mBodyMaterial);
	if (mStairs)
	{
		// Stairs (1.9.0): steps in the plain look's concrete, for looks only. They are walked on the road's own even
		// surface, like the game's stairs: sections 0 and 1, solid but not drawn (solid sections come first: the engine
		// counts a hit's section in their order). The steps are sections 3 and 4.
		TopMat = BodyMat = mBodyMaterial;
		RMGeometry::BuildRoad(Frames, GetRoadWidth(), mRoadHeight, mUVScale, FRMMarkings(), mEdgeLineInset, Top, Body, !SlopeCapAt(0), !SlopeCapAt(1));
		FRMMesh Steps, StepsBody;
		RMStairs::Build(Frames, GetRoadWidth(), mRoadHeight, !SlopeCapAt(0), !SlopeCapAt(1), &CoveredL, &CoveredR, true, Steps, StepsBody);
		ApplyNearSection(Steps, 3, false, BodyMat);
		ApplyNearSection(StepsBody, 4, false, BodyMat);
	}
	else
	{
		RMGeometry::BuildRoad(Frames, GetRoadWidth(), mRoadHeight, mUVScale, LimitMarkings(mPreviewMarkings.Get(mMarkings)), mEdgeLineInset, Top, Body,
			!SlopeCapAt(0), !SlopeCapAt(1), GetShownLook() == 2, &CoveredL, &CoveredR);
	}
	ApplyNearSection(Top, 0, true, TopMat);
	ApplyNearSection(Body, 1, true, BodyMat);
	for (int32 C = 0; C < GetBuiltChunkCount(); ++C)
	{
		UProceduralMeshComponent* Near = GetChunkMesh(C, 0);
		for (int32 S = 0; Near && S < Near->GetNumSections(); ++S)
		{
			if (IsCollisionOnlySection(S))
			{
				Near->SetMeshSectionVisible(S, false);
			}
			else if (!mStairs && S >= 3)
			{
				Near->ClearMeshSection(S); // turned back into a road
			}
		}
	}
	// Side slopes (1.6.0): the banks in the body's concrete, solid.
	FRMMesh Slopes;
	RequestSlopeMeasure();
	if (HasAuthority() && !IsActorBeingDestroyed() && SlopeShapeKey() != mSlopeNeighbourKey)
	{
		// New, reshaped or copied: banked pieces next to it measure again (their bank on this side goes). Not on
		// loading (the key is saved) nor on dismantling (a removed neighbour leaves their side as it is).
		mSlopeNeighbourKey = SlopeShapeKey();
		ARMBuildableRoad::NudgeSlopeNeighbours(this);
	}
	if (mSideSlopes)
	{
		BuildSlopeMesh(mSlopeLeft, mSlopeRight, Frames, Slopes);
	}
	ApplyNearSection(Slopes, 2, true, BodyMat);

	// Far version: the same road sampled every 4 m instead of every 1 m.
	ClearFarMesh();
	// Stairs keep their steps in the far version (they would visibly turn into a ramp); a ramp only beyond 200 m.
	mLOD2Distance = mStairs ? 20000.f : GetDefault<ARMBuildableRoad>(GetClass())->mLOD2Distance;
	if (mStairs)
	{
		FRMMesh FarSteps, FarStepsBody;
		RMStairs::Build(Frames, GetRoadWidth(), mRoadHeight, !SlopeCapAt(0), !SlopeCapAt(1), &CoveredL, &CoveredR, false, FarSteps, FarStepsBody);
		ApplyFarSection(FarSteps, 0, TopMat);
		ApplyFarSection(FarStepsBody, 1, BodyMat);
		if (!Slopes.IsEmpty())
		{
			ApplyFarSection(Slopes, 2, BodyMat);
		}
	}
	TArray<FRMFrame> FarFrames;
	GetLocalFrames(FarFrames, 400.f);
	AddChunkBoundaries(FarFrames);
	if (FarFrames.Num() >= 2)
	{
		FRMMesh FarTop, FarBody;
		TArray<bool> FarCoveredL, FarCoveredR;
		if (!mStairs) // a stairs' banks start lower than the ramp's edge
		{
			SlopeCovered(FarFrames, FarCoveredL, FarCoveredR);
		}
		RMGeometry::BuildRoad(FarFrames, GetRoadWidth(), mRoadHeight, mUVScale, LimitMarkings(mPreviewMarkings.Get(mMarkings)), mEdgeLineInset, FarTop, FarBody,
			!SlopeCapAt(0), !SlopeCapAt(1), GetShownLook() == 2 && !mStairs, &FarCoveredL, &FarCoveredR);
		if (mStairs)
		{
			for (FVector2D& UV : FarTop.MarkUV1)
			{
				UV.Y = 1.f; // the concrete without block joints
			}
			ApplyFar2Section(FarTop, 0, TopMat);
			ApplyFar2Section(FarBody, 1, BodyMat);
			if (!Slopes.IsEmpty())
			{
				ApplyFar2Section(Slopes, 2, BodyMat);
			}
		}
		else
		{
			ApplyFarSection(FarTop, 0, TopMat);
			ApplyFarSection(FarBody, 1, BodyMat);
			if (!Slopes.IsEmpty())
			{
				ApplyFarSection(Slopes, 2, BodyMat);
			}
		}
	}
	ApplyMarkingColors(mCustomizationData);

	// Anchors sit on the top-centre of each end, facing outward.
	const FRMFrame& First = Frames[0];
	const FRMFrame& Last = Frames.Last();
	mStartAnchor->SetRelativeLocationAndRotation(First.Pos, FRotationMatrix::MakeFromXZ(-First.Fwd, FVector::UpVector).Rotator());
	mEndAnchor->SetRelativeLocationAndRotation(Last.Pos, FRotationMatrix::MakeFromXZ(Last.Fwd, FVector::UpVector).Rotator());
}

void ARMBuildableRoad::GetEndWorld(int32 EndIndex, FVector& OutLocation, FVector& OutOutward) const
{
	TArray<FRMFrame> Frames;
	GetWorldFrames(Frames, 200.f);
	if (Frames.Num() < 2)
	{
		OutLocation = GetActorLocation();
		OutOutward = GetActorForwardVector();
		return;
	}
	const FRMFrame& F = EndIndex == 0 ? Frames[0] : Frames.Last();
	OutLocation = F.Pos;
	OutOutward = EndIndex == 0 ? -F.Fwd : F.Fwd;
}

void ARMBuildableRoad::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ARMBuildableRoad, mMarkings);
	DOREPLIFETIME(ARMBuildableRoad, mStairs);
	DOREPLIFETIME(ARMBuildableRoad, mSideSlopes);
	DOREPLIFETIME(ARMBuildableRoad, mSlopeSides);
	DOREPLIFETIME(ARMBuildableRoad, mSlopeSteep);
	DOREPLIFETIME(ARMBuildableRoad, mSlopeStraight);
	DOREPLIFETIME(ARMBuildableRoad, mSlopeArch);
	DOREPLIFETIME(ARMBuildableRoad, mSlopeBridge);
	DOREPLIFETIME(ARMBuildableRoad, mSlopeLeft);
	DOREPLIFETIME(ARMBuildableRoad, mSlopeRight);
}

FRMMarkings ARMBuildableRoad::LimitMarkings(const FRMMarkings& In) const
{
	FRMMarkings Out = In;
	Out.Lanes = FMath::Clamp<uint8>(Out.Lanes, 1, IsWalkingPath() ? 2 : 4);
	if (IsWalkingPath() && GetRoadWidth() < 300.f)
	{
		Out.bEdgeLines = false; // side lines on 4 m walking paths only
	}
	return Out;
}

FRMMarkings ARMBuildableRoad::GetDefaultMarkings() const
{
	FRMMarkings Markings;
	if (IsWalkingPath())
	{
		Markings.Lanes = 1;
		Markings.bEdgeLines = false;
	}
	else
	{
		// One lane per foundation, like the build-menu icons: 1-wide has no middle divider, 3-wide has two.
		// Side lines stay on as before.
		Markings.Lanes = static_cast<uint8>(FMath::Clamp(GetWidthInFoundations(), 1, 4));
	}
	return LimitMarkings(Markings);
}

void ARMBuildableRoad::SetMarkings(const FRMMarkings& InMarkings)
{
	const FRMMarkings Clean = LimitMarkings(InMarkings);
	if (Clean == mMarkings)
	{
		return;
	}
	mMarkings = Clean;
	if (HasActorBegunPlay())
	{
		RebuildMesh();
		ForceNetUpdate(); // issue #21: built roads are net dormant, clients only saw the new lines after rejoining
	}
}

void ARMBuildableRoad::SetStairs(bool bStairs)
{
	if (!HasAuthority() || bStairs == mStairs)
	{
		return;
	}
	mStairs = bStairs;
	if (HasActorBegunPlay())
	{
		RebuildMesh();
		ForceNetUpdate(); // built roads are net dormant (issue #21)
		RevalidateVehiclePathsSoon(this);
	}
}

ARMBuildableRoad* ARMBuildableRoad::SpawnStairs(const TArray<FRMSplinePoint>& World, int32 CostMultiplier) const
{
	mSpawningStairs = true; // read by CopyCutSettingsTo, before the new piece begins play
	ARMBuildableSpline* New = SpawnLike(GetClass(), GetBuiltWithRecipe(), World, CostMultiplier, ERMRevealFrom::Start);
	mSpawningStairs = false;
	return Cast<ARMBuildableRoad>(New);
}

void ARMBuildableRoad::GetLaneCentres(TArray<float>& OutOffsets, float& OutLaneWidth) const
{
	OutOffsets.Reset();
	const float Width = GetRoadWidth();
	// One lane = one marking spot in the middle, as wide as the road inside its side lines. (Vehicle paths keep
	// their own rule: every 2 m across on a one-lane road, see RMVanillaSnapping.)
	const int32 Lanes = FMath::Clamp<int32>(mMarkings.Lanes, 1, 4);
	const float Inset = mMarkings.bEdgeLines ? mEdgeLineInset : 0.f; // no side lines: full width
	const float Inner = FMath::Max(Width - 2.f * Inset, 1.f);
	for (int32 I = 0; I < Lanes; ++I)
	{
		OutOffsets.Add(-Width * 0.5f + Inset + Inner * (I + 0.5f) / Lanes);
	}
	OutLaneWidth = Inner / Lanes;
}

void ARMBuildableRoad::SetPreviewMarkings(const TOptional<FRMMarkings>& Preview)
{
	const bool bSame = Preview.IsSet() == mPreviewMarkings.IsSet()
		&& (!Preview.IsSet() || Preview.GetValue() == mPreviewMarkings.GetValue());
	if (bSame)
	{
		return;
	}
	mPreviewMarkings = Preview;
	if (HasActorBegunPlay())
	{
		RebuildMesh();
	}
}

void ARMBuildableRoad::ApplyCustomizationData_Implementation(const FFactoryCustomizationData& customizationData)
{
	Super::ApplyCustomizationData_Implementation(customizationData);
	ApplyMarkingColors(customizationData);
}

void ARMBuildableRoad::GetLineColours(FLinearColor& OutPrimary, FLinearColor& OutSecondary) const
{
	const FResolvedFactoryCustomizationData Resolved(mCustomizationData, mColorSlot);
	OutPrimary = Resolved.PrimaryColor;
	OutSecondary = Resolved.SecondaryColor;
}

void ARMBuildableRoad::ApplyMarkingColors(const FFactoryCustomizationData& Data)
{
	if (!mMesh)
	{
		return;
	}
	// Resolves swatch / colour slot / custom colours into the actual primary and secondary colour.
	const FResolvedFactoryCustomizationData Resolved(Data, mColorSlot);
	FLinearColor P = Resolved.PrimaryColor;
	FLinearColor S = Resolved.SecondaryColor;
	AdjustColorsForLook(Data, P, S);
	const float DashScale = DashScaleFor(GetLength());
	ForEachMeshComponent([&P, &S, DashScale](UProceduralMeshComponent* M)
	{
		M->SetCustomPrimitiveDataVector4(PrimaryColorIndex, FVector4(P.R, P.G, P.B, 1.0));
		M->SetCustomPrimitiveDataVector4(SecondaryColorIndex, FVector4(S.R, S.G, S.B, 1.0));
		M->SetCustomPrimitiveDataFloat(DashScaleIndex, DashScale);
	});
}

void ARMBuildableRoad::ApplyCustomizationData_Native(const FFactoryCustomizationData& customizationData)
{
	Super::ApplyCustomizationData_Native(customizationData);
	ApplyMarkingColors(customizationData);
}

namespace
{
	/**
	 * Where a track / path spline crosses the cut: the plane through the cut point facing along the
	 * road, within the road's width (plus 1 m) and 4 m above / below.
	 */
	bool FindCutCrossing(const USplineComponent* Spline, const FRMFrame& Cut, float HalfWidth, float& OutDist)
	{
		const float Length = Spline->GetSplineLength();
		auto Side = [&](float D)
		{
			return FVector::DotProduct(Spline->GetLocationAtDistanceAlongSpline(D, ESplineCoordinateSpace::World) - Cut.Pos, Cut.Fwd);
		};
		float PrevD = 0.f;
		float PrevS = Side(0.f);
		for (float D = 20.f; PrevD < Length; D += 20.f)
		{
			D = FMath::Min(D, Length);
			const float S = Side(D);
			if ((PrevS <= 0.f) != (S <= 0.f))
			{
				// Linear estimate between the two samples on either side of the plane.
				const float Cross = FMath::Clamp(FMath::IsNearlyEqual(PrevS, S) ? PrevD : PrevD + (D - PrevD) * PrevS / (PrevS - S), PrevD, D);
				const FVector P = Spline->GetLocationAtDistanceAlongSpline(Cross, ESplineCoordinateSpace::World) - Cut.Pos;
				if (FMath::Abs(FVector::DotProduct(P, Cut.Right)) <= HalfWidth + 100.f && FMath::Abs(FVector::DotProduct(P, Cut.Up)) <= 400.f)
				{
					OutDist = Cross;
					return true;
				}
			}
			PrevD = D;
			PrevS = S;
		}
		return false;
	}

	/**
	 * Shortest piece the game builds for this track / path: its hologram's mMinLength (tracks) or
	 * mMinPathLength (vehicle paths), read from the build class's hologram; 1 m if not found.
	 */
	float RiderMinLength(const AActor* Rider)
	{
		static TMap<TWeakObjectPtr<UClass>, float> Cache;
		UClass* Class = Rider->GetClass();
		if (const float* Found = Cache.Find(Class))
		{
			return *Found;
		}
		float Min = 100.f;
		const FClassProperty* HoloProp = FindFProperty<FClassProperty>(AFGBuildable::StaticClass(), TEXT("mHologramClass"));
		UClass* Holo = HoloProp ? Cast<UClass>(HoloProp->GetObjectPropertyValue_InContainer(Class->GetDefaultObject())) : nullptr;
		if (Holo)
		{
			for (const TCHAR* Name : { TEXT("mMinLength"), TEXT("mMinPathLength") })
			{
				if (const FFloatProperty* P = FindFProperty<FFloatProperty>(Holo, Name))
				{
					Min = FMath::Max(Min, P->GetPropertyValue_InContainer(Holo->GetDefaultObject()));
					break;
				}
			}
		}
		UE_LOG(LogRoadMaker, Verbose, TEXT("Cut Road: shortest %s piece = %.0f cm"), *Class->GetName(), Min);
		Cache.Add(Class, Min);
		return Min;
	}
}

int32 ARMBuildableRoad::PlanRiderCuts(float Dist, TArray<TPair<AActor*, float>>& OutSplits) const
{
	OutSplits.Reset();
	FRMFrame Cut;
	if (!GetFrameAt(Dist, Cut))
	{
		return 0;
	}
	TArray<AActor*> Riders;
	IFGDismantleInterface::Execute_GetChildDismantleActors(const_cast<ARMBuildableRoad*>(this), Riders);
	const float HalfWidth = GetRoadWidth() * 0.5f;
	int32 TooShort = 0;
	for (AActor* Rider : Riders)
	{
		const USplineComponent* Spline = nullptr;
		if (const AFGBuildableRailroadTrack* Track = Cast<AFGBuildableRailroadTrack>(Rider))
		{
			Spline = Track->GetSplineComponent();
		}
		else if (const AFGVehiclePathSegment* Path = Cast<AFGVehiclePathSegment>(Rider))
		{
			Spline = Path->GetSplineComponent();
		}
		float At = 0.f;
		if (!Spline || !FindCutCrossing(Spline, Cut, HalfWidth, At))
		{
			continue;
		}
		const float Min = RiderMinLength(Rider);
		if (At < Min || Spline->GetSplineLength() - At < Min)
		{
			++TooShort;
			continue;
		}
		OutSplits.Add(TPair<AActor*, float>(Rider, At));
	}
	return TooShort;
}

bool ARMBuildableRoad::CanSplitLengthwise() const
{
	return GetWidthUnits() >= 2;
}

void ARMBuildableRoad::DismantleReplaced()
{
	mBeingCut = true;
	SetActorEnableCollision(false);
	SetActorHiddenInGame(true);
	IFGDismantleInterface::Execute_Dismantle(this);
}

ARMBuildableRoad::EMergeCheck ARMBuildableRoad::CheckMerge(const ARMBuildableRoad* Other, TArray<FRMFrame>* OutCentre, float* OutWidth) const
{
	if (!Other || Other == this || IsWalkingPath() != Other->IsWalkingPath())
	{
		return EMergeCheck::NotBeside; // a road and a walking path are not merged
	}
	// Roads up to 4 foundations together; walking paths only two 2 m paths into a 4 m one.
	if (IsWalkingPath() ? GetRoadWidth() + Other->GetRoadWidth() > 401.f : mWidthInFoundations + Other->GetWidthInFoundations() > 4)
	{
		return EMergeCheck::TooWide;
	}
	TArray<FRMFrame> A, B;
	GetWorldFrames(A, 100.f);
	Other->GetWorldFrames(B, 100.f);
	if (A.Num() < 2 || B.Num() < 2)
	{
		return EMergeCheck::NotBeside;
	}
	// The other road may run the other way.
	const bool bReversed = FVector::DotProduct(FVector(A[0].Fwd.X, A[0].Fwd.Y, 0.f), FVector(B[0].Fwd.X, B[0].Fwd.Y, 0.f)) < 0.f;
	const float LenB = B.Last().Dist;
	auto BAt = [&B, LenB, bReversed](float Fraction) -> FVector
	{
		const float D = (bReversed ? 1.f - Fraction : Fraction) * LenB;
		for (int32 I = 1; I < B.Num(); ++I)
		{
			if (B[I].Dist >= D)
			{
				const float Alpha = (D - B[I - 1].Dist) / FMath::Max(B[I].Dist - B[I - 1].Dist, KINDA_SMALL_NUMBER);
				return FMath::Lerp(B[I - 1].Pos, B[I].Pos, Alpha);
			}
		}
		return B.Last().Pos;
	};

	const float Tolerance = 50.f;
	const float Expected = (GetRoadWidth() + Other->GetRoadWidth()) * 0.5f;
	// Both ends in line with this road's ends (not longer or shorter).
	for (const int32 End : { 0, 1 })
	{
		const FRMFrame& F = End == 0 ? A[0] : A.Last();
		const FVector P = BAt(End == 0 ? 0.f : 1.f);
		if (FMath::Abs(FVector::DotProduct(P - F.Pos, F.Fwd)) > 100.f)
		{
			return EMergeCheck::LengthMismatch;
		}
	}
	// Beside it all the way, on one side, edge to edge and level (checked every tenth of the length).
	float Side = 0.f;
	const float LenA = A.Last().Dist;
	for (int32 K = 0; K <= 10; ++K)
	{
		const float Fraction = K / 10.f;
		FRMFrame F;
		const float D = Fraction * LenA;
		F = A.Last();
		for (int32 I = 1; I < A.Num(); ++I)
		{
			if (A[I].Dist >= D)
			{
				F = A[I - 1];
				break;
			}
		}
		// The other road's nearest centre point (its curve runs parallel, a different length on bends).
		FVector Nearest = B[0].Pos;
		float BestSq = TNumericLimits<float>::Max();
		for (const FRMFrame& G : B)
		{
			const float Sq = FVector::DistSquared2D(G.Pos, F.Pos);
			if (Sq < BestSq)
			{
				BestSq = Sq;
				Nearest = G.Pos;
			}
		}
		const FVector Delta = Nearest - F.Pos;
		const float Across = FVector::DotProduct(Delta, F.Right);
		if (FMath::Abs(FMath::Abs(Across) - Expected) > Tolerance || FMath::Abs(Delta.Z) > Tolerance)
		{
			return EMergeCheck::NotBeside;
		}
		const float S = FMath::Sign(Across);
		if (Side != 0.f && S != Side)
		{
			return EMergeCheck::NotBeside;
		}
		Side = S;
	}
	if (OutCentre)
	{
		// This road's curve moved sideways by half the other road's width, towards it.
		TArray<FRMSplinePoint> Points;
		RMGeometry::OffsetCurve(A, Side * Other->GetRoadWidth() * 0.5f, 200.f, Points);
		RMGeometry::SampleSpline(Points, 100.f, *OutCentre);
	}
	if (OutWidth)
	{
		*OutWidth = GetRoadWidth() + Other->GetRoadWidth();
	}
	return EMergeCheck::Ok;
}

ARMBuildableRoad* ARMBuildableRoad::MergeWith(ARMBuildableRoad* Other)
{
	if (!HasAuthority() || !Other || GetIsDismantled() || Other->GetIsDismantled() || IsActorBeingDestroyed() || Other->IsActorBeingDestroyed())
	{
		return nullptr;
	}
	TArray<FRMFrame> Centre;
	float Width = 0.f;
	if (CheckMerge(Other, &Centre, &Width) != EMergeCheck::Ok || Centre.Num() < 2)
	{
		return nullptr;
	}
	TArray<FRMSplinePoint> Points;
	RMGeometry::OffsetCurve(Centre, 0.f, 200.f, Points);
	UClass *Class = nullptr, *Recipe = nullptr;
	RoadClassFor(IsWalkingPath(), GetRoadWidth() + Other->GetRoadWidth(), Class, Recipe);
	if (!Class || Points.Num() < 2)
	{
		return nullptr;
	}
	// This road's lanes, look and paint (CopyCutSettingsTo); the build animation from the end nearer the player.
	ARMBuildableRoad* Merged = Cast<ARMBuildableRoad>(SpawnLike(Class, Recipe, Points,
		FMath::Max(1, GetCostMultiplier() + Other->GetCostMultiplier()), ERMRevealFrom::NearestPlayer));
	if (!Merged)
	{
		return nullptr;
	}
	FRMMarkings Markings = mMarkings;
	Markings.bEdgeLines |= Other->GetMarkings().bEdgeLines;
	Merged->SetMarkings(Markings);
	// The old roads go, leaving what is built on them (markings, paths, tracks) where it is.
	DismantleReplaced();
	Other->DismantleReplaced();
	return Merged;
}

ARMBuildableRoad::EJoinCheck ARMBuildableRoad::CheckJoin(const ARMBuildableRoad* Other, int32 MyEnd, int32 OtherEnd, TArray<FRMFrame>* OutFrames) const
{
	if (!Other || Other == this)
	{
		return EJoinCheck::NotJoined;
	}
	// No length limit for joining (1.8.0; up to 1 km, the longest road), only the curve has to fit.
	const ERMJoinCourse Course = JoinCourse(Other, MyEnd, OtherEnd, FMath::Max(mMaxLength, 100000.f), OutFrames);
	if (Course == ERMJoinCourse::NotJoined)
	{
		return EJoinCheck::NotJoined;
	}
	if (!FMath::IsNearlyEqual(GetRoadWidth(), Other->GetRoadWidth(), 1.f) || IsWalkingPath() != Other->IsWalkingPath())
	{
		return EJoinCheck::Width; // same width, and a walking path only with a walking path
	}
	switch (Course)
	{
	case ERMJoinCourse::Ok: return EJoinCheck::Ok;
	case ERMJoinCourse::Kink: return EJoinCheck::Kink;
	case ERMJoinCourse::Curve: return EJoinCheck::Curve;
	case ERMJoinCourse::TooLong: return EJoinCheck::TooLong;
	default: return EJoinCheck::NotJoined;
	}
}

ARMBuildableRoad* ARMBuildableRoad::JoinWith(ARMBuildableRoad* Other, int32 MyEnd, int32 OtherEnd)
{
	if (!HasAuthority() || !Other || GetIsDismantled() || Other->GetIsDismantled() || IsActorBeingDestroyed() || Other->IsActorBeingDestroyed())
	{
		return nullptr;
	}
	TArray<FRMFrame> Path;
	if (CheckJoin(Other, MyEnd, OtherEnd, &Path) != EJoinCheck::Ok || Path.Num() < 2)
	{
		return nullptr;
	}
	// Refitted through both courses (keys every 2 m, exact ends and end directions), heights as they are.
	TArray<FRMSplinePoint> Points;
	RMGeometry::OffsetCurve(Path, 0.f, 200.f, Points);
	FVector JointLoc, JointOut;
	GetEndWorld(MyEnd, JointLoc, JointOut);
	// This road's lanes, look and paint; the build animation outwards from the joint (the inverse of Cut).
	ARMBuildableRoad* Joined = Cast<ARMBuildableRoad>(SpawnLike(GetClass(), GetBuiltWithRecipe(), Points,
		FMath::Max(1, GetCostMultiplier() + Other->GetCostMultiplier()), ERMRevealFrom::FromPoint, JointLoc));
	if (!Joined)
	{
		return nullptr;
	}
	DismantleReplaced();
	Other->DismantleReplaced();
	return Joined;
}

ARMBuildableRoad* ARMBuildableRoad::SplitLengthwise(int32 LeftUnits, ARMBuildableRoad** OutRight)
{
	if (OutRight)
	{
		*OutRight = nullptr;
	}
	const int32 RightUnits = GetWidthUnits() - LeftUnits;
	if (!HasAuthority() || GetIsDismantled() || IsActorBeingDestroyed() || LeftUnits < 1 || RightUnits < 1 || !CanSplitLengthwise())
	{
		return nullptr;
	}
	TArray<FRMFrame> Frames;
	GetWorldFrames(Frames, 25.f);
	if (Frames.Num() < 3)
	{
		return nullptr;
	}
	// Each half is this road's curve moved sideways to the centre of its half.
	const float Half = GetRoadWidth() * 0.5f;
	const float LeftW = LeftUnits * GetSplitUnit();
	const float RightW = RightUnits * GetSplitUnit();
	TArray<FRMSplinePoint> LeftPoints, RightPoints;
	RMGeometry::OffsetCurve(Frames, -Half + LeftW * 0.5f, 200.f, LeftPoints);
	RMGeometry::OffsetCurve(Frames, Half - RightW * 0.5f, 200.f, RightPoints);
	if (LeftPoints.Num() < 2 || RightPoints.Num() < 2)
	{
		return nullptr;
	}
	UClass *LeftClass = nullptr, *LeftRecipe = nullptr, *RightClass = nullptr, *RightRecipe = nullptr;
	RoadClassFor(IsWalkingPath(), LeftW, LeftClass, LeftRecipe);
	RoadClassFor(IsWalkingPath(), RightW, RightClass, RightRecipe);
	if (!LeftClass || !RightClass)
	{
		return nullptr;
	}
	const int32 Cost = FMath::Max(1, GetCostMultiplier());
	// Build animations in opposite directions: two new roads, not the same one again.
	ARMBuildableSpline* Left = SpawnLike(LeftClass, LeftRecipe, LeftPoints, Cost, ERMRevealFrom::Start);
	ARMBuildableSpline* Right = SpawnLike(RightClass, RightRecipe, RightPoints, Cost, ERMRevealFrom::End);
	if (!Left || !Right)
	{
		if (Left)
		{
			Left->Destroy();
		}
		if (Right)
		{
			Right->Destroy();
		}
		return nullptr;
	}
	mBeingCut = true;
	SetActorEnableCollision(false);
	SetActorHiddenInGame(true);
	IFGDismantleInterface::Execute_Dismantle(this);
	if (OutRight)
	{
		*OutRight = Cast<ARMBuildableRoad>(Right);
	}
	return Cast<ARMBuildableRoad>(Left);
}

bool ARMBuildableRoad::CanCutAt(float Dist) const
{
	// Tracks / paths on the road that the cut crosses: refused if one would get too short a piece.
	TArray<TPair<AActor*, float>> Splits;
	return PlanRiderCuts(Dist, Splits) == 0;
}

void ARMBuildableRoad::CopyCutSettingsTo(ARMBuildableSpline* New) const
{
	if (ARMBuildableRoad* Road = Cast<ARMBuildableRoad>(New))
	{
		Road->SetMarkings(mMarkings);
		Road->SetLook(mLook);
		Road->mStairs = mStairs || mSpawningStairs;
		if (mSpawningStairs)
		{
			return; // new stairs between two roads: no side slopes
		}
		Road->mSideSlopes = mSideSlopes; // measured for its own shape when it begins play
		Road->mSlopeSides = mSlopeSides;
		Road->mSlopeSteep = mSlopeSteep;
		Road->mSlopeStraight = mSlopeStraight;
		Road->mSlopeArch = mSlopeArch; // each piece gets an arch of its own length
		Road->mSlopeBridge = mSlopeBridge; // and its own pillars
	}
}

void ARMBuildableRoad::BeforeCutDismantle(float Dist)
{
	// Game rail tracks and vehicle paths built on this road are split at the same place (the game's
	// own split, which keeps the pieces connected); the dismantle below leaves them alone.
	TArray<TPair<AActor*, float>> Splits;
	PlanRiderCuts(Dist, Splits);
	for (const TPair<AActor*, float>& Split : Splits)
	{
		if (AFGBuildableRailroadTrack* Track = Cast<AFGBuildableRailroadTrack>(Split.Key))
		{
			AFGBuildableRailroadTrack::Split(Track, Split.Value, true);
		}
		else if (AFGVehiclePathSegment* Path = Cast<AFGVehiclePathSegment>(Split.Key))
		{
			Path->Split(Split.Value);
		}
	}
	mBeingCut = true;
}

void ARMBuildableRoad::GetCutSection(float& OutHalfWidth, float& OutBottom, float& OutTop) const
{
	OutHalfWidth = GetRoadWidth() * 0.5f;
	OutBottom = -FMath::Max(mRoadHeight, 10.f);
	OutTop = 0.f;
}

// ---------------------------------------------------------------------------------------------
// Side slopes (1.6.0)
// ---------------------------------------------------------------------------------------------

uint32 ARMBuildableRoad::SlopeShapeKey() const
{
	TArray<FRMFrame> Frames;
	GetWorldFrames(Frames, 500.f);
	uint32 Key = HashCombine(SlopeVersion, GetTypeHash(FMath::RoundToInt(GetRoadWidth())));
	for (const FRMFrame& F : Frames)
	{
		Key = HashCombine(Key, GetTypeHash(FIntVector(FMath::RoundToInt(F.Pos.X), FMath::RoundToInt(F.Pos.Y), FMath::RoundToInt(F.Pos.Z))));
	}
	return Key == 0 ? 1 : Key;
}

void ARMBuildableRoad::RequestSlopeMeasure()
{
	// A tick later: a cut or smoothed road's old piece is gone by then (it would read as a neighbour road).
	if (!HasAuthority() || !mSideSlopes || mSlopeMeasureQueued || IsActorBeingDestroyed() || SlopeShapeKey() == mSlopeKey)
	{
		return;
	}
	mSlopeMeasureQueued = true;
	GetWorldTimerManager().SetTimerForNextTick(FTimerDelegate::CreateWeakLambda(this, [this]()
	{
		mSlopeMeasureQueued = false;
		if (!mSideSlopes || IsActorBeingDestroyed())
		{
			return;
		}
		MeasureSlopes(mSlopeLeft, mSlopeRight);
		MaskSlopeSides(mSlopeLeft, mSlopeRight, GetSlopeSides());
		mSlopeKey = SlopeShapeKey();
		// Reshaped or copied where the ground is too far below on a side: that side's bank goes (no half banks).
		mSlopeSides = DropTooDeepSides(mSlopeLeft, mSlopeRight, GetSlopeSides());
		if (mSlopeSides == 0)
		{
			mSideSlopes = false;
			mSlopeLeft.Reset();
			mSlopeRight.Reset();
			UE_LOG(LogRoadMaker, Log, TEXT("%s: side slopes off, the ground is more than %.0f m below in places"), *GetName(), SlopeMaxDrop / 100.f);
		}
		RebuildMesh();
		ForceNetUpdate();
		RevalidateVehiclePathsSoon(this);
	}));
}

void ARMBuildableRoad::MaskSlopeSides(TArray<FVector2D>& Left, TArray<FVector2D>& Right, uint8 Sides)
{
	for (int32 Side = 0; Side < 2; ++Side)
	{
		if (!(Sides & (1 << Side)))
		{
			for (FVector2D& S : Side == 0 ? Left : Right)
			{
				S.Y = 0.;
			}
		}
	}
}

uint8 ARMBuildableRoad::DropTooDeepSides(TArray<FVector2D>& Left, TArray<FVector2D>& Right, uint8 Sides)
{
	// A side with ground too far below somewhere has no bank at all (no half banks); the other side keeps its own.
	for (int32 Side = 0; Side < 2; ++Side)
	{
		if ((Sides & (1 << Side)) && SlopeTooDeep(Side == 0 ? Left : TArray<FVector2D>(), Side == 1 ? Right : TArray<FVector2D>()))
		{
			Sides &= ~(1 << Side);
		}
	}
	MaskSlopeSides(Left, Right, Sides);
	return Sides;
}

void ARMBuildableRoad::SetSlopeSides(uint8 Sides, TOptional<FRMSlopeKinds> Kinds)
{
	if (!HasAuthority())
	{
		return;
	}
	Sides &= 3;
	// A bridge added or taken away: the bridge pieces joined to it measure again (their half pillars at the joint).
	const bool bWasBridge = (mSlopeBridge & 3) != 0;
	if (Kinds.IsSet())
	{
		mSlopeSteep = uint8(Kinds->Steep & 3);
		mSlopeStraight = uint8(Kinds->Straight & 3);
		mSlopeArch = uint8(Kinds->Arch & 3);
		mSlopeBridge = uint8(Kinds->Bridge & 3);
	}
	if (Sides != 0)
	{
		MeasureSlopes(mSlopeLeft, mSlopeRight);
		MaskSlopeSides(mSlopeLeft, mSlopeRight, Sides);
		mSlopeKey = SlopeShapeKey();
		Sides = DropTooDeepSides(mSlopeLeft, mSlopeRight, Sides); // the tool refuses it first
	}
	mSlopeSides = Sides;
	mSideSlopes = Sides != 0;
	if (!mSideSlopes)
	{
		mSlopeLeft.Reset();
		mSlopeRight.Reset();
	}
	RebuildMesh();
	ForceNetUpdate();
	RevalidateVehiclePathsSoon(this);
	if (bWasBridge || (mSideSlopes && (mSlopeBridge & 3) != 0))
	{
		NudgeSlopeNeighbours(this);
	}
	UE_LOG(LogRoadMaker, Verbose, TEXT("%s: side slopes, sides %d, steep %d, straight %d"), *GetName(), int32(Sides), int32(mSlopeSteep), int32(mSlopeStraight));
}

namespace RMSideSlopes
{
	/** Frame at a distance along the frames (interpolated). */
	FRMFrame FrameAtDist(const TArray<FRMFrame>& Frames, float Dist)
	{
		if (Dist <= Frames[0].Dist)
		{
			return Frames[0];
		}
		for (int32 I = 1; I < Frames.Num(); ++I)
		{
			if (Frames[I].Dist >= Dist)
			{
				const FRMFrame& A = Frames[I - 1];
				const FRMFrame& B = Frames[I];
				const float T = (Dist - A.Dist) / FMath::Max(B.Dist - A.Dist, KINDA_SMALL_NUMBER);
				FRMFrame F = A;
				F.Pos = FMath::Lerp(A.Pos, B.Pos, T);
				F.Fwd = FMath::Lerp(A.Fwd, B.Fwd, T).GetSafeNormal();
				F.Right = FMath::Lerp(A.Right, B.Right, T).GetSafeNormal();
				F.Up = FMath::Lerp(A.Up, B.Up, T).GetSafeNormal();
				F.Dist = Dist;
				return F;
			}
		}
		return Frames.Last();
	}

	/** What a bank trace stops at: the ground (true), or a road / intersection beside it (no bank: false). */
	enum class EHit { None, Ground, Neighbour };

	/** What the last FirstHit stopped on (for the end-of-road log). */
	FString LastHit;

	FString Describe(const FHitResult& Hit, int32 Section)
	{
		const AActor* A = Hit.GetActor();
		return FString::Printf(TEXT("%s (%s) %s section %d at %.0f cm"), A ? *A->GetName() : TEXT("-"), A ? *A->GetClass()->GetName() : TEXT("-"),
			Hit.GetComponent() ? *Hit.GetComponent()->GetName() : TEXT("-"), Section, Hit.Distance);
	}

	/** Whether a class or one of its parents has this name (no module dependency for foliage). */
	bool IsKindOf(const UClass* Class, const TCHAR* Name)
	{
		for (; Class; Class = Class->GetSuperClass())
		{
			if (Class->GetFName() == FName(Name))
			{
				return true;
			}
		}
		return false;
	}

	/**
	 * Ground for the banks: everything solid in the world except what the game places on it that is not ground:
	 * resource nodes / deposits / wells / geysers, pickups (Beryl Nuts...), plants and trees (foliage), creatures,
	 * vehicles and buildings. Named by class (and their parents), so the map's rocks and cliffs, whatever kind of actor
	 * they are, stay ground. Each pass-through is logged (Verbose) to find what else should be on the list.
	 */
	bool IsGround(const AActor* Actor, const UPrimitiveComponent* Component)
	{
		if (!Actor)
		{
			return true; // world geometry without an actor
		}
		static const TCHAR* NotGround[] = { TEXT("FGResourceNodeBase"), TEXT("FGResourceNode"), TEXT("FGResourceDeposit"),
			TEXT("FGItemPickup"), TEXT("FGBuildable"), TEXT("Pawn"), TEXT("InstancedFoliageActor") };
		for (const TCHAR* Name : NotGround)
		{
			if (IsKindOf(Actor->GetClass(), Name))
			{
				UE_LOG(LogRoadMaker, Verbose, TEXT("Side slopes: passing through %s (%s)"), *Actor->GetName(), Name);
				return false;
			}
		}
		// Invisible hit boxes (a resource node's NodeMeshActor has a box bigger than its rock): not a surface. The
		// rock's own mesh behind it, if solid, is.
		if (Component && IsKindOf(Component->GetClass(), TEXT("ShapeComponent")))
		{
			UE_LOG(LogRoadMaker, Verbose, TEXT("Side slopes: passing through hit box %s of %s"), *Component->GetName(), *Actor->GetName());
			return false;
		}
		if (Component && IsKindOf(Component->GetClass(), TEXT("FoliageInstancedStaticMeshComponent")))
		{
			UE_LOG(LogRoadMaker, Verbose, TEXT("Side slopes: passing through foliage %s"), *Component->GetName());
			return false;
		}
		return true;
	}

	/** The map's terrain itself (its landscape), not a rock or cliff mesh standing on it. */
	bool IsLandscape(const AActor* Actor, const UPrimitiveComponent* Component)
	{
		return (Actor && IsKindOf(Actor->GetClass(), TEXT("LandscapeProxy")))
			|| (Component && (IsKindOf(Component->GetClass(), TEXT("LandscapeHeightfieldCollisionComponent"))
				|| IsKindOf(Component->GetClass(), TEXT("LandscapeComponent"))));
	}

	EHit FirstHit(UWorld* World, const FVector& From, const FVector& To, const AActor* Self, float& OutDist, const TArray<const AActor*>& PassThrough,
		const FVector& Edge, const FVector& Out, bool bNeighbours, bool bTerrainOnly = false)
	{
		// 1.8.0: banks go through rocks to the terrain under them (a big rock made odd steps and spikes in them); a
		// rock counts as ground only where there is no terrain within reach (a road over a rocky plateau or cliff).
		float RockDist = -1.f;
		FString RockHit;
		TArray<FHitResult> Hits;
		// Complex traces with face indices: a hit on another piece's side slope (its own mesh section) is told apart
		// from its slab.
		FCollisionQueryParams Params(SCENE_QUERY_STAT(RMSideSlope), true, Self);
		Params.bReturnFaceIndex = true;
		FCollisionObjectQueryParams Objects;
		Objects.AddObjectTypesToQuery(ECC_WorldStatic);
		Objects.AddObjectTypesToQuery(ECC_WorldDynamic);
		World->LineTraceMultiByObjectType(Hits, From, To, Objects, Params);
		Hits.Sort([](const FHitResult& A, const FHitResult& B) { return A.Distance < B.Distance; });
		for (const FHitResult& Hit : Hits)
		{
			const AActor* Actor = Hit.GetActor();
			if (Actor == Self)
			{
				continue;
			}
			if (!Actor || Actor->IsActorBeingDestroyed() || PassThrough.Contains(Actor))
			{
				continue;
			}
			if (Cast<ARMBuildableRoad>(Actor) || Cast<ARMBuildableIntersection>(Actor))
			{
				if (bTerrainOnly)
				{
					continue; // a bridge pillar goes through other roads and their banks (the next bridge piece's arch at a joint)
				}
				// Another piece's bank (roads: section 2, intersections: 3): this bank runs into it, as into the ground.
				int32 Section = INDEX_NONE;
				if (const UProceduralMeshComponent* Mesh = Cast<UProceduralMeshComponent>(Hit.GetComponent()))
				{
					if (Hit.FaceIndex != INDEX_NONE)
					{
						Mesh->GetMaterialFromCollisionFaceIndex(Hit.FaceIndex, Section);
					}
				}
				const bool bBank = Section == (Cast<ARMBuildableRoad>(Actor) ? 2 : 3);
				OutDist = Hit.Distance;
				// Not where a joined piece's bank carries on from this one's edge (a cut road: the neighbour's bank starts
				// right there, in this bank's plane): just below the edge for the trace beside it, the first half metre
				// down this bank. Joined pieces are passed through anyway, but they were not always found (after a cut,
				// the start of a piece lost its last bank triangle).
				const bool bOwnPlane = bNeighbours ? Hit.ImpactPoint.Z < Edge.Z + 5.f : Hit.Distance < 50.f;
				if (bBank && bOwnPlane)
				{
					continue;
				}
				if (bBank)
				{
					LastHit = TEXT("bank of ") + Describe(Hit, Section);
					return EHit::Ground; // another piece's bank: this one runs into it
				}
continue; // other roads and intersections are ignored: the player picks the sides with banks (asked 2026-11-26)
			}
			if (Cast<AFGBuildable>(Actor) || Cast<APawn>(Actor) || !IsGround(Actor, Hit.GetComponent()))
			{
				continue; // buildings, vehicles, plants, pickups, resource nodes...: the bank goes on to the ground
			}
			if (!IsLandscape(Actor, Hit.GetComponent()))
			{
				if (RockDist < 0.f)
				{
					RockDist = Hit.Distance;
					RockHit = TEXT("rock ") + Describe(Hit, -1);
				}
				continue; // a rock: the terrain under it, if within reach
			}
			OutDist = Hit.Distance;
			LastHit = Describe(Hit, -1);
			if (UE_LOG_ACTIVE(LogRoadMaker, Verbose))
			{
				// What the banks stand on (once per thing): to find things that should be passed through.
				static TSet<FString> Seen;
				const UStaticMeshComponent* SM = Cast<UStaticMeshComponent>(Hit.GetComponent());
				const FString What = FString::Printf(TEXT("%s (%s), component %s (%s), mesh %s"), Actor ? *Actor->GetName() : TEXT("-"),
					Actor ? *Actor->GetClass()->GetPathName() : TEXT("-"), Hit.GetComponent() ? *Hit.GetComponent()->GetName() : TEXT("-"),
					Hit.GetComponent() ? *Hit.GetComponent()->GetClass()->GetName() : TEXT("-"),
					SM && SM->GetStaticMesh() ? *SM->GetStaticMesh()->GetPathName() : TEXT("-"));
				if (!Seen.Contains(What))
				{
					Seen.Add(What);
					UE_LOG(LogRoadMaker, Verbose, TEXT("Side slopes: ground = %s"), *What);
				}
			}
			return EHit::Ground;
		}
		if (RockDist >= 0.f && !bTerrainOnly)
		{
			OutDist = RockDist; // no terrain within reach: the rock it went through first
			LastHit = RockHit;
			return EHit::Ground;
		}
		LastHit = TEXT("nothing");
		return EHit::None;
	}
}

float ARMBuildableRoad::MeasureBankAt(UWorld* World, const FVector& Edge, const FVector& Out, const AActor* Self, const TArray<const AActor*>& Pass,
	uint8 Kind, bool bTerrainOnly)
{
	const float Run = SlopeRunFor(Kind);
	const float MaxDrop = SlopeMaxDropFor(Kind);
	const float SlopeLen = FMath::Sqrt(1.f + Run * Run); // along the bank per cm of drop
	float Dist = 0.f;
	// The ground at or above the edge (the road runs in a dip or a cutting) or a road beside it: no bank.
	if (RMSideSlopes::FirstHit(World, Edge + FVector(0.f, 0.f, 150.f) + Out * 5.f, Edge + Out * 5.f - FVector(0.f, 0.f, 10.f), Self, Dist, Pass, Edge, Out, true)
		!= RMSideSlopes::EHit::None)
	{
		RMSideSlopes::LastHit = TEXT("(above the edge) ") + RMSideSlopes::LastHit;
		return 0.f;
	}
	// Down the bank from the edge: where it meets the ground, unless a road / intersection is in the way first.
	const FVector Dir = (Out * Run - FVector(0.f, 0.f, 1.f)).GetSafeNormal();
	const FVector Start = Edge + Out * 2.f;
	// Half a metre past the limit: ground exactly at the limit (a road raised exactly 8 m, or 16 m) still counts.
	switch (RMSideSlopes::FirstHit(World, Start, Start + Dir * (MaxDrop + 50.f) * SlopeLen, Self, Dist, Pass, Edge, Out, false, bTerrainOnly))
	{
	case RMSideSlopes::EHit::Ground:
		return FMath::Min(Dist / SlopeLen + SlopeEmbed, MaxDrop + SlopeEmbed);
	case RMSideSlopes::EHit::None:
		return SlopeTooDeepMark; // no ground within the limit: no banks at all (no half banks)
	default:
		return 0.f;
	}
}

void ARMBuildableRoad::MeasureSlopes(TArray<FVector2D>& OutLeft, TArray<FVector2D>& OutRight, TOptional<FRMSlopeKinds> Kinds) const
{
	const FRMSlopeKinds SideKinds = Kinds.Get(GetSlopeKinds());
	RMPerf::FScope Perf(TEXT("side slopes measuring"), GetName());
	OutLeft.Reset();
	OutRight.Reset();
	UWorld* World = GetWorld();
	TArray<FRMFrame> Frames;
	GetWorldFrames(Frames, 100.f);
	if (!World || Frames.Num() < 2)
	{
		return;
	}
	const float Total = Frames.Last().Dist;
	const int32 Steps = FMath::Max(1, FMath::CeilToInt(Total / SlopeSampleStep));
	// Roads joined to each end (end to end): near that end the traces pass through them (the trace at the joint itself
	// would meet the next road's end and leave the bank out there).
	TArray<const AActor*> Joined[2];
	for (int32 End = 0; End < 2; ++End)
	{
		FVector EndPos, EndOut;
		GetEndWorld(End, EndPos, EndOut);
		for (TActorIterator<ARMBuildableRoad> It(World); It; ++It)
		{
			const ARMBuildableRoad* Other = *It;
			if (Other == this || Other->IsActorBeingDestroyed() || FVector::Dist(Other->GetActorLocation(), EndPos) > Other->GetLength() + 3000.f)
			{
				continue;
			}
			for (int32 OtherEnd = 0; OtherEnd < 2; ++OtherEnd)
			{
				FVector P, O;
				Other->GetEndWorld(OtherEnd, P, O);
				if (FVector::Dist(P, EndPos) <= RMRoadUtils::JoinTolerance)
				{
					Joined[End].AddUnique(Other);
				}
			}
		}
		// An intersection this end joins (one of its mouths here): its banks carry on from the road's.
		for (TActorIterator<ARMBuildableIntersection> It(World); It; ++It)
		{
			if (It->IsActorBeingDestroyed() || FVector::Dist(It->GetActorLocation(), EndPos) > 20000.f)
			{
				continue;
			}
			TArray<FRMRoadEnd> Ends;
			It->GetWorldEnds(Ends);
			for (const FRMRoadEnd& E : Ends)
			{
				if (FVector::Dist(E.Center, EndPos) <= RMRoadUtils::JoinTolerance)
				{
					Joined[End].AddUnique(*It);
				}
			}
		}
	}
	const TArray<const AActor*> NoPass;
	const float JoinReach = 300.f; // how far from the end the joined roads are passed through
	int32 Banks = 0;
	for (int32 K = 0; K <= Steps; ++K)
	{
		const float D = Total * K / Steps;
		const FRMFrame F = RMSideSlopes::FrameAtDist(Frames, D);
		const TArray<const AActor*>& Pass = D <= JoinReach ? Joined[0] : (D >= Total - JoinReach ? Joined[1] : NoPass);
		for (const float Side : { -1.f, 1.f })
		{
			const FVector Out = FVector(F.Right.X, F.Right.Y, 0.f).GetSafeNormal() * Side;
			const FVector Edge = F.Pos + F.Right * (GetRoadWidth() * 0.5f * Side);
			const uint8 Kind = SideKinds.KindOf(Side < 0.f ? 0 : 1);
			// An arch bridge's side is not measured: its wall goes down to the arch, wherever the ground is.
			const float Drop = Kind == RMSlopeKind::Arch ? ArchDropAt(D, Total)
				: (Kind == RMSlopeKind::Bridge ? 0.f : MeasureBankAt(World, Edge, Out, this, Pass, Kind)); // a bridge: MeasureBridge below
			Banks += Drop > 0.f ? 1 : 0;
			if (K == 0 || K == Steps)
			{
				// Ends: what the bank stopped on (found the missing end triangle after a cut, 2026-11-28; Verbose since).
				UE_LOG(LogRoadMaker, Verbose, TEXT("%s: side slope at the %s end, %s side: drop %.0f cm, %d joined piece(s), stopped on %s"), *GetName(),
					K == 0 ? TEXT("start") : TEXT("end"), Side < 0.f ? TEXT("left") : TEXT("right"), Drop, Pass.Num(), *RMSideSlopes::LastHit);
			}
			(Side < 0.f ? OutLeft : OutRight).Add(FVector2D(D, Drop));
		}
	}
	UE_LOG(LogRoadMaker, Verbose, TEXT("%s: side slopes measured, %d of %d samples with a bank"), *GetName(), Banks, (Steps + 1) * 2);
	// An arch bridge on pillars: both sides from its own measuring.
	if (SideKinds.KindOf(0) == RMSlopeKind::Bridge || SideKinds.KindOf(1) == RMSlopeKind::Bridge)
	{
		MeasureBridge(OutLeft, OutRight);
	}
}

float ARMBuildableRoad::ArchDropBetween(float Dist, float From, float To, float Crown)
{
	// A circle segment through both supports (the springings) and the crown in the middle.
	const float Span = FMath::Max(To - From, 1.f);
	const float Half = Span * 0.5f;
	const float Rise = FMath::Max(Span * ArchRiseRatio, 1.f);
	const float Radius = (Half * Half + Rise * Rise) / (2.f * Rise);
	const float X = FMath::Clamp(Dist, From, To) - From - Half;
	const float Above = FMath::Sqrt(FMath::Max(Radius * Radius - X * X, 0.f)) - (Radius - Rise); // 0 at the supports, Rise in the middle
	return Crown + Rise - Above;
}

float ARMBuildableRoad::ArchDropAt(float Dist, float Total) const
{
	return ArchDropBetween(Dist, 0.f, Total, FMath::Max(mRoadHeight, 10.f) + ArchCrownBelow);
}

void ARMBuildableRoad::MeasureBridge(TArray<FVector2D>& OutLeft, TArray<FVector2D>& OutRight) const
{
	OutLeft.Reset();
	OutRight.Reset();
	UWorld* World = GetWorld();
	TArray<FRMFrame> Frames;
	GetWorldFrames(Frames, 100.f);
	if (!World || Frames.Num() < 2)
	{
		return;
	}
	const float Total = Frames.Last().Dist;
	const float Crown = FMath::Max(mRoadHeight, 10.f) + ArchCrownBelow;
	const float H = GetRoadWidth() * 0.5f;
	const TArray<const AActor*> NoPass;
	// Straight down to the terrain on both edges at a distance along (rocks ignored); false if either misses it.
	auto Reach = [&](float D, float OutDrop[2])
	{
		const FRMFrame F = RMSideSlopes::FrameAtDist(Frames, D);
		for (int32 Side = 0; Side < 2; ++Side)
		{
			const float Sign = Side == 0 ? -1.f : 1.f;
			const FVector Out = FVector(F.Right.X, F.Right.Y, 0.f).GetSafeNormal() * Sign;
			OutDrop[Side] = MeasureBankAt(World, F.Pos + F.Right * (H * Sign), Out, this, NoPass, RMSlopeKind::Straight, true);
			if (OutDrop[Side] <= 0.f)
			{
				return false;
			}
		}
		return true;
	};
	// Real-world rule of thumb (2026-12-08): the cheapest span is about the piers' height. Span = the road's average
	// height over the terrain, 20 to 60 m; a pillar as thick as a tenth of the span or a fifteenth of its own height,
	// 2 to 8 m.
	float HeightSum = 0.f;
	int32 HeightCount = 0;
	const int32 Probes = FMath::Clamp(FMath::CeilToInt(Total / 1000.f), 2, 64);
	for (int32 K = 0; K <= Probes; ++K)
	{
		float Drop[2];
		if (Reach(Total * K / Probes, Drop))
		{
			HeightSum += (Drop[0] + Drop[1]) * 0.5f;
			++HeightCount;
		}
	}
	// (2026-12-08, seen in game: twice that, and pillars twice as thick.)
	const float Span = FMath::Clamp(HeightCount > 0 ? HeightSum / HeightCount * BridgeSpanPerHeight : BridgeSpanMin, BridgeSpanMin, BridgeSpanMax);
	auto Thickness = [&](const float Drop[2]) { return FMath::Clamp(FMath::Max(Span / 10.f, FMath::Max(Drop[0], Drop[1]) / 15.f), BridgePillarMin, BridgePillarMax); };
	// Solid parts along the road: pillars spread evenly between the ends, and a half pillar at an end joined to another
	// bridge piece (the two halves make one pillar where a bridge was cut).
	struct FSolid { float From; float To; float Drop[2]; };
	TArray<FSolid> Solids;
	for (int32 End = 0; End < 2; ++End)
	{
		FVector EndPos, EndOut;
		GetEndWorld(End, EndPos, EndOut);
		bool bJoinedBridge = false;
		for (TActorIterator<ARMBuildableRoad> It(World); It && !bJoinedBridge; ++It)
		{
			const ARMBuildableRoad* Other = *It;
			if (Other == this || Other->IsActorBeingDestroyed() || !Other->mSideSlopes || (Other->mSlopeBridge & 3) == 0
				|| FVector::Dist(Other->GetActorLocation(), EndPos) > Other->GetLength() + 3000.f)
			{
				continue;
			}
			for (int32 OtherEnd = 0; OtherEnd < 2; ++OtherEnd)
			{
				FVector P, O;
				Other->GetEndWorld(OtherEnd, P, O);
				bJoinedBridge |= FVector::Dist(P, EndPos) <= RMRoadUtils::JoinTolerance;
			}
		}
		FSolid S;
		if (bJoinedBridge && Reach(End == 0 ? 0.f : Total, S.Drop))
		{
			const float Half = Thickness(S.Drop) * 0.5f;
			S.From = End == 0 ? 0.f : Total - Half;
			S.To = End == 0 ? Half : Total;
			Solids.Add(S);
		}
	}
	const int32 Spans = FMath::Max(1, FMath::RoundToInt(Total / Span));
	int32 Reaching = 0;
	for (int32 K = 1; K < Spans; ++K)
	{
		FSolid S;
		const float D = Total * K / Spans;
		const bool bReaches = Reach(D, S.Drop);
		if (bReaches)
		{
			const float Half = Thickness(S.Drop) * 0.5f;
			S.From = D - Half;
			S.To = D + Half;
			Solids.Add(S);
			++Reaching;
		}
		UE_LOG(LogRoadMaker, Verbose, TEXT("%s: bridge pillar at %.0f m: %s"), *GetName(), D / 100.f, bReaches ? TEXT("reaches the terrain") : TEXT("left out"));
	}
	Solids.Sort([](const FSolid& A, const FSolid& B) { return A.From < B.From; });
	// Arches between the solid parts (or the road's ends).
	TArray<float> Gaps = { 0.f };
	for (const FSolid& S : Solids)
	{
		Gaps.Add(S.From);
		Gaps.Add(S.To);
	}
	Gaps.Add(Total);
	auto ArchAt = [&](float D)
	{
		for (int32 I = 0; I + 1 < Gaps.Num(); I += 2)
		{
			if (D <= Gaps[I + 1] + 0.5f || I + 2 >= Gaps.Num())
			{
				return ArchDropBetween(D, Gaps[I], FMath::Max(Gaps[I + 1], Gaps[I] + 1.f), Crown);
			}
			if (D < Gaps[I + 2])
			{
				// Inside a solid part: as deep as the deeper of the arches beside it.
				return FMath::Max(ArchDropBetween(Gaps[I + 1], Gaps[I], FMath::Max(Gaps[I + 1], Gaps[I] + 1.f), Crown),
					I + 3 < Gaps.Num() ? ArchDropBetween(Gaps[I + 2], Gaps[I + 2], FMath::Max(Gaps[I + 3], Gaps[I + 2] + 1.f), Crown) : Crown);
			}
		}
		return Crown;
	};
	// Samples: about every metre along the arches, and a sharp step at each solid part's faces.
	TArray<float> Ds;
	const int32 Steps = FMath::Max(2, FMath::CeilToInt(Total / 100.f));
	for (int32 K = 0; K <= Steps; ++K)
	{
		Ds.Add(Total * K / Steps);
	}
	for (const FSolid& S : Solids)
	{
		for (const float D : { S.From - 1.f, S.From, S.To, S.To + 1.f })
		{
			Ds.Add(FMath::Clamp(D, 0.f, Total));
		}
	}
	Ds.Sort();
	for (int32 I = Ds.Num() - 1; I > 0; --I)
	{
		if (Ds[I] - Ds[I - 1] < 0.5f)
		{
			Ds.RemoveAt(I);
		}
	}
	for (const float D : Ds)
	{
		const FSolid* In = nullptr;
		for (const FSolid& S : Solids)
		{
			if (D >= S.From - 0.25f && D <= S.To + 0.25f)
			{
				In = &S;
			}
		}
		for (int32 Side = 0; Side < 2; ++Side)
		{
			// A pillar goes down to the terrain (at least to the arches' springing beside it).
			const float Drop = In ? FMath::Max(In->Drop[Side], ArchAt(D)) : ArchAt(D);
			(Side == 0 ? OutLeft : OutRight).Add(FVector2D(D, Drop));
		}
	}
	UE_LOG(LogRoadMaker, Verbose, TEXT("%s: bridge, span %.0f m, %d of %d pillar(s) reach the terrain, %d solid part(s)"), *GetName(), Span / 100.f,
		Reaching, Spans - 1, Solids.Num());
}

float ARMBuildableRoad::SlopeDropAt(const TArray<FVector2D>& Samples, float Dist)
{
	if (Samples.Num() == 0)
	{
		return 0.f;
	}
	// Too-deep marks (negative) count as no bank.
	if (Dist <= Samples[0].X)
	{
		return FMath::Max(0.f, float(Samples[0].Y));
	}
	for (int32 I = 1; I < Samples.Num(); ++I)
	{
		if (Samples[I].X >= Dist)
		{
			const FVector2D& A = Samples[I - 1];
			const FVector2D& B = Samples[I];
			return FMath::Lerp(FMath::Max(0.f, float(A.Y)), FMath::Max(0.f, float(B.Y)), float((Dist - A.X) / FMath::Max(B.X - A.X, double(KINDA_SMALL_NUMBER))));
		}
	}
	return FMath::Max(0.f, float(Samples.Last().Y));
}

bool ARMBuildableRoad::SlopeCapAt(int32 End) const
{
	if (!mSideSlopes)
	{
		return false;
	}
	for (const TArray<FVector2D>* Samples : { &mSlopeLeft, &mSlopeRight })
	{
		if (Samples->Num() > 0 && (End == 0 ? (*Samples)[0].Y : Samples->Last().Y) > 0.5f)
		{
			return true;
		}
	}
	return false;
}

bool ARMBuildableRoad::SlopeTooDeep(const TArray<FVector2D>& Left, const TArray<FVector2D>& Right)
{
	for (const TArray<FVector2D>* Samples : { &Left, &Right })
	{
		for (const FVector2D& S : *Samples)
		{
			if (S.Y < 0.f)
			{
				return true;
			}
		}
	}
	return false;
}

void ARMBuildableRoad::SlopeCovered(const TArray<FRMFrame>& Frames, TArray<bool>& OutLeft, TArray<bool>& OutRight) const
{
	OutLeft.Reset();
	OutRight.Reset();
	if (!mSideSlopes || Frames.Num() < 2)
	{
		return;
	}
	const float Total = FMath::Max(Frames.Last().Dist, 1.f);
	for (int32 SideIndex = 0; SideIndex < 2; ++SideIndex)
	{
		const TArray<FVector2D>& Samples = SideIndex == 0 ? mSlopeLeft : mSlopeRight;
		TArray<bool>& Out = SideIndex == 0 ? OutLeft : OutRight;
		if (Samples.Num() < 2)
		{
			continue;
		}
		// As BuildSlopeMesh: frame distances mapped onto the samples' length.
		const float Scale = float(Samples.Last().X) / Total;
		for (int32 I = 0; I + 1 < Frames.Num(); ++I)
		{
			const float A = Frames[I].Dist * Scale, B = Frames[I + 1].Dist * Scale;
			float MinDrop = FMath::Min(SlopeDropAt(Samples, A), SlopeDropAt(Samples, B));
			for (const FVector2D& S : Samples)
			{
				if (S.X > A && S.X < B)
				{
					MinDrop = FMath::Min(MinDrop, FMath::Max(0.f, float(S.Y)));
				}
			}
			// Covered by the bank all along: the side face is hidden (the bank starts on its top edge), left out.
			Out.Add(MinDrop > 0.5f);
		}
	}
}

void ARMBuildableRoad::BuildSlopeMesh(const TArray<FVector2D>& Left, const TArray<FVector2D>& Right, FRMMesh& Out, bool bBanksOnly,
	TOptional<FRMSlopeKinds> Kinds) const
{
	// As the road mesh's cross-sections (RebuildMesh), without its chunk cuts.
	TArray<FRMFrame> Frames;
	GetLocalFrames(Frames, mMeshStep);
	RMGeometry::ReduceRoadFrames(Frames, IsWalkingPath());
	if (mStairs)
	{
		RMStairs::AddRiserFrames(Frames);
	}
	BuildSlopeMesh(Left, Right, Frames, Out, bBanksOnly, Kinds);
}

void ARMBuildableRoad::BuildSlopeMesh(const TArray<FVector2D>& Left, const TArray<FVector2D>& Right, const TArray<FRMFrame>& Frames, FRMMesh& Out,
	bool bBanksOnly, TOptional<FRMSlopeKinds> Kinds) const
{
	if (Frames.Num() < 2)
	{
		return;
	}
	const float H = GetRoadWidth() * 0.5f;
	// Each side normal, steep or straight (1.8.0).
	const FRMSlopeKinds SideKinds = Kinds.Get(GetSlopeKinds());
	const float RunL = SlopeRunFor(SideKinds.KindOf(0));
	const float RunR = SlopeRunFor(SideKinds.KindOf(1));
	const float Total = Frames.Last().Dist;
	// The road body's blocks carried on: rows counted down the bank from the edge, the same blocks along.
	const RMGeometry::FRMSideUV Layout = RMGeometry::MakeSideUV(GetShownLook() == 2 && !mStairs, Total);
	RMGeometry::PadSideUV(Out);
	const int32 OutFirst = Out.Vertices.Num();
	const int32 OutFirstTriangle = Out.Triangles.Num();
	// Each side's foot and drop at every cross-section, for the floor under the embankment.
	TArray<FVector> FrameFoot[2];
	TArray<float> FrameDrop[2];
	// Arch bridges (1.8.0): every point's foot and its frame (the arch's underside follows them, pillars included).
	TArray<FVector> AllFoot[2];
	TArray<float> AllDist[2];
	TArray<FVector> AllFwd[2];
	// Stairs (1.9.0): the banks start on the line through the steps' inner corners, so the steps stand on them.
	TArray<FVector2D> StairsLine;
	if (mStairs)
	{
		RMStairs::InnerLine(Frames, StairsLine);
	}
	const bool bWholeArch = RMSlopeKind::IsWholeRoad(SideKinds.KindOf(0)) && RMSlopeKind::IsWholeRoad(SideKinds.KindOf(1));
	for (const float Side : { -1.f, 1.f })
	{
		const TArray<FVector2D>& Samples = Side < 0.f ? Left : Right;
		if (Samples.Num() < 2)
		{
			continue;
		}
		const float BankRun = Side < 0.f ? RunL : RunR; // this side's bank
		const float SlopeLen = FMath::Sqrt(1.f + BankRun * BankRun);
		// Points along: every cross-section of the road (the bank's top edge is the road's edge, same corners), and the
		// samples between them (where the ground under the foot changes; on the chord between the two cross-sections,
		// so the edge stays the road's).
		struct FPt { float Dist; float Drop; bool bMust; FVector Edge = FVector::ZeroVector; FVector Foot = FVector::ZeroVector; FVector Out = FVector::ZeroVector; FVector Normal = FVector::UpVector; };
		TArray<FPt> Pts;
		int32 S = 0;
		for (int32 I = 0; I < Frames.Num(); ++I)
		{
			const float D = Frames[I].Dist;
			while (S < Samples.Num() && Samples[S].X < D - 5.f)
			{
				if (I > 0 && Samples[S].X > Frames[I - 1].Dist + 5.f)
				{
					Pts.Add({ float(Samples[S].X), SlopeDropAt(Samples, float(Samples[S].X)), false });
				}
				++S;
			}
			while (S < Samples.Num() && Samples[S].X <= D + 5.f)
			{
				++S;
			}
			Pts.Add({ D, SlopeDropAt(Samples, FMath::Clamp(D / FMath::Max(Total, 1.f) * Samples.Last().X, 0.f, Samples.Last().X)), true });
		}
		for (FPt& P : Pts)
		{
			const FRMFrame F = RMSideSlopes::FrameAtDist(Frames, P.Dist);
			P.Out = F.Right * Side;
			P.Edge = F.Pos + P.Out * H;
			// Straight down and level out (as measured, and as an intersection's banks): on a sloped road the foot is not
			// shifted along the road, so the banks of two pieces (or a road and an intersection) meet flush.
			P.Foot = P.Edge + P.Out * (BankRun * P.Drop) - FVector::UpVector * P.Drop;
			P.Normal = (P.Out + FVector::UpVector * BankRun).GetSafeNormal(); // square to the bank, up and out
			if (mStairs)
			{
				P.Edge.Z = RMStairs::HeightAt(StairsLine, P.Dist);
				P.Foot.Z = FMath::Min(P.Foot.Z, P.Edge.Z);
			}
		}
		// The inner side of a tight curve: feet that would cross are pulled together (a valley line, no bow tie).
		{
			TArray<FVector> Feet, Tops;
			for (const FPt& P : Pts)
			{
				Feet.Add(P.Foot);
				Tops.Add(P.Edge);
			}
			RMGeometry::UntangleFeet(Feet, 0, Feet.Num() - 1, &Tops);
			for (int32 I = 0; I < Pts.Num(); ++I)
			{
				Pts[I].Foot = Feet[I];
			}
		}
		for (const FPt& P : Pts)
		{
			if (P.bMust)
			{
				FrameFoot[Side < 0.f ? 0 : 1].Add(P.Foot);
				FrameDrop[Side < 0.f ? 0 : 1].Add(P.Drop);
			}
			AllFoot[Side < 0.f ? 0 : 1].Add(P.Foot);
			AllDist[Side < 0.f ? 0 : 1].Add(P.Dist);
			AllFwd[Side < 0.f ? 0 : 1].Add(RMSideSlopes::FrameAtDist(Frames, P.Dist).Fwd);
		}
		auto Has = [&](int32 I) { return Pts[I].Drop > 0.5f; };
		// Optional points kept where the foot bends (10 cm: the foot is 30 cm into the ground) or a bank starts / ends.
		TArray<int32> Kept = { 0 };
		for (int32 J = 1; J < Pts.Num(); ++J)
		{
			if (Pts[J].bMust || J == Pts.Num() - 1 || Has(J) != Has(J + 1) || Has(J) != Has(J - 1))
			{
				Kept.Add(J);
				continue;
			}
			// Skip J if the foot from the last kept point to the next must point stays within 10 cm of it.
			int32 Next = J + 1;
			while (Next < Pts.Num() - 1 && !Pts[Next].bMust)
			{
				++Next;
			}
			const int32 Last = Kept.Last();
			const float T = (Pts[J].Dist - Pts[Last].Dist) / FMath::Max(Pts[Next].Dist - Pts[Last].Dist, 1.f);
			if (FVector::Dist(FMath::Lerp(Pts[Last].Foot, Pts[Next].Foot, T), Pts[J].Foot) > 10.f)
			{
				Kept.Add(J);
			}
		}
		TArray<int32> VE, VF;
		for (const int32 I : Kept)
		{
			const FVector& Normal = Pts[I].Normal;
			// Along the bank (as Normal x Out, which is zero on a straight wall: its normal is Out).
			const FVector Tangent = FVector::CrossProduct(FVector::UpVector, Pts[I].Out).GetSafeNormal();
			VE.Add(Out.AddVertex(Pts[I].Edge, Normal, FVector2D(Pts[I].Dist / 400.f, 0.f), Tangent));
			RMGeometry::AddSideUV(Out, Layout, 0.f, Pts[I].Dist / 100.f);
			VF.Add(Out.AddVertex(Pts[I].Foot, Normal, FVector2D(Pts[I].Dist / 400.f, Pts[I].Drop * SlopeLen / 400.f), Tangent));
			RMGeometry::AddSideUV(Out, Layout, Pts[I].Drop * SlopeLen / 100.f, Pts[I].Dist / 100.f);
		}
		for (int32 K = 0; K + 1 < Kept.Num(); ++K)
		{
			const int32 A = Kept[K], B = Kept[K + 1];
			if (!Has(A) && !Has(B))
			{
				continue;
			}
			const FVector& Normal = Pts[A].Normal;
			if (Has(B))
			{
				Out.AddTriangle(VE[K], VE[K + 1], VF[K + 1], Normal);
			}
			if (Has(A)) // where one end has no bank its foot is its edge: a wedge
			{
				Out.AddTriangle(VE[K], VF[K + 1], VF[K], Normal);
			}
		}
	}
	const float Height = FMath::Max(mRoadHeight, 10.f);
	// Floor: the embankment closed underneath, foot to foot (or to the slab's bottom corner on a side without a bank),
	// facing down: the cap's lower edge carried along the road. No hollow to see or walk into where the ground dips.
	{
		const float SideFloor[2] = { -1.f, 1.f };
		bool bAnyBank = false;
		for (int32 S = 0; S < 2; ++S)
		{
			for (const float D : FrameDrop[S])
			{
				bAnyBank |= D > 0.5f;
			}
		}
		bAnyBank &= !bBanksOnly; // the tool's cage: the banks only
		// An arch bridge: its underside from foot to foot at every point (arches and pillar faces), each quad flat with
		// its own normal (down under the arches, along the road on a pillar's faces).
		if (bAnyBank && bWholeArch && AllFoot[0].Num() == AllFoot[1].Num() && AllFoot[0].Num() >= 2)
		{
			for (int32 I = 0; I + 1 < AllFoot[0].Num(); ++I)
			{
				const FVector A = AllFoot[0][I], B = AllFoot[1][I], C = AllFoot[1][I + 1], D = AllFoot[0][I + 1];
				const float Rising = ((C.Z + D.Z) - (A.Z + B.Z)) * 0.5f; // the underside going up (+) or down along the road
				const FVector Fwd = AllFwd[0][I];
				// Faces down, and back the way it rises from (a pillar's face looks into its arch).
				const FVector Want = (FVector::DownVector + Fwd * (Rising > 0.f ? 1.f : -1.f) * FMath::Min(FMath::Abs(Rising) / 10.f, 4.f)).GetSafeNormal();
				FVector N = FVector::CrossProduct(B - A, D - A).GetSafeNormal();
				if (N.IsNearlyZero())
				{
					continue;
				}
				if (FVector::DotProduct(N, Want) < 0.f)
				{
					N = -N;
				}
				const int32 V0 = Out.AddVertex(A, N, FVector2D(AllDist[0][I] / 400.f, 0.f), Fwd);
				RMGeometry::AddSideUV(Out, Layout, H * 2.f / 100.f, AllDist[0][I] / 100.f, true);
				const int32 V1 = Out.AddVertex(B, N, FVector2D(AllDist[0][I] / 400.f, H * 2.f / 400.f), Fwd);
				RMGeometry::AddSideUV(Out, Layout, 0.f, AllDist[0][I] / 100.f, true);
				const int32 V2 = Out.AddVertex(C, N, FVector2D(AllDist[0][I + 1] / 400.f, H * 2.f / 400.f), Fwd);
				RMGeometry::AddSideUV(Out, Layout, 0.f, AllDist[0][I + 1] / 100.f, true);
				const int32 V3 = Out.AddVertex(D, N, FVector2D(AllDist[0][I + 1] / 400.f, 0.f), Fwd);
				RMGeometry::AddSideUV(Out, Layout, H * 2.f / 100.f, AllDist[0][I + 1] / 100.f, true);
				Out.AddTriangle(V0, V1, V2, N);
				Out.AddTriangle(V0, V2, V3, N);
			}
			bAnyBank = false; // not the plain floor too
		}
		const int32 FloorFirst = bAnyBank ? Out.Vertices.Num() : INDEX_NONE;
		TArray<int32> VL, VR;
		TArray<bool> Any;
		for (int32 I = 0; bAnyBank && I < Frames.Num(); ++I)
		{
			FVector P[2];
			bool bAny = false;
			for (int32 S = 0; S < 2; ++S)
			{
				const bool bBank = FrameDrop[S].IsValidIndex(I) && FrameDrop[S][I] > 0.5f && FrameFoot[S].IsValidIndex(I);
				P[S] = bBank ? FrameFoot[S][I] : Frames[I].Pos + Frames[I].Right * (H * SideFloor[S]) - Frames[I].Up * Height;
				bAny |= bBank;
			}
			Any.Add(bAny);
			const FVector Tangent = Frames[I].Fwd;
			VL.Add(Out.AddVertex(P[0], FVector::DownVector, FVector2D(Frames[I].Dist / 400.f, 0.f), Tangent));
			RMGeometry::AddSideUV(Out, Layout, (P[0] - Frames[I].Pos).Size() / 100.f, Frames[I].Dist / 100.f, true);
			VR.Add(Out.AddVertex(P[1], FVector::DownVector, FVector2D(Frames[I].Dist / 400.f, FVector::Dist(P[0], P[1]) / 400.f), Tangent));
			RMGeometry::AddSideUV(Out, Layout, (P[1] - Frames[I].Pos).Size() / 100.f, Frames[I].Dist / 100.f, true);
		}
		for (int32 I = 0; I + 1 < Any.Num(); ++I)
		{
			if (Any[I] || Any[I + 1])
			{
				Out.AddTriangle(VL[I], VR[I], VR[I + 1], FVector::DownVector);
				Out.AddTriangle(VL[I], VR[I + 1], VL[I + 1], FVector::DownVector);
			}
		}
		(void)FloorFirst;
	}
	// Embankment caps: the road's cross-section widened to the banks' feet (a trapezoid), down to below the road.
	for (int32 End = 0; !bBanksOnly && End < 2; ++End)
	{
		const float DL = SlopeDropAt(Left, End == 0 ? 0.f : (Left.Num() ? Left.Last().X : 0.f));
		const float DR = SlopeDropAt(Right, End == 0 ? 0.f : (Right.Num() ? Right.Last().X : 0.f));
		if (DL <= 0.5f && DR <= 0.5f)
		{
			continue;
		}
		const FRMFrame& EF = End == 0 ? Frames[0] : Frames.Last();
		TArray<FVector2D> Profile = { FVector2D(-H, 0.f), FVector2D(H, 0.f) };
		int32 FootR = INDEX_NONE, FootL = INDEX_NONE;
		if (DR > 0.5f)
		{
			FootR = Profile.Num();
			Profile.Add(FVector2D(H + RunR * DR, -DR));
		}
		if (DR < Height)
		{
			Profile.Add(FVector2D(H, -Height));
		}
		if (DL < Height)
		{
			Profile.Add(FVector2D(-H, -Height));
		}
		if (DL > 0.5f)
		{
			FootL = Profile.Num();
			Profile.Add(FVector2D(-H - RunL * DL, -DL));
		}
		const int32 CapFirst = Out.Vertices.Num();
		RMGeometry::AddProfileCap(EF, Profile, End == 1, mUVScale, Out);
		// The feet exactly where the banks end (straight down, see above), not in the tilted cross-section's plane.
		if (FootR != INDEX_NONE)
		{
			Out.Vertices[CapFirst + FootR] = EF.Pos + EF.Right * (H + RunR * DR) - FVector::UpVector * DR;
		}
		if (FootL != INDEX_NONE)
		{
			Out.Vertices[CapFirst + FootL] = EF.Pos - EF.Right * (H + RunL * DL) - FVector::UpVector * DL;
		}
		RMGeometry::SideUVsFromCap(Out, Layout, CapFirst, mUVScale);
	}
	RMGeometry::WrapSideUV(Out, Layout, OutFirst, OutFirstTriangle);
}

void ARMBuildableRoad::RemeasureSlopes(float Delay)
{
	if (!HasAuthority() || !mSideSlopes)
	{
		return;
	}
	GetWorldTimerManager().SetTimer(mSlopeRemeasureTimer, FTimerDelegate::CreateWeakLambda(this, [this]()
	{
		mSlopeKey = 0; // measured again on the next tick
		RequestSlopeMeasure();
	}), FMath::Max(Delay, 0.01f), false);
}

void ARMBuildableRoad::NudgeSlopeNeighbours(AActor* Piece)
{
	UWorld* World = Piece ? Piece->GetWorld() : nullptr;
	if (!World)
	{
		return;
	}
	// Within a bank's reach (8 m down, 12 m out) of the piece's bounds. Half a second later: the new piece's collision
	// is cooked by then.
	// (1.8.0: steep banks reach as far out; straight walls go much further down, but not out.)
	const float Reach = SlopeRun * SlopeMaxDrop + 100.f;
	const FBox Area = Piece->GetComponentsBoundingBox(true).ExpandBy(FVector(Reach, Reach, SlopeMaxDropStraight + 100.f));
	int32 Nudged = 0;
	for (TActorIterator<ARMBuildableRoad> It(World); It; ++It)
	{
		if (*It != Piece && It->HasSideSlopes() && !It->IsActorBeingDestroyed() && Area.Intersect(It->GetComponentsBoundingBox(true)))
		{
			It->RemeasureSlopes(0.5f);
			++Nudged;
		}
	}
	for (TActorIterator<ARMBuildableIntersection> It(World); It; ++It)
	{
		if (*It != Piece && It->HasSideSlopes() && !It->IsActorBeingDestroyed() && Area.Intersect(It->GetComponentsBoundingBox(true)))
		{
			It->RemeasureSlopes(0.5f);
			++Nudged;
		}
	}
	if (Nudged > 0)
	{
		UE_LOG(LogRoadMaker, Verbose, TEXT("%s: %d banked neighbours measure again"), *Piece->GetName(), Nudged);
	}
}

void ARMBuildableRoad::RevalidateVehiclePathsSoon(AActor* Piece)
{
	UWorld* World = Piece ? Piece->GetWorld() : nullptr;
	if (!World || !Piece->HasAuthority())
	{
		return;
	}
	FTimerHandle Handle;
	World->GetTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(Piece, [Piece]()
	{
		if (AFGVehicleSubsystem* Vehicles = AFGVehicleSubsystem::Get(Piece->GetWorld()))
		{
			Vehicles->InvalidateVehiclePathsInVolume(Piece->GetComponentsBoundingBox(true).ExpandBy(200.f));
		}
	}), 1.5f, false);
}
