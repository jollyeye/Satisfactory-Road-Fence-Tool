// Stairs (1.9.0): a road or walking path drawn as concrete steps instead of a sloped surface. The steps follow the road's
// own course and heights: level treads, a riser wherever the road has climbed (or dropped) another step, both ends exactly
// at the road's ends. Plain geometry only (no engine objects), so it can also be compiled and rendered outside the game.
#pragma once

#include "CoreMinimal.h"
#include "RMGeometry.h"

namespace RMStairs
{
	/** Height a step aims for (cm): 6 steps per metre. Stretched a little so a whole number of steps fits the road's rise. */
	constexpr float StepHeight = 100.f / 6.f;

	/** How many risers a road gets (0: level, nothing to step). */
	int32 CountSteps(const TArray<FRMFrame>& Frames);

	/**
	 * Steps: treads and risers; Body: sides, underside and end caps. Both for the concrete of the road's body (side UVs:
	 * block joints on the sides only). Frames: the road's cross-sections, up is Z.
	 */
	void Build(const TArray<FRMFrame>& Frames, float Width, float Height, bool bStartCap, bool bEndCap, FRMMesh& Steps, FRMMesh& Body);

	/** The front edge (left, right) of every step, and both ends' edges: for the tool's outline. */
	void StepEdges(const TArray<FRMFrame>& Frames, float Width, TArray<FVector>& OutLeft, TArray<FVector>& OutRight);
}
