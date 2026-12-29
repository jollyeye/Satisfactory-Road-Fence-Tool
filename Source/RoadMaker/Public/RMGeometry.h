// Pure geometry helpers for Road Maker. No game classes in here, only math and mesh building,
// so everything that ends up in the world is regenerated from small saved inputs.
#pragma once

#include "CoreMinimal.h"
#include "ProceduralMeshComponent.h"
#include "RMGeometry.generated.h"

namespace RM
{
	/** Satisfactory foundation edge length in cm. */
	constexpr float FoundationSize = 800.f;
}

/** One control point of a cubic Hermite spline. Saved with the buildable. */
USTRUCT(BlueprintType)
struct ROADMAKER_API FRMSplinePoint
{
	GENERATED_BODY()

	UPROPERTY(SaveGame, EditAnywhere, BlueprintReadWrite, Category = "Road")
	FVector Location = FVector::ZeroVector;

	/** Hermite tangent (direction * magnitude), shared as arrive and leave tangent. */
	UPROPERTY(SaveGame, EditAnywhere, BlueprintReadWrite, Category = "Road")
	FVector Tangent = FVector::ForwardVector;

	FRMSplinePoint() = default;
	FRMSplinePoint(const FVector& InLocation, const FVector& InTangent) : Location(InLocation), Tangent(InTangent) {}
};

/** A road end that feeds into an intersection. Saved with the intersection buildable. */
USTRUCT(BlueprintType)
struct ROADMAKER_API FRMRoadEnd
{
	GENERATED_BODY()

	/** Top-centre point of the road end. */
	UPROPERTY(SaveGame, EditAnywhere, BlueprintReadWrite, Category = "Road")
	FVector Center = FVector::ZeroVector;

	/** Horizontal unit vector pointing out of the road, into the intersection. */
	UPROPERTY(SaveGame, EditAnywhere, BlueprintReadWrite, Category = "Road")
	FVector Inward = FVector::ForwardVector;

	UPROPERTY(SaveGame, EditAnywhere, BlueprintReadWrite, Category = "Road")
	float Width = RM::FoundationSize;

	/**
	 * The road's grade at the mouth, going into the intersection (rise per horizontal distance; 1.7.0). The curbs and the
	 * surface near the mouth carry it on, so a sloped road eases into the junction. 0 on intersections from before 1.7.0.
	 */
	UPROPERTY(SaveGame, EditAnywhere, BlueprintReadWrite, Category = "Road")
	float Slope = 0.f;
};

/** Lane markings of a road piece. Saved with the road; drawn by the asphalt material. */
USTRUCT(BlueprintType)
struct ROADMAKER_API FRMMarkings
{
	GENERATED_BODY()

	/** 1, 2 or 3 lanes (0 = no markings at all, used for intersections). */
	UPROPERTY(SaveGame, EditAnywhere, BlueprintReadWrite, Category = "Road")
	uint8 Lanes = 2;

	/** Solid lines along both sides. */
	UPROPERTY(SaveGame, EditAnywhere, BlueprintReadWrite, Category = "Road")
	bool bEdgeLines = true;

	/** Lane dividers drawn solid instead of dashed. */
	UPROPERTY(SaveGame, EditAnywhere, BlueprintReadWrite, Category = "Road")
	bool bContinuous = false;

	bool operator==(const FRMMarkings& O) const { return Lanes == O.Lanes && bEdgeLines == O.bEdgeLines && bContinuous == O.bContinuous; }
};

/** A sampled point along a spline with a level (no banking) orthonormal frame. */
struct ROADMAKER_API FRMFrame
{
	FVector Pos = FVector::ZeroVector;
	FVector Fwd = FVector::ForwardVector;
	FVector Right = FVector::RightVector;
	FVector Up = FVector::UpVector;
	float Dist = 0.f;

	/** Profile coordinates: X = lateral (positive = right), Y = vertical (positive = up). */
	FVector ProfileToWorld(const FVector2D& P) const { return Pos + Right * P.X + Up * P.Y; }
};

/**
 * Where an 8 m x 4 m wall panel sits in a game wall texture (for the game's own wall materials):
 * u at the panel centre, texture units per metre, v at the top of the wall. Mirrored: the texture
 * holds half a panel (centre to edge) and is folded at the panel centre.
 */
