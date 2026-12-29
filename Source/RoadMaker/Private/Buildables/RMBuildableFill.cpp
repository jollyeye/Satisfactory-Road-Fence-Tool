#include "Buildables/RMBuildableFill.h"
#include "Buildables/RMBuildableRoad.h"
#include "Buildables/RMSwatchGroupRoads.h"
#include "Buildables/RMStairs.h"
#include "EngineUtils.h"
#include "Engine/World.h"
#include "ProceduralMeshComponent.h"
#include "RoadMakerModule.h"
#include "Net/UnrealNetwork.h"
#include "FGFactoryColoringTypes.h"

ARMBuildableFill::ARMBuildableFill(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	// Paintable like roads (same "Roads" default swatch).
	mAllowColoring = true;
	mSwatchGroup = URMSwatchGroup_Roads::StaticClass();
}

void ARMBuildableFill::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ARMBuildableFill, mOutline);
	DOREPLIFETIME(ARMBuildableFill, mHeight);
	DOREPLIFETIME(ARMBuildableFill, mStairs);
	DOREPLIFETIME(ARMBuildableFill, mLoft);
	DOREPLIFETIME(ARMBuildableFill, mTreads);
}

void ARMBuildableFill::SetOutline(const TArray<FVector>& LocalOutline, float Height)
{
	mOutline = LocalOutline;
	mHeight = FMath::Clamp(Height, 20.f, 1000.f);
	if (HasActorBegunPlay())
	{
		RebuildMesh();
	}
}

void ARMBuildableFill::SetStairs(bool bStairs)
{
	if (bStairs == mStairs)
	{
		return;
	}
	mStairs = bStairs;
	if (HasActorBegunPlay())
	{
		TArray<FVector> Ring;
		GetWorldOutline(Ring);
		FindStepsBeside(GetWorld(), Ring, GetActorLocation().Z, mTreads);
		RebuildMesh();
		ForceNetUpdate(); // built pieces are net dormant (issue #21)
	}
}

void ARMBuildableFill::FindStepsBeside(UWorld* World, const TArray<FVector>& WorldRing, double BaseZ, TArray<float>& Out)
{
	Out.Reset();
	if (!World || WorldRing.Num() < 3)
	{
		return;
	}
	const FBox Box = FBox(WorldRing).ExpandBy(50.0);
	TArray<TArray<float>> Found;
	for (TActorIterator<ARMBuildableRoad> It(World); It; ++It)
	{
		const ARMBuildableRoad* Road = *It;
		if (!Road->HasStairs() || Road->GetIsDismantled() || Road->IsActorBeingDestroyed() || Road->IsHidden()
			|| !Box.Intersect(Road->GetComponentsBoundingBox(true)))
		{
			continue;
		}
		TArray<FRMFrame> Frames;
		Road->GetWorldFrames(Frames, 100.f);
		// How much of the outline's height runs along the road's sides (at its end it is level: nothing to match).
		double Low = 0.0, High = 0.0;
		bool bTouches = false;
		for (const float Side : { -0.5f, 0.5f })
		{
			for (const FVector& P : WorldRing)
			{
				for (int32 I = 0; I + 1 < Frames.Num(); ++I)
				{
					const FVector A = Frames[I].Pos + Frames[I].Right * (Road->GetRoadWidth() * Side);
					const FVector B = Frames[I + 1].Pos + Frames[I + 1].Right * (Road->GetRoadWidth() * Side);
					if (FMath::PointDistToSegmentSquared(P, A, B) < 100.0) // 10 cm
					{
						Low = bTouches ? FMath::Min(Low, double(P.Z)) : double(P.Z);
						High = bTouches ? FMath::Max(High, double(P.Z)) : double(P.Z);
						bTouches = true;
						break;
					}
				}
			}
		}
		if (High - Low < RMStairs::StepHeight * 0.5f)
		{
			continue;
		}
		RMGeometry::ReduceRoadFrames(Frames, Road->IsWalkingPath()); // as its mesh
		TArray<float> All, Beside;
		RMStairs::TreadHeights(Frames, All);
		for (int32 I = 0; I < All.Num(); ++I)
		{
			// Only the steps that reach the outline.
			if ((I + 1 >= All.Num() || (All[I] + All[I + 1]) * 0.5 > Low) && (I == 0 || (All[I - 1] + All[I]) * 0.5 < High))
			{
				Beside.Add(float(All[I] - BaseZ));
			}
		}
		if (Beside.Num() > 0)
		{
			Found.Add(Beside);
		}
	}
	// The road with the most steps along it first; the others only where they are higher or lower than those before.
	Found.Sort([](const TArray<float>& A, const TArray<float>& B) { return A.Num() > B.Num(); });
	for (const TArray<float>& Treads : Found)
	{
		const float Low = Out.Num() > 0 ? Out[0] : 0.f, High = Out.Num() > 0 ? Out.Last() : 0.f;
		const bool bFirst = Out.Num() == 0;
		for (const float Z : Treads)
		{
			if (bFirst || Z < Low - RMStairs::StepHeight * 0.5f || Z > High + RMStairs::StepHeight * 0.5f)
			{
				Out.Add(Z);
			}
		}
		Out.Sort();
	}
}

