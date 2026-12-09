// Tunnel (1.5.0): a rounded concrete arch over a road, made with the tunnel tool (ARMTunnelHologram): click the two
// sides (a road or walking path edge, or the top of a fence wall), set the arc (up to a semicircle). The arch springs
// from the two sides along the whole stretch where they run side by side; a shorter tunnel = cut the road or fence.
// Saved: the two spring lines (actor space, one point per cross-section) and the arc; the mesh is rebuilt from them.
// Local space: the actor sits at the middle of the first cross-section.
#pragma once

#include "CoreMinimal.h"
#include "Buildables/RMBuildableProcedural.h"
#include "RMBuildableTunnel.generated.h"

UCLASS()
class ROADMAKER_API ARMBuildableTunnel : public ARMBuildableProcedural
{
	GENERATED_BODY()

public:
	ARMBuildableTunnel(const FObjectInitializer& ObjectInitializer);

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual void RebuildMesh() override;
	virtual void ApplyCustomizationData_Implementation(const FFactoryCustomizationData& customizationData) override;
	virtual void ApplyCustomizationData_Native(const FFactoryCustomizationData& customizationData) override;

	/** Left / Right: the middle of the shell's foot on each side, one point per cross-section (actor space). */
	void SetShape(const TArray<FVector>& Left, const TArray<FVector>& Right, float ArcDeg);
	float GetArcDeg() const { return mArcDeg; }
	const TArray<FVector>& GetLeft() const { return mLeft; }
	const TArray<FVector>& GetRight() const { return mRight; }

	/** Road Mode: feet with a cross-section at least every Step cm (straight stretches are saved with few). */
	static void Densify(const TArray<FVector>& InLeft, const TArray<FVector>& InRight, float Step, TArray<FVector>& OutLeft, TArray<FVector>& OutRight);
	/** Drops cross-sections where both feet run straight (within Tol cm), keeping one at least every MaxGap cm. */
	static void Thin(TArray<FVector>& Left, TArray<FVector>& Right, float Tol = 3.f, float MaxGap = 2000.f);

	/** Shell thickness (cm), pieces around the arch, arc limits and step (degrees). */
	static constexpr float Thickness = 50.f;
	static constexpr int32 Segments = 18;
	static constexpr int32 FarSegments = 9;
	static constexpr float MinArc = 10.f;
	static constexpr float MaxArc = 180.f;
	static constexpr float ArcStep = 5.f;

	/**
	 * The shell (inner and outer faces, the two feet and the cut ends) for these spring lines, in their space. The
	 * concrete blocks material lays its blocks by UV1 (metres along / around, the walking path's blocks turned 90).
	 */
	static void BuildTunnelMesh(const TArray<FVector>& Left, const TArray<FVector>& Right, float ArcDeg, int32 NumSegments, FRMMesh& Out);

	/** Highest point of the arch above the middle of its chord (cm), for a chord of Width. */
	static float RiseFor(float Width, float ArcDeg);
	/** The arc whose rise over a chord of Width is Rise (degrees, not rounded or clamped). */
	static float ArcForRise(float Width, float Rise);

	/** Recipe units: one per 16 m^2 of shell (the recipe is what a 4 x 4 m piece of the game's concrete wall costs). */
	static int32 CostUnits(const TArray<FVector>& Left, const TArray<FVector>& Right, float ArcDeg);

	/**
	 * Wall attachments: the snap point nearest the aim on the face aimed at (inside or outside), world space. Nine points
	 * around the arch (both feet, the top, and the halves and quarters between: every eighth of the arc), free along the
	 * tunnel. OutNormal points out of the face; OutUp up the arch (along the tunnel at the top); Depth: face to middle.
	 */
	bool GetAttachFace(const FVector& WorldHit, const FVector& ImpactNormal, FVector& OutLocation, FVector& OutNormal, FVector& OutUp,
		float& OutDepth) const;
	static constexpr int32 AttachPoints = 9;

	/**
	 * Curved beam, Follow the Curve (1.8.0): the course along the tunnel through the attachment point nearest the aim
	 * (the same eighth of the arc, the same face, inside or outside), one point about every Step cm, world space; the
	 * beam's centre on the face, its up out of the face.
	 */
	bool GetFollowCourse(const FVector& WorldHit, const FVector& ImpactNormal, float Step, TArray<FVector>& OutPoints,
		TArray<FVector>& OutUps) const;

	/** Follow the Curve at an end of the tunnel (aimed at its cut face): the arch, foot to foot, along the middle of the
	 *  shell on the end face, about every Step cm, world space; the beam's up out of the end face. */
	bool GetEndArchCourse(const FVector& WorldHit, const FVector& ImpactNormal, float Step, TArray<FVector>& OutPoints,
		TArray<FVector>& OutUps) const;

	/** The tunnel's direction (level) at the cross-section nearest a world point: ceiling lights hang along it. */
	FVector GetDirectionAt(const FVector& World) const;

	/** Shell material (the walking path's concrete blocks). */
	UPROPERTY(EditDefaultsOnly, Category = "Road Maker|Look")
	UMaterialInterface* mShellMaterial = nullptr;

protected:
	void ApplyPaint(const FFactoryCustomizationData& Data);

	UFUNCTION()
	void OnRep_Shape() { RebuildMesh(); }

	UPROPERTY(SaveGame, ReplicatedUsing = OnRep_Shape)
	TArray<FVector> mLeft;

	UPROPERTY(SaveGame, ReplicatedUsing = OnRep_Shape)
	TArray<FVector> mRight;

	UPROPERTY(SaveGame, ReplicatedUsing = OnRep_Shape)
	float mArcDeg = 180.f;
};
