// Snap points for the ends of the curved beam (1.8.0): where an end goes on the surface aimed at.
//  - Ends of beams (curved and the game's): on the end face's centre, continuing the beam (its up kept).
//  - The game's foundations: a 1 m grid on every face, on its corners (whole metres from the foundation's corner).
//  - The game's walls: a 1 m grid on every face, counted from the middle of the wall.
//  - The game's beams' sides: every metre along (cell centres), on the middle of the face.
//  - Road ends and intersection mouths: across the end face every 1 m from the centre, half way down the slab.
//  - Fence walls: like wall attachments (free along the wall, every 1 m in height); the tunnel's arch and the sign
//    gantry: their wall attachment points.
//  - The game's beam connectors: their middle, the beam straight out through the face aimed at.
//  - The game's beam support: its one point, the middle of its base (on the surface it stands on).
//  - Other game buildings: a 1 m grid in their own axes (cell centres from their origin).
#pragma once

#include "CoreMinimal.h"

struct FHitResult;
class UWorld;

struct ROADMAKER_API FRMBeamSnap
{
	FVector Location = FVector::ZeroVector;
	/** Out of the surface. */
	FVector Normal = FVector::UpVector;
	/** An up along the surface: exact (another beam's end) or one of four (a grid: Up turned in quarter turns). */
	FVector Up = FVector::ZeroVector;
	bool bExactUp = false;
	/** What was snapped to (for the hint). */
	FString What;
};

namespace RMBeamSnap
{
	/** A snap point for the aim, false if there is none (the beam end then goes where the aim is). */
	ROADMAKER_API bool Find(UWorld* World, const FHitResult& Hit, FRMBeamSnap& Out);

	/** The game building aimed at (an actor, or a lightweight foundation / wall / beam...): its class and transform. */
	ROADMAKER_API bool ResolveBuilding(UWorld* World, const FHitResult& Hit, UClass*& OutClass, FTransform& OutTransform);

	/** Of Up turned in quarter turns about Normal, the one nearest Want. */
	ROADMAKER_API FVector NearestQuarter(const FVector& Up, const FVector& Normal, const FVector& Want);
}
