// Stairs (1.9.0): a road or walking path drawn as concrete steps instead of a sloped surface. The steps follow the road's
// own course and heights: level treads, a riser wherever the road has climbed (or dropped) another step, both ends exactly
// at the road's ends. For looks only: they are walked on the road's own even surface, like the game's stairs.
// Plain geometry only (no engine objects), so it can also be compiled and rendered outside the game.
#pragma once

#include "CoreMinimal.h"
#include "RMGeometry.h"

namespace RMStairs
{
	/** Height a step aims for (cm), as the game's stair foundations. Stretched so whole steps fit the road's rise. */
	constexpr float StepHeight = 50.f;
	/** Edges are rounded in the lighting over this much (cm); the shape stays sharp. */
	constexpr float BevelWidth = 4.f;

	/** How many risers a road gets (0: rises less than half a step). */
	int32 CountSteps(const TArray<FRMFrame>& Frames);

	/** Adds a cross-section at every riser, so side slopes built on the same frames turn exactly where the steps do. */
	void AddRiserFrames(TArray<FRMFrame>& Frames);

	/**
	 * The line along both sides that no step goes below: (distance, height) from inner corner to inner corner, the road's
	 * own heights at the ends. Side slopes start on it: no gap between them and the steps.
	 */
	void InnerLine(const TArray<FRMFrame>& Frames, TArray<FVector2D>& Out);
	double HeightAt(const TArray<FVector2D>& Line, float Dist);

	/**
	 * Steps: treads and risers; Body: sides, underside and end caps. Both for the concrete of the road's body (side UVs:
	 * block joints on the sides only). Frames: the road's cross-sections, up is Z. Covered: per stretch between two frames,
	 * a side slope lies against that side (the side ends on the inner line). bBevel: edges rounded in the lighting.
	 */
	void Build(const TArray<FRMFrame>& Frames, float Width, float Height, bool bStartCap, bool bEndCap, const TArray<bool>* CoveredLeft,
		const TArray<bool>* CoveredRight, bool bBevel, FRMMesh& Steps, FRMMesh& Body);

	/** The front edge (left, right) of every step, and both ends' edges: for the tool's outline. */
	void StepEdges(const TArray<FRMFrame>& Frames, float Width, TArray<FVector>& OutLeft, TArray<FVector>& OutRight);

	// --- Steps cut out of any surface (gap fills; stairs between two curves) ---------------------------------------
	// The surface (triangles over an outline) is cut along its height lines, one step apart: between two lines it becomes
	// level, at each line a riser stands. The lowest and highest places of the outline are half steps, level with it.

	// Fixed: tread heights to use, ascending (those of a stairs road beside it, so the steps run on into each other); steps
	// are added above and below them where the surface goes further.

	/** The heights of a road's treads, ascending. */
	void TreadHeights(const TArray<FRMFrame>& Frames, TArray<float>& Out);

	/** How many steps high the surface is (0: less than half a step). */
	int32 CountSurfaceSteps(const TArray<FVector>& Points, const TArray<float>* Fixed = nullptr);

	/**
	 * The surface between two curves: the first Split points of Ring are one, the rest, backwards, the other (as many).
	 * Straight lines between points of the same number, climbing evenly. False if the two do not match.
	 */
	bool LoftSurface(const TArray<FVector>& Ring, int32 Split, TArray<FVector>& OutPoints, TArray<int32>& OutTris);

	/** Steps (treads, risers) and Body (sides round the outline, underside) of a surface Height thick; as Build. */
	void BuildOnSurface(const TArray<FVector>& Points, const TArray<int32>& Tris, const TArray<FVector>& Ring, float Height, bool bBevel,
		FRMMesh& Steps, FRMMesh& Body, const TArray<float>* Fixed = nullptr);

	/** The front edges of a surface's steps, as pairs of points: for the tool's outline. */
	void SurfaceStepEdges(const TArray<FVector>& Points, const TArray<int32>& Tris, TArray<FVector>& OutPairs, const TArray<float>* Fixed = nullptr);
}