void ARMBuildableFill::MatchSteps(UWorld* World, const FTransform& At)
{
	TArray<FVector> Ring;
	for (const FVector& P : mOutline)
	{
		Ring.Add(At.TransformPosition(P));
	}
	TArray<float> Treads;
	FindStepsBeside(World, Ring, At.GetLocation().Z, Treads);
	if (Treads == mTreads)
	{
		return;
	}
	mTreads = Treads;
	if (HasActorBegunPlay() && mStairs)
	{
		RebuildMesh();
		ForceNetUpdate();
	}
}

void ARMBuildableFill::MatchStepsBeside(const ARMBuildableRoad* Road)
{
	if (!Road || !Road->GetWorld())
	{
		return;
	}
	const FBox Box = Road->GetComponentsBoundingBox(true).ExpandBy(50.0);
	for (TActorIterator<ARMBuildableFill> It(Road->GetWorld()); It; ++It)
	{
		if (It->HasStairs() && !It->GetIsDismantled() && !It->IsActorBeingDestroyed() && Box.Intersect(It->GetComponentsBoundingBox(true)))
		{
			It->MatchSteps(Road->GetWorld(), It->GetActorTransform());
		}
	}
}

int32 ARMBuildableFill::GetStepEdges(TArray<FVector>& OutPairs) const
{
	OutPairs.Reset();
	TArray<FVector> Points;
	TArray<int32> Tris;
	if (!GetSurface(Points, Tris, true))
	{
		return 0;
	}
	TArray<float> Treads = mTreads;
	if (!mStairs)
	{
		TArray<FVector> Ring;
		GetWorldOutline(Ring);
		FindStepsBeside(GetWorld(), Ring, GetActorLocation().Z, Treads);
	}
	RMStairs::SurfaceStepEdges(Points, Tris, OutPairs, &Treads);
	return RMStairs::CountSurfaceSteps(Points, &Treads);
}

bool ARMBuildableFill::GetSurface(TArray<FVector>& OutPoints, TArray<int32>& OutTris, bool bForSteps) const
{
	return (mLoft > 0 && RMStairs::LoftSurface(mOutline, mLoft, OutPoints, OutTris)) || RMGeometry::SlabSurface(mOutline, bForSteps ? 100.f : 250.f, OutPoints, OutTris);
}

