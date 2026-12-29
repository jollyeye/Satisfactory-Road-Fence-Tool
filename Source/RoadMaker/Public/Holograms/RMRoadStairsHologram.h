// Stairs tool (1.9.0, build menu Road Tools > Edit road), concrete steps in three build modes:
// - Connect two ends (default): aim at a free road end (orange outline, as the intersection tool shows it) and click it (white,
//   with an arrow), then another of the same width: stairs join the two, along the curve a road would take. Click the picked
//   end again to drop it. These stairs are a road piece with steps (ARMBuildableRoad::SetStairs).
// - Between two curves: click two edges at different heights (a road or walking path side, a road's end, an intersection
//   curb): the steps change from the one curve into the other. Hold the snap key to use only the part of the longer edge
//   that lies opposite the shorter one. A gap fill with steps (ARMBuildableFill::SetLoft, SetStairs).
// - Convert: aim at a sloped road, walking path or gap fill (cyan outline of its steps) and click to turn it into stairs; aim
//   at stairs (red) and click to turn them back into what they were.
#pragma once

#include "CoreMinimal.h"
#include "Holograms/RMRoadAdjustHologram.h"
#include "Holograms/RMFillHologram.h"
#include "RMRoadStairsHologram.generated.h"

UCLASS()
class ROADMAKER_API ARMRoadStairsHologram : public ARMRoadAdjustHologram
{
	GENERATED_BODY()

public:
	ARMRoadStairsHologram();

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void GetSupportedBuildModes_Implementation(TArray<TSubclassOf<UFGBuildGunModeDescriptor>>& out_buildmodes) const override;
	virtual void SetHologramLocationAndRotation(const FHitResult& hitResult) override;
	virtual bool DoMultiStepPlacement(bool isInputFromARelease) override;
	virtual void CheckValidPlacement() override;
	virtual AActor* Construct(TArray<AActor*>& out_children, FNetConstructionID constructionID) override;

	UPROPERTY(EditDefaultsOnly, Category = "Road Maker")
	TSubclassOf<UFGHologramBuildModeDescriptor> mBuildModeStairsConnect;
	UPROPERTY(EditDefaultsOnly, Category = "Road Maker")
	TSubclassOf<UFGHologramBuildModeDescriptor> mBuildModeStairsConvert;
	UPROPERTY(EditDefaultsOnly, Category = "Road Maker")
	TSubclassOf<UFGHologramBuildModeDescriptor> mBuildModeStairsCurves;

	/** Steepest stairs (degrees): steps about as deep as they are high. */
	static constexpr float MaxStairsGrade = 45.f;

protected:
	virtual bool TrySnapToRoadEnd(const FHitResult& hitResult) override { return false; }
	virtual void UpdateCurve() override {}

	void AimAtEnds(const FHitResult& Hit);
	void AimAtPiece(const FHitResult& Hit);
	void AimAtCurves(const FHitResult& Hit);
	/** The curve under the aim: a road's end when aiming near it, else an edge (as Gap Fill picks them). */
	static bool FindAimedCurve(const FHitResult& Hit, FRMFillPick& Out);
	/** The outline of stairs between two curves (world): the first half one curve, the rest, backwards, the other. */
	static bool ComputeLoft(TArray<FVector> A, TArray<FVector> B, bool bOpposite, TArray<FVector>& OutRing);
	/** Nothing picked, nothing drawn. */
	void ResetPick();
	/** The course from the picked end (mRoadA) to the other one (mRoadB), world points. */
	bool ComputeStairs(TArray<FRMSplinePoint>& OutCurve) const;
	/** The aimed circle is the picked end itself. */
	bool IsAimedAtPicked() const;

	/** The build mode. Sent to the server with the click. */
	enum EMode : uint8 { ModeConnect, ModeConvert, ModeCurves };
	UPROPERTY(Replicated, CustomSerialization)
	uint8 mMode = 0;
	/** Convert: the aimed gap fill (a road is mRoadA). */
	UPROPERTY(Replicated, CustomSerialization)
	class ARMBuildableFill* mFill = nullptr;

	// --- Between two curves ---
	FRMFillPick mFirst;
	bool mHasFirst = false;
	FRMFillPick mHover;
	bool mHasHover = false;
	/** Sent with the click: the outline round mFillOrigin, its thickness, and the first curve's piece (paint, look). */
	UPROPERTY(Replicated, CustomSerialization)
	TArray<FVector> mFillOutline;
	UPROPERTY(Replicated, CustomSerialization)
	FVector mFillOrigin = FVector::ZeroVector;
	UPROPERTY(Replicated, CustomSerialization)
	float mFillHeight = 100.f;
	UPROPERTY(Replicated, CustomSerialization)
	class ARMBuildableProcedural* mFillSource = nullptr;
	/** The outline crosses itself or comes too close to itself (checked when it changes). */
	bool mFillBad = false;
	/** Step heights of stairs roads beside it, for the preview (the built piece finds them itself). */
	TArray<float> mPreviewTreads;
	/** Convert: to stairs, or back to a road. */
	UPROPERTY(Replicated, CustomSerialization)
	bool mMakeStairs = true;

	double mLastClickTime = -1.0;
	/** What is drawn now (drawn again only when it changes). */
	uint32 mDrawnKey = 0;
	/** Convert: steps the aimed piece has or would get. */
	int32 mPieceSteps = 0;
};
