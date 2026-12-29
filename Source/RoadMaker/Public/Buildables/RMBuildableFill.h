// Gap Fill (1.4.0, asset Build_RoadFill): a slab filling the area between road edges, at the height of the roads around it. Made with the
// fill tool (ARMFillHologram): road / walking path edges and intersection curbs picked around an area, joined where
// they cross or by straight lines. Only the outline is saved; the mesh is rebuilt from it (like an intersection).
#pragma once

#include "CoreMinimal.h"
#include "Buildables/RMBuildableProcedural.h"
#include "RMBuildableFill.generated.h"

UCLASS()
class ROADMAKER_API ARMBuildableFill : public ARMBuildableProcedural
{
	GENERATED_BODY()

public:
	ARMBuildableFill(const FObjectInitializer& ObjectInitializer);

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual void RebuildMesh() override;

	/** The top outline in actor space (closed: the last point joins the first) and the slab thickness. */
	void SetOutline(const TArray<FVector>& LocalOutline, float Height);
	/**
	 * Before begin play: the outline is two curves (1.9.0, the Stairs tool): its first Points points one, the rest, backwards, the
	 * other. The surface runs straight between them instead of being smoothed.
	 */
	void SetLoft(int32 Points) { mLoft = Points; }

	/** Drawn as stairs (1.9.0): concrete steps along the surface's height lines, walked on the even surface (RMStairs). */
	bool HasStairs() const { return mStairs; }
	/** Server (or before begin play): steps, or the plain surface. */
	void SetStairs(bool bStairs);
	/** The even top surface (actor space). bForSteps: a finer one, so the steps' edges run smoothly. */
	bool GetSurface(TArray<FVector>& OutPoints, TArray<int32>& OutTris, bool bForSteps) const;
	/**
	 * Server: takes over the step heights of stairs roads along the outline, so the steps run on into each other. With the actor's
	 * transform, as this also runs before begin play.
	 */
	void MatchSteps(UWorld* World, const FTransform& At);
	/** Server: the same for every fill with stairs beside a road that has just got or lost its steps. */
	static void MatchStepsBeside(const class ARMBuildableRoad* Road);
	/** The tread heights of the stairs roads along an outline (world), less BaseZ, ascending; empty: none there. */
	static void FindStepsBeside(UWorld* World, const TArray<FVector>& WorldRing, double BaseZ, TArray<float>& Out);
	/** The front edges of the steps it has or would get (actor space, pairs of points); returns the number of steps. */
	int32 GetStepEdges(TArray<FVector>& OutPairs) const;

	/** As on roads: the surface (0 and 1) is solid but not drawn, the steps (3 and 4) are drawn but not solid. */
	virtual bool IsCollisionOnlySection(int32 Section) const override { return mStairs && Section < 2; }

	/** Top outline in world space (closed). */
	void GetWorldOutline(TArray<FVector>& OutOutline) const;
	float GetSlabHeight() const { return mHeight; }

	/** Cheap value that changes whenever the shape or look changes (map layer). */
	uint32 GetShapeKey() const;

	/** Paint: the look materials read it (the cyberpunk surface its primary colour). */
	virtual void ApplyCustomizationData_Implementation(const FFactoryCustomizationData& customizationData) override;
	virtual void ApplyCustomizationData_Native(const FFactoryCustomizationData& customizationData) override;
	void ApplyPaint(const FFactoryCustomizationData& Data);

	UPROPERTY(EditDefaultsOnly, Category = "Road Maker|Look")
	UMaterialInterface* mTopMaterial = nullptr;

	UPROPERTY(EditDefaultsOnly, Category = "Road Maker|Look")
	UMaterialInterface* mBodyMaterial = nullptr;

protected:
	UFUNCTION()
	void OnRep_Outline() { RebuildMesh(); }

	UPROPERTY(SaveGame, ReplicatedUsing = OnRep_Outline)
	TArray<FVector> mOutline;

	UPROPERTY(SaveGame, ReplicatedUsing = OnRep_Outline)
	float mHeight = 100.f;

	UPROPERTY(SaveGame, ReplicatedUsing = OnRep_Outline)
	bool mStairs = false;

	/** Points of the first of two curves (SetLoft); 0: an ordinary fill. */
	UPROPERTY(SaveGame, ReplicatedUsing = OnRep_Outline)
	int32 mLoft = 0;

	/** Tread heights taken over from stairs roads beside it (actor space, ascending; MatchSteps). */
	UPROPERTY(SaveGame, ReplicatedUsing = OnRep_Outline)
	TArray<float> mTreads;
};