void ARMBuildableFill::RebuildMesh()
{
	if (mDismantling)
	{
		return; // the dismantle effect holds the meshes as they are (issue #27)
	}
	mMesh->ClearAllMeshSections();
	ClearFarMesh();
	TArray<FVector> Points;
	TArray<int32> Tris;
	const bool bSurface = GetSurface(Points, Tris, mStairs);
	FRMMesh Top, Body;
	if (!bSurface || !RMGeometry::BuildSlab(mOutline, mHeight, mUVScale, Top, Body, 250.f, GetShownLook() == 2 && !mStairs, &Points, &Tris))
	{
		UE_LOG(LogRoadMaker, Warning, TEXT("%s: could not build the fill from %d outline points"), *GetName(), mOutline.Num());
		return;
	}
	Top.ApplyToSection(mMesh, 0, true);
	Body.ApplyToSection(mMesh, 1, true);
	UMaterialInterface* TopMat = LookMaterial(mLookTopMaterials, mTopMaterial);
	UMaterialInterface* BodyMat = LookMaterial(mLookBodyMaterials, mBodyMaterial);
	ApplyMaterial(0, TopMat);
	ApplyMaterial(1, BodyMat);
	FRMMesh FarTop, FarBody;
	if (mStairs)
	{
		FRMMesh Steps, StepsBody;
		RMStairs::BuildOnSurface(Points, Tris, mOutline, mHeight, true, Steps, StepsBody, &mTreads);
		Steps.ApplyToSection(mMesh, 3, false);
		StepsBody.ApplyToSection(mMesh, 4, false);
		for (const int32 S : { 0, 1, 2, 3, 4 })
		{
			ApplyMaterial(S, mBodyMaterial); // the road sides' concrete, whatever look the fill has
		}
		mMesh->SetMeshSectionVisible(0, false);
		mMesh->SetMeshSectionVisible(1, false);
		RMStairs::BuildOnSurface(Points, Tris, mOutline, mHeight, false, FarTop, FarBody, &mTreads);
		ApplyFarSection(FarTop, 0, mBodyMaterial);
		ApplyFarSection(FarBody, 1, mBodyMaterial);
	}
	else if (mLoft > 0)
	{
		ApplyFarSection(Top, 0, TopMat);
		ApplyFarSection(Body, 1, BodyMat);
	}
	// Far: fewer points inside.
	else if (RMGeometry::BuildSlab(mOutline, mHeight, mUVScale, FarTop, FarBody, 800.f, GetShownLook() == 2))
	{
		ApplyFarSection(FarTop, 0, TopMat);
		ApplyFarSection(FarBody, 1, BodyMat);
	}
	ApplyPaint(mCustomizationData);
}

void ARMBuildableFill::GetWorldOutline(TArray<FVector>& OutOutline) const
{
	OutOutline.Reset();
	const FTransform& T = GetActorTransform();
	for (const FVector& P : mOutline)
	{
		OutOutline.Add(T.TransformPosition(P));
	}
}

uint32 ARMBuildableFill::GetShapeKey() const
{
	uint32 Key = GetTypeHash(GetActorLocation()) ^ (GetTypeHash(GetActorRotation().Yaw) * 31u) ^ (GetLook() * 7919u);
	for (const FVector& P : mOutline)
	{
		Key = HashCombine(Key, GetTypeHash(P));
	}
	return HashCombine(HashCombine(Key, GetTypeHash(mHeight)), mStairs ? 5u : 3u);
}

void ARMBuildableFill::ApplyPaint(const FFactoryCustomizationData& Data)
{
	const FResolvedFactoryCustomizationData Resolved(Data, mColorSlot);
	FLinearColor P = Resolved.PrimaryColor;
	FLinearColor S = Resolved.SecondaryColor;
	AdjustColorsForLook(Data, P, S);
	ForEachMeshComponent([&P, &S](UProceduralMeshComponent* M)
	{
		M->SetCustomPrimitiveDataVector4(ARMBuildableRoad::PrimaryColorIndex, FVector4(P.R, P.G, P.B, 1.0));
		M->SetCustomPrimitiveDataVector4(ARMBuildableRoad::SecondaryColorIndex, FVector4(S.R, S.G, S.B, 1.0));
	});
}

void ARMBuildableFill::ApplyCustomizationData_Implementation(const FFactoryCustomizationData& customizationData)
{
	Super::ApplyCustomizationData_Implementation(customizationData);
	ApplyPaint(customizationData);
}

void ARMBuildableFill::ApplyCustomizationData_Native(const FFactoryCustomizationData& customizationData)
{
	Super::ApplyCustomizationData_Native(customizationData);
	ApplyPaint(customizationData);
}
