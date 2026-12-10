// Curved beam (1.8.0, issue #15): the game's Painted Beam bent into a smooth curve. It leaves its base straight out of
// the surface it was placed on and arrives straight into the surface of its end (both end faces lie flat on their
// surfaces; floor to floor makes a half circle); each end has its own roll (scroll), and the beam twists evenly between
// them, at most half a turn either way (the shortest way round: the turns the player scrolled through are not counted).
// The curve is a cubic Bezier with its handles along the two end directions, sized like a circular arc's.
// Actor space: the base at the origin, the beam leaving along +X, the base's "up" (its roll) along +Z. Saved: the end
// point, the two control points and the end's up (actor space).
// Look: the game's beam material can't be used on bent (spline) meshes, so the game beam's cross-section (its side
// faces with their UVs, read from its mesh) is swept along the curve as a procedural mesh with the game's material.
#pragma once

#include "CoreMinimal.h"
#include "Buildables/RMBuildableProcedural.h"
#include "RMBuildableCurvedBeam.generated.h"

class UStaticMesh;
class UProceduralMeshComponent;

/** The game beam's look, ready to sweep along a curve (beam space: x right, y up, the beam running along +Fwd). */
struct ROADMAKER_API FRMGameBeamMesh
{
	struct FRingVert
	{
		FVector2D Pos;     // across the beam: (right, up), cm
		FVector2D Normal;  // (right, up)
		FVector2D UV;      // at the beam's start
		FVector2D UVPerCm; // change per cm along the beam
		FVector Tangent;   // (right, up, along)
	};
	struct FCapVert
	{
		FVector2D Pos;
		FVector2D UV;
	};
	UMaterialInterface* Material = nullptr;
	TArray<FRingVert> Ring;
	/** Side triangles: (ring index, 0 = this slice / 1 = the next). */
	TArray<FIntPoint> SideTris;
	TArray<FCapVert> CapVerts;
	TArray<int32> StartCapTris;
	TArray<int32> EndCapTris;
	/**
	 * Meshes whose shape changes along a piece (the Shelf Beam's sunken panels): not swept but every piece of the mesh
	 * bent along the curve point by point. Beam space: (right, up) across, Along from the piece's start (cm).
	 */
	struct FTileVert
	{
		FVector2D Pos;
		float Along = 0.f;
		FVector Normal;  // (right, up, along)
		FVector Tangent; // (right, up, along)
		FVector2D UV;
	};
	TArray<FTileVert> TileVerts;
	TArray<int32> TileTris;
	/** Per tile triangle: 1 the piece's start face, 2 its end face, 0 the rest (end faces only at the beam's ends). */
	TArray<uint8> TileTriCap;
	bool IsTiled() const { return TileVerts.Num() >= 3 && TileTris.Num() >= 3; }

	/** Length of one piece of the game mesh (cm): its texture covers one piece, so it starts over every piece. */
	float TileLength = 400.f;
	/** Half the beam's thickness across (cm): (right, up). */
	FVector2D HalfSection = FVector2D(50.f, 50.f);
	FString Source;
	bool IsValid() const { return (Ring.Num() >= 3 && SideTris.Num() >= 3) || IsTiled(); }
};

UCLASS()
class ROADMAKER_API ARMBuildableCurvedBeam : public ARMBuildableProcedural
{
	GENERATED_BODY()

public:
	ARMBuildableCurvedBeam(const FObjectInitializer& ObjectInitializer);

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual void RebuildMesh() override;

	/** Server, before the beam finishes spawning: the shape in actor space (see the file comment). */
	void SetShape(const FVector& End, const FVector& Control1, const FVector& Control2, const FVector& EndUp);

	/**
	 * Server, before the beam finishes spawning (Follow the Curve, 1.8.0): the beam along a path instead of the Bezier,
	 * points about 1 m apart with their ups, actor space (the first point at the origin, leaving along +X).
	 */
	void SetPath(const TArray<FVector>& Points, const TArray<FVector>& Ups);

	/** Frames along this beam, actor space (its path, else its Bezier), about every Step cm. */
	void GetFrames(TArray<FRMFrame>& Out, float Step = 25.f) const;

	/** Frames along a path (points with ups, about 1 m apart): a smooth curve through the points (Catmull-Rom). */
	static void SamplePathFrames(const TArray<FVector>& Points, const TArray<FVector>& Ups, TArray<FRMFrame>& Out, float Step = 25.f);

	/** Frames along the beam's centre line, world space (about every Step cm). */
	void GetWorldFrames(TArray<FRMFrame>& Out, float Step = 25.f) const;

	/** The beam's two end faces, world space: centre, direction out of the beam, up (0 the base, 1 the end). */
	void GetWorldEnd(int32 Which, FVector& OutCentre, FVector& OutOut, FVector& OutUp) const;

