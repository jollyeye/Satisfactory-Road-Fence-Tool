// Follow the Curve (curved beam build mode, 1.8.0): the course a beam takes along the curve aimed at.
//  - Roads (the beam's centre on the curve): along the road on its top, every 1 m across from the centre line out to the edges (the outermost ones sit
//    centred on the edges); aimed at a side under a single arch or an arch bridge: along that arch under the road.
//  - Fence walls: along the wall's centre line, every 1 m in height.
//  - Intersections: along the curb nearest the aim.
//  - Tunnels: along the tunnel through the attachment point nearest the aim (every eighth of the arc, inside or out);
//    aimed at an end (its cut face): the arch there, foot to foot.
// World space, points 1 m apart (further on long courses: at most 501 points, 2 m apart for 1 km), each with its up
// and right (Right x Up = along). At most the beam's longest length (1 km), centred on the aim.
#pragma once

#include "CoreMinimal.h"

struct FHitResult;
class UWorld;

struct ROADMAKER_API FRMBeamCourse
{
	TArray<FVector> Points;
	TArray<FVector> Ups;
	TArray<FVector> Rights;
	bool IsValid() const { return Points.Num() >= 2; }
};

namespace RMBeamFollow
{
	ROADMAKER_API bool Find(UWorld* World, const FHitResult& Hit, float MaxLength, FRMBeamCourse& Out);
}