struct ROADMAKER_API FRMWallTexLayout
{
	float UCentre = 0.f;
	float UPerMetre = 0.214f;
	float VTop = 0.021f;
	float VPerMetre = 0.21675f;
	bool bMirror = true;
	/** The wall's height (cm): 400 for the 4 m walls, 100 for the 1 m ones. */
	float Height = 400.f;
	/** v where the top / bottom faces start (their 0.2 band); below 0: VTop + 0.2. */
	float TopV = -1.f;
	/** Mirrored layouts: cm from a fold to the next (the texture runs out from a fold and back); 400 = 8 m panels. */
	float FoldEvery = 400.f;
};

/** Mesh buffers in the layout UProceduralMeshComponent wants. */
struct ROADMAKER_API FRMMesh
{
	TArray<FVector> Vertices;
	TArray<int32> Triangles;
	TArray<FVector> Normals;
	TArray<FVector2D> UVs;
	TArray<FProcMeshTangent> Tangents;

	/**
	 * Extra UV channels, only filled for road tops (lane markings): UV1 = metres across / along,
	 * UV2 = (road width m, side line inset m), UV3 = (lanes, side lines 0/1). Missing channels are
	 * sent as zeros, which the asphalt material reads as "no markings".
	 */
	TArray<FVector2D> MarkUV1;
	TArray<FVector2D> MarkUV2;
	TArray<FVector2D> MarkUV3;

	void Reset();
	bool IsEmpty() const { return Triangles.Num() == 0; }

	int32 AddVertex(const FVector& P, const FVector& N, const FVector2D& UV, const FVector& TangentX);

	/** Adds a triangle and fixes its winding so the front face points along DesiredNormal. */
	void AddTriangle(int32 A, int32 B, int32 C, const FVector& DesiredNormal);

	/** Adds a flat quad P0..P3 (in order around the edge) with hard normal N. */
	void AddQuad(const FVector& P0, const FVector& P1, const FVector& P2, const FVector& P3,
		const FVector& N, const FVector2D& UV0, const FVector2D& UV1, const FVector2D& UV2, const FVector2D& UV3);

	/** Adds an oriented box centred on Center with half extents along the given axes. */
	void AddBox(const FVector& Center, const FVector& AxisX, const FVector& AxisY, const FVector& AxisZ,
		const FVector& HalfExtents, float UVScale);

	/**
	 * Keeps MarkUV1.x small on long pieces: procedural meshes store UVs as half floats (0.5 m steps past
	 * 512 m, 1 m past 1024 m), which turns a fine pattern laid out by "metres along" into bands. Each
	 * triangle from FirstTriangle on (an index into Triangles) gets its u counted from a whole number of
	 * Periods below its smallest u (vertices re-made where needed, shared within a triangle strip piece);
	 * the material's pattern must repeat every Period in u. Vertices from FirstVertex on are rebuilt.
	 * bAlongY: wraps MarkUV1.y instead. bKeepInUV3Y: the metres taken off are added to MarkUV3.y (whole
	 * metres, the same on a triangle's three vertices, so exact), for a pattern that never repeats: the
	 * road materials add them back (UV3.y = flags 0..3 + metres taken off, a multiple of 4).
	 */
	void WrapUV1X(int32 FirstVertex, int32 FirstTriangle, float Period, bool bAlongY = false, bool bKeepInUV3Y = false);

	/** Writes this buffer into a section of a procedural mesh component. */
	void ApplyToSection(class UProceduralMeshComponent* Comp, int32 Section, bool bCollision, const TArray<FLinearColor>* Colors = nullptr) const;
};

/** Results of checking a spline against placement rules. */
struct ROADMAKER_API FRMSplineStats
{
	float Length = 0.f;
	float MinTurnRadius = TNumericLimits<float>::Max();
	float MaxGradeDegrees = 0.f;
};

