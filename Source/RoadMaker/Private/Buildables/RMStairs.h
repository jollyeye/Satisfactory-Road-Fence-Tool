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
}
