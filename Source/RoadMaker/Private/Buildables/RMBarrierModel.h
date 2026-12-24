// The Boom Barrier's post (redesigned 2026-12-24, "Blade"): two painted shells leaning towards the road around a dark
// core, status light lines round the core, a camera lens in a status light ring and a louvred vent on both road sides,
// and the slot the hologram arm leaves by. Concept and preview renders: docs/concepts/boom-barrier-variants.
// Plain geometry only (no engine objects), so it can also be compiled and rendered outside the game.
#pragma once

#include "CoreMinimal.h"
#include "RMGeometry.h"

namespace RMBarrierModel
{
	/** What a trim vertex is, in UV0.x: the trim material (M_RM_BarrierLight) draws each kind. */
	constexpr float TrimDark = 0.f;     // dark paint
	constexpr float TrimMetal = 1.f;    // gunmetal (the vent's slats)
	constexpr float TrimBlack = 2.f;    // the depth of the vent and the arm's slot
	constexpr float TrimLight = 3.f;    // status light: the mode's colour
	constexpr float TrimLens = 4.f;     // lens glass: glows in the secondary paint colour, UV1 = cm from its middle

	// The lens dome's shape; the trim material holds the same sphere radius (BARRIER_LENS_HLSL in make_materials.py).
	constexpr float LensY = 7.f;
	constexpr float LensZ = 88.f;
	constexpr float LensRadius = 8.3f;
	constexpr float LensRise = 2.3f;
	constexpr float LensSphere = (LensRadius * LensRadius + LensRise * LensRise) / (2.f * LensRise);

	enum class EDetail : uint8
	{
		Full,
		Medium, // no slats, bolts or fine edges
		Low     // plain prisms: painted shells and trim only, no steel
	};

	/**
	 * Steel (foot plate, bolts, lens rim, arm slot rim), the painted shells, the trim (all the rest, see above).
	 * Local space as the barrier's: X along the road, Y towards the arm's end, Z up.
	 */
	void Build(FRMMesh& Steel, FRMMesh& Body, FRMMesh& Trim, EDetail Detail);
}