namespace RMGeometry
{
	/** Keeps every other frame (and always the last): half the quads of anything extruded along them. */
	ROADMAKER_API void HalveFrames(TArray<FRMFrame>& Frames);
	/**
	 * Keeps only the frames the shape needs: a frame wherever the direction (sideways or up / down) has turned by
	 * more than MaxTurnDeg since the last one kept, and at least every MaxGap cm on straight stretches. The first
	 * and last frames are always kept; distances along stay as they were.
	 */
	ROADMAKER_API void SimplifyFrames(TArray<FRMFrame>& Frames, float MaxTurnDeg, float MaxGap);
	/** Drops every fourth frame (keeps the last): three quarters of the quads. */
	ROADMAKER_API void ThinFramesThreeQuarters(TArray<FRMFrame>& Frames);
	/** A road's detailed cross-sections (from 1 m samples): where it bends (4.5 deg, walking paths 3 deg), else every 4 m. */
	ROADMAKER_API void ReduceRoadFrames(TArray<FRMFrame>& Frames, bool bWalkingPath);

	/** Samples a Hermite spline into frames roughly every Step cm. */
	ROADMAKER_API void SampleSpline(const TArray<FRMSplinePoint>& Points, float Step, TArray<FRMFrame>& OutFrames);

	/** Length, tightest horizontal turn and steepest grade along sampled frames. */
	ROADMAKER_API FRMSplineStats Analyze(const TArray<FRMFrame>& Frames);

	/**
	 * Builds a single-arc spline from Start (with a fixed start direction) to End, the way rail and
	 * vehicle path tools do: the end direction is the start direction mirrored across the chord, which
	 * gives a circular arc in plan view. Height changes linearly from start to end.
	 */
	ROADMAKER_API void MakeArc(const FVector& Start, const FVector& StartDir, const FVector& End, TArray<FRMSplinePoint>& OutPoints);

	/** Spline with both end directions fixed (both ends snapped to something). */
	ROADMAKER_API void MakeFixedEnds(const FVector& Start, const FVector& StartDir, const FVector& End, const FVector& EndDir, TArray<FRMSplinePoint>& OutPoints);

	/**
	 * Quadratic Bezier road between two points with given travel directions (ported from the
	 * developer's 2D "CurveRoads" test, solveControlPoint). Gentle C-curves are one quadratic whose
	 * control point is where the start and end direction lines meet. S-curves, wide turns and U-turns
	 * become two quadratics joined smoothly at the middle (bi-quadratic). Each quadratic is stored as
	 * an exact cubic (tangents 2(C - P0) and 2(P2 - C)). Height changes linearly from start to end.
	 */
	ROADMAKER_API void MakeQuadratic(const FVector& Start, const FVector& StartDir, const FVector& End, const FVector& EndDir, TArray<FRMSplinePoint>& OutPoints);
	/**
	 * Heights of a curve from MakeQuadratic / a fillet (1.7.0, from the 3D testbed): leaves with StartSlope, arrives with
	 * EndSlope (rise per horizontal distance). Two points: just the end tangents. Three points (two quadratics): the
	 * middle point's height and slope taken from one smooth height curve over the whole length, instead of the linear
	 * middle (which made a double dune between two sloped roads).
	 */
	ROADMAKER_API void ApplySmoothVerticalProfile(TArray<FRMSplinePoint>& Points, float StartSlope, float EndSlope);
	/**
	 * The curve rounding the corner between two cut roads (Smooth Joint, 1.7.0, from the 3D testbed): nearly in line, one
	 * piece with the ends' own directions; rays that meet without an S, one circular-equivalent piece (turns up to about
	 * 172 degrees); otherwise MakeQuadratic. Heights: ApplySmoothVerticalProfile with the two directions' slopes.
	 */
	ROADMAKER_API void MakeFillet(const FVector& Start, const FVector& StartDir, const FVector& End, const FVector& EndDir, TArray<FRMSplinePoint>& OutPoints);

	/**
	 * Offset curve of a road edge: Q(s) = P(s) + Offset * Right(s), with Right the level normal of the
	 * centreline. The exact offset of a cubic is not a cubic, so it is resampled every KeyEvery cm and
	 * refitted with Catmull-Rom tangents.
	 */
	ROADMAKER_API void OffsetCurve(const TArray<FRMFrame>& Frames, float LateralOffset, float KeyEvery, TArray<FRMSplinePoint>& OutPoints);

	/** Sweeps a 2D profile (X lateral, Y up) along frames. Normals face away from ProfileCentroid. */
	ROADMAKER_API void ExtrudeProfile(const TArray<FRMFrame>& Frames, const TArray<FVector2D>& Profile, bool bClosed,
		const FVector2D& ProfileCentroid, float UVScale, FRMMesh& Out);