	/** The game beam this one looks like (set on the class by the asset script: Build_Beam_Painted). */
	UPROPERTY(EditDefaultsOnly, Category = "Road Maker")
	TSubclassOf<AFGBuildable> mGameBeamClass;

	/**
	 * The game beam mesh's first section, copied in the editor by the asset script (the game keeps no copy of a mesh's
	 * vertices at run time): mesh space, as the mesh has them. Empty: a plain box the size of the mesh is used.
	 */
	UPROPERTY(EditDefaultsOnly, Category = "Road Maker")
	TArray<FVector> mBakedVertices;
	UPROPERTY(EditDefaultsOnly, Category = "Road Maker")
	TArray<int32> mBakedTriangles;
	UPROPERTY(EditDefaultsOnly, Category = "Road Maker")
	TArray<FVector> mBakedNormals;
	UPROPERTY(EditDefaultsOnly, Category = "Road Maker")
	TArray<FVector2D> mBakedUVs;
	UPROPERTY(EditDefaultsOnly, Category = "Road Maker")
	TArray<FVector> mBakedTangents;

	/** The game beam's look for this class (cached per class). */
	static const FRMGameBeamMesh& GetGameBeamMesh(TSubclassOf<ARMBuildableCurvedBeam> BeamClass);

	/** The control points for a beam from the origin leaving along +X to End, arriving along EndDir (pointing into the
	 *  end's surface): handles along the end directions, as long as a circular arc's (a third of the distance for a
	 *  straight beam, two thirds for a half circle). */
	static void ControlPoints(const FVector& End, const FVector& EndDir, FVector& OutControl1, FVector& OutControl2);

	/**
	 * Frames along the beam in actor space about every Step cm: position, direction, and up with the twist spread
	 * evenly along the length. EndUp need not be square to the end direction (zero: no twist).
	 */
	static void SampleFrames(const FVector& End, const FVector& Control1, const FVector& Control2, const FVector& EndUp,
		TArray<FRMFrame>& Out, float Step = 25.f);

	/** The beam's length along its curve (cm). */
	static float CurveLength(const FVector& End, const FVector& Control1, const FVector& Control2);

	/** Sweeps the beam's cross-section along the frames (only where it bends or twists, and at each 4 m piece). */
	static void BuildMesh(const FRMGameBeamMesh& Beam, const TArray<FRMFrame>& Frames, FRMMesh& Out);

	/** Far away (beyond mLODDistance): a plain box along the beam, coarser, each face the colour of the beam's side. */
	static void BuildFarMesh(const FRMGameBeamMesh& Beam, const TArray<FRMFrame>& Frames, FRMMesh& Out);

	/** Collision: plain boxes along the beam, as coarse as the far box. */
	static void BuildCollision(const FRMGameBeamMesh& Beam, const TArray<FRMFrame>& Frames, FRMMesh& Out);

	/**
	 * Keeps the frames the shape needs: where the direction has turned more than MaxTurnDeg or the up (twist) more than
	 * MaxRollDeg since the last kept, and at least every MaxGap cm; the first and last always.
	 */
	static void KeepNeededFrames(TArray<FRMFrame>& Frames, float MaxTurnDeg, float MaxRollDeg, float MaxGap);

	/** Recipe units: one per 4 m along the curve, like the game's beams. */
	static int32 CostUnits(float Length) { return FMath::Max(1, FMath::CeilToInt(Length / CostLength)); }
	static constexpr float CostLength = 400.f;
	static constexpr float MinLength = 100.f;
	static constexpr float MaxLength = 100000.f; // 1 km: the longest road

protected:
	/** Collision only (hidden): plain boxes along the beam (the detailed mesh has none). */
	UPROPERTY(VisibleAnywhere, Category = "Road Maker")
	UProceduralMeshComponent* mCollisionMesh;

	UFUNCTION()
	void OnRep_Shape() { RebuildMesh(); }

	UPROPERTY(SaveGame, ReplicatedUsing = OnRep_Shape)
	FVector mEnd = FVector(400.f, 0.f, 0.f);

	UPROPERTY(SaveGame, ReplicatedUsing = OnRep_Shape)
	FVector mControl1 = FVector(133.f, 0.f, 0.f);

	UPROPERTY(SaveGame, ReplicatedUsing = OnRep_Shape)
	FVector mControl2 = FVector(267.f, 0.f, 0.f);

	UPROPERTY(SaveGame, ReplicatedUsing = OnRep_Shape)
	FVector mEndUp = FVector::UpVector;

	/** Follow the Curve: the path (actor space) and its ups; empty: the Bezier above. */
	UPROPERTY(SaveGame, ReplicatedUsing = OnRep_Shape)
	TArray<FVector> mPathPoints;

	UPROPERTY(SaveGame, ReplicatedUsing = OnRep_Shape)
	TArray<FVector> mPathUps;
};
