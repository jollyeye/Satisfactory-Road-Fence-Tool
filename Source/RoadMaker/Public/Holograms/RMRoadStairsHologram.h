// Stairs tool (1.9.0, build menu Road Tools > Edit road), concrete steps in two build modes:
// - Connect two ends (default): orange circles mark the free road ends near you. Click one, then another of the same width:
//   stairs join the two, along the curve a road would take. Click the picked end again to drop it.
// - Convert a road: aim at a sloped road or walking path (cyan outline of its steps) and click to turn it into stairs; aim at
//   stairs (red) and click to turn them back into the road they were.
// Stairs are a road piece with steps (ARMBuildableRoad::SetStairs): the road tools, fences and side slopes work on them.
#pragma once

#include "CoreMinimal.h"
#include "Holograms/RMRoadAdjustHologram.h"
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

	/** Steepest stairs (degrees): steps about as deep as they are high. */
	static constexpr float MaxStairsGrade = 45.f;

protected:
	virtual bool TrySnapToRoadEnd(const FHitResult& hitResult) override { return false; }
	virtual void UpdateCurve() override {}

	void AimAtEnds(const FHitResult& Hit);
	void AimAtRoad(const FHitResult& Hit);
	/** Nothing picked, nothing drawn. */
	void ResetPick();
	/** The course from the picked end (mRoadA) to the other one (mRoadB), world points. */
	bool ComputeStairs(TArray<FRMSplinePoint>& OutCurve) const;
	/** The aimed circle is the picked end itself. */
	bool IsAimedAtPicked() const;

	/** Build mode "Convert a road": mRoadA is the aimed road. Sent to the server with the click. */
	UPROPERTY(Replicated, CustomSerialization)
	bool mConvert = false;
	/** Convert: to stairs, or back to a road. */
	UPROPERTY(Replicated, CustomSerialization)
	bool mMakeStairs = true;

	double mLastClickTime = -1.0;
	/** What is drawn now (drawn again only when it changes). */
	uint32 mDrawnKey = 0;
};