	/**
	 * Like ExtrudeProfile (closed profile), with rounded-looking corners: each profile edge gets a strip BevelWidth wide
	 * along both its ends whose normal turns to the average of the two faces at the corner. The shape stays the same;
	 * only the lighting rounds the edges (like a bevel baked into a normal map). Faces point outward by the profile's
	 * winding (concave profiles work too; ProfileCentroid is not used). SharpCorners[i] true keeps corner i hard.
	 */
	ROADMAKER_API void ExtrudeProfileBeveled(const TArray<FRMFrame>& Frames, const TArray<FVector2D>& Profile,
		const FVector2D& ProfileCentroid, float UVScale, float BevelWidth, FRMMesh& Out, const TArray<bool>* SharpCorners = nullptr);

	/** Fan-triangulated cap of a convex profile at a frame. Normal is +Fwd or -Fwd. */
	ROADMAKER_API void AddProfileCap(const FRMFrame& Frame, const TArray<FVector2D>& Profile, bool bFacingForward, float UVScale, FRMMesh& Out);

	/**
	 * Texture layout of road / intersection sides and side slopes (UV1-3), for one of two materials:
	 * - cement blocks (M_RoadJersey, the cement barrier's joints): UV1 = (metres along, 1 = no joints), UV2.x = block
	 *   length: 3 m blocks fitted to whole blocks per piece (as the grid fence's posts);
	 * - cyberpunk circuit (M_RoadCyber, the cyberpunk look): UV1 = (metres down / across, material metres along),
	 *   UV2.x = 10 (UV1, not a world projection), UV3 = no lane lines.
	 */
	struct FRMSideUV
	{
		bool bCircuit = false;
		float BlockM = 3.f;      // cement blocks: block length (m)
		float AlongScale = 1.f;  // circuit: material metres per metre along
	};
	ROADMAKER_API FRMSideUV MakeSideUV(bool bCircuit, float LengthCm);
	/**
	 * Side slopes' feet along a curb or road edge that bends towards the banks (an inside corner, the inner side of a
	 * tight curve): where the feet would cross each other (a bow tie, seen from above), the feet of the loop are pulled
	 * together onto the crossing point, so the banks meet along a valley line there instead. Feet[I] in order along
	 * the edge; works seen from above (Z taken from the crossing). With Edges (the bank tops, same order), a foot that
	 * still runs backwards against its edge (a fold, not a crossing) is held at the foot before it.
	 */
	ROADMAKER_API void UntangleFeet(TArray<FVector>& Feet, int32 First, int32 Last, const TArray<FVector>* Edges = nullptr);
	/** One vertex's side UVs: RowM down from the top (or across), AlongM metres along; bPlain: no joints (caps). */
	ROADMAKER_API void AddSideUV(FRMMesh& Mesh, const FRMSideUV& Layout, float RowM, float AlongM, bool bPlain = false);
	/** Keeps the side UVs small on long pieces (half floats), for vertices / triangles from First on. */
	ROADMAKER_API void WrapSideUV(FRMMesh& Mesh, const FRMSideUV& Layout, int32 FirstVertex, int32 FirstTriangle);
	/** Side UVs of extruded faces from First on (UV0 = (cm round the profile, cm along) / UVScale; turned to along / down). */
	ROADMAKER_API void SideUVsFromExtrude(FRMMesh& Mesh, const FRMSideUV& Layout, int32 First, float UVScale, bool bPlain = false);
	/** Side UVs of cap vertices from First on (UV0 = profile cm / UVScale: across, up). */
	ROADMAKER_API void SideUVsFromCap(FRMMesh& Mesh, const FRMSideUV& Layout, int32 First, float UVScale);
	/** Makes sure a mesh's UV1-3 cover every vertex (zeros) before side UVs are added. */
	ROADMAKER_API void PadSideUV(FRMMesh& Mesh);

