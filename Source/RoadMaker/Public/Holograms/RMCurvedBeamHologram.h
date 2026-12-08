// Curved beam placement (1.8.0, issue #15), two clicks: aim at a surface and click for the base (the beam leaves it
// straight out; scroll turns the base about that line), then aim at a surface and click for the end (the beam arrives
// straight into it; scroll turns the end). The beam is a cubic Bezier curve between them and twists evenly from the
// base's turn to the end's, the shortest way round. The base stays until the beam is built or the build gun is put away.
// Second build mode, Follow the Curve: aimed at a road, a fence wall or an intersection curb, the beam follows it
// (RMBeamFollow); one click builds it; the nudge (H) moves it sideways and up / down.
#pragma once

#include "CoreMinimal.h"
#include "Hologram/FGBuildableHologram.h"
#include "RMCurvedBeamHologram.generated.h"

class UFGHologramBuildModeDescriptor;

class UProceduralMeshComponent;

UCLASS()
class ROADMAKER_API ARMCurvedBeamHologram : public AFGBuildableHologram
{
	GENERATED_BODY()

public:
	ARMCurvedBeamHologram();

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	virtual bool TrySnapToActor(const FHitResult& hitResult) override { return false; }
	virtual bool IsValidHitResult(const FHitResult& hitResult) const override;
	virtual void SetHologramNudgeLocation() override;
	virtual ENudgeFailReason NudgeHologram(const FVector& NudgeInput, const FHitResult& HitResult) override;
	virtual void OnHologramLockStateChanged() override;
	virtual void Scroll(int32 delta) override;
	virtual void SetHologramLocationAndRotation(const FHitResult& hitResult) override;
	virtual bool DoMultiStepPlacement(bool isInputFromARelease) override;
	virtual void CheckValidPlacement() override;
	virtual int32 GetBaseCostMultiplier() const override;
	virtual void ConfigureActor(AFGBuildable* inBuildable) const override;
	virtual AActor* Construct(TArray<AActor*>& out_children, FNetConstructionID constructionID) override;

	virtual void GetSupportedBuildModes_Implementation(TArray<TSubclassOf<UFGBuildGunModeDescriptor>>& out_buildmodes) const override;
	virtual void OnBuildModeChanged(TSubclassOf<UFGHologramBuildModeDescriptor> buildMode) override;
	virtual void SetMaterialState(EHologramMaterialState state) override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

protected:
	/** Places the base (step 0) or the end (step 1) from the last aim, the scroll and the nudge. */
	void Place();
	void RebuildPreview();
	void UpdateHologramLook();
	void UpdateHint();
	/** A direction square to Normal for the "up" of an end before scrolling: world up made square to it, or (on floors
	 *  and ceilings) the view direction. */
	FVector DefaultUp(const FVector& Normal) const;
	TSubclassOf<class ARMBuildableCurvedBeam> GetBeamClass() const;

	UPROPERTY(VisibleAnywhere, Category = "Road Maker")
	UProceduralMeshComponent* mPreviewMesh;

	/** Build modes: two clicks (the default) and Follow the Curve. */
	UPROPERTY(EditDefaultsOnly, Category = "Road Maker")
	TSubclassOf<UFGHologramBuildModeDescriptor> mBuildModeTwoClicks;
	UPROPERTY(EditDefaultsOnly, Category = "Road Maker")
	TSubclassOf<UFGHologramBuildModeDescriptor> mBuildModeFollow;

	bool IsFollowMode() const;
	/** Follow the Curve: the beam along the course found at the aim, with the nudge. */
	void PlaceFollow();

	/** Follow the Curve: the course (world space) and the beam's path in its actor space (sent to the server). */
	TArray<FVector> mCoursePoints;
	TArray<FVector> mCourseUps;
	TArray<FVector> mCourseRights;
	UPROPERTY(Replicated, CustomSerialization)
	TArray<FVector> mPathPoints;
	UPROPERTY(Replicated, CustomSerialization)
	TArray<FVector> mPathUps;
	uint32 mShownPathKey = 0;

	/** 0: placing the base; 1: placing the end. */
	UPROPERTY(Replicated, CustomSerialization)
	int32 mStep = 0;

	/** The shape in the hologram's (= the beam's) actor space: see ARMBuildableCurvedBeam. */
	UPROPERTY(Replicated, CustomSerialization)
	FVector mEnd = FVector(200.f, 0.f, 0.f);
	UPROPERTY(Replicated, CustomSerialization)
	FVector mControl1 = FVector(67.f, 0.f, 0.f);
	UPROPERTY(Replicated, CustomSerialization)
	FVector mControl2 = FVector(133.f, 0.f, 0.f);
	UPROPERTY(Replicated, CustomSerialization)
	FVector mEndUp = FVector::UpVector;

	/** The end is aimed at a surface and the beam's length is allowed. */
	bool mHasEnd = false;
	float mLength = 0.f;
	float mTwistDegrees = 0.f;
	/** The last aim (snapped): point, normal, the snap's up (zero: none) and whether it is exact. */
	FVector mAimPoint = FVector::ZeroVector;
	FVector mAimNormal = FVector::UpVector;
	FVector mAimUp = FVector::ZeroVector;
	bool mAimExactUp = false;
	/** Nudge while locked (H): X along the end's up, Y to its right, Z out of the surface (cm). */
	FVector mNudge = FVector::ZeroVector;
	/** The end is on a snap point (what: for the hint). */
	bool mSnapped = false;
	FString mSnapWhat;
	int32 mScrollAtStepStart = 0;
	double mLastClickTime = 0.0;

	FVector mShownEnd = FVector(-1.f);
	FVector mShownControl1 = FVector(-1.f);
	FVector mShownControl2 = FVector(-1.f);
	FVector mShownEndUp = FVector(-1.f);
};