	/**
	 * Road slab: asphalt top into Top, concrete sides, bottom and end caps into Body. Frames are top-centre.
	 * The body (sides, bottom, caps) carries the side UVs (FRMSideUV: cement blocks, or the circuit with bCircuitSides).
	 * CoveredLeft / Right (one per stretch between two frames): true = no side face there (a side slope takes its place).
	 * Markings and EdgeLineInset (cm from the road edge, leaves room for fences) go into the top's UV1-3.
	 */
	ROADMAKER_API void BuildRoad(const TArray<FRMFrame>& Frames, float Width, float Height, float UVScale,
		const FRMMarkings& Markings, float EdgeLineInset, FRMMesh& Top, FRMMesh& Body, bool bStartCap = true, bool bEndCap = true, bool bCircuitSides = false,
		const TArray<bool>* CoveredLeft = nullptr, const TArray<bool>* CoveredRight = nullptr);

	// Fence builders all use one convention: the road is on the +Right side of the frames.
	// ARMBuildableFence::BuildFenceMesh mirrors the frames for fences whose road is on the other side.

	/** Mirror frames sideways (Right = -Right), so a fence built for +Right faces -Right instead. */
	ROADMAKER_API void MirrorFrames(TArray<FRMFrame>& Frames);

	/** Smooth spline through world points (Catmull-Rom tangents). */
	ROADMAKER_API void SplineThroughPoints(const TArray<FVector>& Points, TArray<FRMSplinePoint>& OutPoints);

	/** Steel W-beam guard rail with posts. Frames are at the base of the fence. */
	/**
	 * Upright square post standing on Base (axes X, Y across, Z up): sides and top, no bottom. Its vertical edges and the
	 * top edges are rounded in the lighting over Bevel cm (normals turn to the neighbouring face; the outline stays
	 * square). UVs 0..1 across each side and up its height, 0..1 over the top.
	 */
	ROADMAKER_API void AddBeveledPost(const FVector& Base, const FVector& AxisX, const FVector& AxisY, const FVector& AxisZ,
		float Half, float Height, float Bevel, FRMMesh& Out);

	/**
	 * Steel parts with the game's sign pole material (MI_RM_GuardRailPost): its textures are an atlas of many parts,
	 * so every vertex from First on samples one plain area of it, light steel, fully metallic, low roughness (chrome),
	 * found in the real TX_ConveyorPole_BC / _Refl (512 px: x 136..180, y 456..500). UVs are squeezed into it.
	 */
	ROADMAKER_API void MapToPoleChrome(FRMMesh& Mesh, int32 First = 0);

	/** Guard rail: the beam in Beam (painted, the game's H-beam material), the posts in Posts (plain steel). */
	ROADMAKER_API void BuildGuardRail(const TArray<FRMFrame>& Frames, float UVScale, FRMMesh& Beam, FRMMesh& Posts, bool bLowPoly = false);

	/** Continuous concrete jersey barrier. */
	ROADMAKER_API void BuildJerseyBarrier(const TArray<FRMFrame>& Frames, float UVScale, FRMMesh& Concrete, bool bLowPoly = false);

	/** Posts plus a mesh panel (panel uses a masked grid material). */
	ROADMAKER_API void BuildGridFence(const TArray<FRMFrame>& Frames, float UVScale, FRMMesh& Posts, FRMMesh& Panel, float Scale = 1.f, bool bLowPoly = false);

	/**
	 * Concrete fence wall: a solid upright slab Height tall and Thickness thick, standing on the
	 * frames' line and reaching towards +Right (the road side), so its outer face is on the line.
	 * Stays upright on slopes like the grid fence; the top follows the ground line.
	 */
	/**
	 * Steel fence wall, shaped like the game's steel wall: a ribbed panel between a top rail and a
	 * kick rail, ends closed. UVs are laid out for the game's steel wall texture (TX_WallSetSteel_01):
	 * panel in u 0.08..0.54 per 2 m (repeated) / v 0.2..0.9, rails and ends on its dark bands.
	 */
	ROADMAKER_API void BuildSteelFenceWall(const TArray<FRMFrame>& Frames, FRMMesh& Out, float Height = 400.f);
	/**
	 * The 1 m steel fence wall (1.5.0): a plain 0.5 m slab like the other 1 m walls, with the game's 1 m steel wall
	 * look: a 1 m band of the steel wall texture's ribbed sheet, restarting every 2 m like the 4 m steel wall (one
	 * bolt column per 2 m); ends, top and bottom on the texture's black strip.
	 */
	ROADMAKER_API void BuildSteelFenceWallLow(const TArray<FRMFrame>& Frames, FRMMesh& Out, float Height = 100.f);

	ROADMAKER_API void BuildFenceWall(const TArray<FRMFrame>& Frames, float UVScale, FRMMesh& Out, float Height = 400.f, float Thickness = 50.f,
		const FRMWallTexLayout& Layout = FRMWallTexLayout());

	/**
	 * Sign wall (1.4.0), road on +Right: Body = the slab with bevelled edges (metal; plain edges when low poly), Back = a
	 * strip on the back face for the circuit grooves (UV1 = metres up / along, UV2.x = 1 so the circuit material reads
	 * them). The front face is built separately (BuildSignWallFace).
	 */
	ROADMAKER_API void BuildSignWall(const TArray<FRMFrame>& Frames, float UVScale, FRMMesh& Body, FRMMesh& Back, float Height = 400.f,
		float Thickness = 50.f, bool bLowPoly = false);

	/**
	 * The sign face on the road side (+Right), a hair in front of the slab: cut at every design boundary (every RepeatLength
	 * cm), UV0 runs 0..1 across each design and 0 (top) .. 1 (bottom), like the game sign's plane, reading the right way
	 * from the road.
	 */
	ROADMAKER_API void BuildSignWallFace(const TArray<FRMFrame>& Frames, FRMMesh& Face, float Height = 400.f, float Thickness = 50.f,
		float RepeatLength = 800.f);

	/**
	 * Builds the slab that joins 2..N road ends. Ends are ordered by angle around their centroid, the
	 * corners of neighbouring ends are joined by curb fillets (quadratic Bezier whose control point is
	 * where the two road edges meet), and the outline is fan-triangulated from the centroid.
	 * Returns false if the outline is not star-shaped around the centroid (roads too irregular).
	 * OutOutline receives the top outline, useful for fences or debugging.
	 */
	ROADMAKER_API bool BuildIntersection(const TArray<FRMRoadEnd>& Ends, float Height, float UVScale, int32 FilletSegments,
		FRMMesh& Top, FRMMesh& Body, TArray<FVector>* OutOutline = nullptr, TArray<bool>* OutEdgeIsMouth = nullptr,
		float GridSpacing = 250.f, bool bCircuitSides = false, const TArray<bool>* CoveredEdges = nullptr);

	/**
	 * The curved curbs of an intersection: each is the outline run between two neighbouring road
	 * mouths. Points run counter-clockwise around the centre, so the centre is on their +Right side.
	 */
	ROADMAKER_API void GetIntersectionCurbs(const TArray<FVector>& Outline, const TArray<bool>& EdgeIsMouth, TArray<TArray<FVector>>& OutCurbs);

	/**
	 * Side lines of an intersection: a thin strip just above the slab along every curb, Inset cm in
	 * from it, so it continues the side lines of the roads. The strip carries the same marking UVs
	 * as a road top (one side line, no lanes), so the asphalt material draws it in the secondary
	 * colour and shows plain asphalt around the line. Heights are taken from Surface (the slab top),
	 * so the line lies on the slab even where the roads joined are at different heights.
	 */
	ROADMAKER_API void BuildCurbLines(const TArray<TArray<FVector>>& Curbs, float Inset, const FRMMesh& Surface, FRMMesh& Out);

	/**
	 * A slab under any closed outline (Ring, the top edge, last point joins the first; concave is fine): the top with
	 * points every GridSpacing inside, their heights smoothed between the outline's (like an intersection top), the
	 * bottom Height below the outline, and vertical sides. False if the outline crosses itself or is too small.
	 */
	ROADMAKER_API bool BuildSlab(const TArray<FVector>& Ring, float Height, float UVScale, FRMMesh& Top, FRMMesh& Body, float GridSpacing = 250.f, bool bCircuitSides = false,
		const TArray<FVector>* SurfacePoints = nullptr, const TArray<int32>* SurfaceTris = nullptr);
	/** The top surface BuildSlab makes for an outline (points, triangles). BuildSlab takes another one with SurfacePoints / Tris. */
	ROADMAKER_API bool SlabSurface(const TArray<FVector>& Ring, float GridSpacing, TArray<FVector>& OutPoints, TArray<int32>& OutTris);
}
