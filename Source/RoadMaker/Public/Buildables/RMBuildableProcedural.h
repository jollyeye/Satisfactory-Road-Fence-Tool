// Shared base for every Road Maker buildable: a procedural mesh that is rebuilt from small saved
// inputs on spawn, on load and on replication, plus a cost multiplier that scales build cost and
// dismantle refund with the size of the piece.
#pragma once

#include "CoreMinimal.h"
#include "Buildables/FGBuildable.h"
#include "RMGeometry.h"
#include "TimerManager.h"
#include "ProceduralMeshComponent.h"
#include "RMBuildableProcedural.generated.h"

class UProceduralMeshComponent;
class UMaterialInterface;
class UFGFactoryCustomizationDescriptor_Swatch;

/** While one is alive (on the server), Road Maker pieces that begin play just built queue their mesh instead of
 *  building it at once: the queue builds a few each frame (Road Mode lays dozens of long pieces with one click). */
struct ROADMAKER_API FRMDeferMeshes
{
	FRMDeferMeshes();
	~FRMDeferMeshes();

	/** One heavy step per frame (a queued mesh, a Road Mode tile, the click itself): true if this frame is still free,
	 *  and takes it. Spread like this the game runs slower for a moment instead of freezing. */
	static bool ClaimFrame();
};

UCLASS(Abstract)
class ROADMAKER_API ARMBuildableProcedural : public AFGBuildable
{
	GENERATED_BODY()

public:
	ARMBuildableProcedural(const FObjectInitializer& ObjectInitializer);

	virtual void BeginPlay() override;
	/**
	 * The game's build / dismantle effects (UFGMaterialEffectComponent) read every mesh's materials and crash on an
	 * empty slot (issue #23: clients crashed when Smooth Joint / the intersection tools dismantled pieces). Before an
	 * effect starts, every empty slot gets a material (FillEmptyMaterialSlots).
	 */
	virtual TSoftClassPtr<UFGMaterialEffect_Build> GetBuildEffectTemplate_Implementation() const override;
	virtual TSoftClassPtr<UFGMaterialEffect_Build> GetDismantleEffectTemplate_Implementation() const override;
	/** Gives every empty material slot of this actor's meshes a material (this piece's own, else the engine's). */
	void FillEmptyMaterialSlots() const;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual void PostInitProperties() override;

	/**
	 * Blueprint hologram (holding a blueprint): shows this piece's detailed mesh. The game's blueprint preview copies
	 * only a building's static meshes, so our procedural ones were missing; registered for every Road Maker class
	 * (AFGBlueprintHologram::RegisterCustomBuildableVisualization) when the class is loaded.
	 */
	static void ShowInBlueprintHologram(class AFGBlueprintHologram* Hologram, AFGBuildable* Buildable, USceneComponent* Root);
	/**
	 * A piece our code made from another inside a blueprint designer (a painted marking, a cut / joined piece): makes it
	 * part of that design. Call Before before FinishSpawning (the game allows the designer only until begin play), After
	 * after it: adds it to the designer's list unless begin play already did (never twice).
	 */
	static void JoinDesignerBefore(AFGBuildable* New, const AFGBuildable* From);
	static void JoinDesignerAfter(AFGBuildable* New);

	/** Static mesh parts the blueprint hologram should show too (the sign gantry's parts, made at run time). */
	virtual void GetBlueprintPreviewParts(TArray<UStaticMeshComponent*>& Out) const {}

	// IFGSaveInterface (implemented by AFGBuildable)
	virtual void PostLoadGame_Implementation(int32 saveVersion, int32 gameVersion) override;

	// Scale the refund by how big this piece is (the recipe holds the cost of one unit).
	virtual void GetDismantleRefund_Implementation(TArray<FInventoryStack>& out_refund, bool noBuildCostEnabled) const override;
	/** The recipe one unit of this piece costs and gives back (a switched wall: its look's recipe); times the cost multiplier. */
	virtual TSubclassOf<class UFGRecipe> GetRefundRecipe() const { return GetBuiltWithRecipe(); }
	/**
	 * Finishes the build animation first: the game's dismantle effect takes the piece's mesh components, and the
	 * temporary reveal mesh (or chunk meshes) going away under it crashed the game (issue #5: merging roads quickly).
	 */
	virtual void Dismantle_Implementation() override;

	/** Roads and intersections take the vehicle paths and railway tracks lying on them along when dismantled. */
	virtual void GetChildDismantleActors_Implementation(TArray<AActor*>& out_ChildDismantleActors) const override;
	virtual bool DismantlesRiders() const { return false; }

	/** Regenerates the mesh from the saved inputs. */
	virtual void RebuildMesh() PURE_VIRTUAL(ARMBuildableProcedural::RebuildMesh, );

	void SetCostMultiplier(int32 InMultiplier) { mCostMultiplier = FMath::Max(1, InMultiplier); }
	int32 GetCostMultiplier() const { return mCostMultiplier; }
	UProceduralMeshComponent* GetProceduralMesh() const { return mMesh; }
	/** A section of the detailed mesh that is solid but never drawn (stairs): left out of the build animation. */
	virtual bool IsCollisionOnlySection(int32 Section) const { return false; }
	/**
	 * The meshes a preview of this piece is drawn from, one per chunk: the simpler far version where there is one
	 * (bSimple: Road Mode's preview bends every point of every copy, many times a second), else the detailed one.
	 */
	void GetPreviewMeshes(TArray<UProceduralMeshComponent*>& Out, bool bSimple) const
	{
		for (int32 Chunk = 0; Chunk < GetBuiltChunkCount(); ++Chunk)
		{
			UProceduralMeshComponent* Far = bSimple ? GetChunkMesh(Chunk, 1) : nullptr;
			UProceduralMeshComponent* Near = GetChunkMesh(Chunk, 0);
			UProceduralMeshComponent* Use = Far && Far->GetNumSections() > 0 ? Far : Near;
			if (Use && Use->GetNumSections() > 0)
			{
				Out.Add(Use);
			}
		}
	}

	/** Road surface looks (roads and intersections): 0 asphalt, 1 concrete blocks, 2 cyberpunk. */
	static constexpr uint8 NoPreviewLook = 255;
	uint8 GetLook() const { return mLook; }
	uint8 GetShownLook() const { return mPreviewLook != NoPreviewLook ? mPreviewLook : mLook; }
	/** Switches the look (server, or locally for a preview of a replicated change). Free. */
	void SetLook(uint8 Look);
	/** Customizer hover: shows a look without changing it; NoPreviewLook ends it. */
	void SetPreviewLook(uint8 Look);
	/** Top (or body) material of a look, Default for the plain look (holograms show the real surface). */
	UMaterialInterface* GetLookMaterialFor(uint8 Look, bool bTop, UMaterialInterface* Default) const
	{
		const TArray<UMaterialInterface*>& Looks = bTop ? mLookTopMaterials : mLookBodyMaterials;
		return Look > 0 && Looks.IsValidIndex(Look - 1) && Looks[Look - 1] ? Looks[Look - 1] : Default;
	}
	/** The painted colours as resolved from swatch / slot / custom colour (primary, secondary). */
	void GetPaintColours(FLinearColor& OutPrimary, FLinearColor& OutSecondary) const;

	/** The road swatch the game gives unpainted roads (set by the module); cyberpunk roads that still have it get their own colours. */
	static TSubclassOf<UFGFactoryCustomizationDescriptor_Swatch> sDefaultRoadSwatch;

protected:
	/**
	 * Build animation. The game's build effect cannot show a procedural mesh (it hides the building and
	 * animates copies of static meshes), so it is switched off for Road Maker pieces and a short rise
	 * plays instead: the piece grows up from the ground in a fraction of a second (only for pieces that
	 * were just built: not restored from a save, not part of the world that loads or replicates in at the start).
	 */
	virtual void StartRiseAnimation();
	/** Whether a just-built piece plays the build animation and sound (not the hidden Blueprint Road). */
	virtual bool ShowsBuildAnimation() const { return true; }

	/**
	 * Build animation by reveal (roads, intersections) instead of the rise: the surface appears in order
	 * of RevealDistance (cm, per vertex, actor space) with a glowing front, over GetBuildAnimDuration().
	 * The real mesh (with its collision) stays, hidden; a temporary mesh without collision shows the
	 * part built so far, cut smoothly along the front.
	 */
	virtual bool UsesReveal() const { return false; }
	virtual void PrepareReveal() {}
	virtual float RevealDistance(const FVector& LocalPos) const { return 0.f; }
	void StartReveal();
	void StepReveal();
	void EndReveal();
	bool mRevealing = false;
	/** Dismantled: its mesh components stay as they are (the dismantle effect holds them). */
	bool mDismantling = false;
	/**
	 * Ends the build animation and stops every later change to the meshes (sets mDismantling). Called by Dismantle
	 * (server) and when the dismantle effect is about to start (every machine: clients only see the effect).
	 */
	void FreezeForDismantle();
	TArray<FProcMeshSection> mRevealSections;
	/** Where each revealed section comes from (chunk's detailed mesh, section). */
	TArray<TPair<UProceduralMeshComponent*, int32>> mRevealSources;
	TArray<TArray<float>> mRevealDist;
	/**
	 * Triangles of each revealed section in 10 m bins by their farthest distance (first index of each
	 * triangle), and each bin's nearest distance. Bins the front has passed are shown whole and only
	 * re-sent when another bin is done; only the triangles at the front are cut every step.
	 */
	TArray<TArray<TArray<int32>>> mRevealBins;
	TArray<TArray<float>> mRevealBinMin;
	int32 mRevealDoneBins = -1;
	static constexpr float RevealBin = 1000.f; // cm
	float mRevealMaxDist = 0.f;
	float mRevealDuration = 1.f;
	double mRevealStart = 0.0;
	FTimerHandle mRevealTimer;
	UPROPERTY(Transient)
	UProceduralMeshComponent* mRevealMesh = nullptr;
	static constexpr float RevealGlowWidth = 150.f; // cm
	/** How long the build animation of this piece lasts (s): the build sound follows it. */
	virtual float GetBuildAnimDuration() const { return RiseDuration; }
	void StepRiseAnimation();
	bool mLoadedFromSave = false;
	/** Server's world time when the piece was built (-1: from the save). Clients animate only recent ones. */
	UPROPERTY(Replicated)
	float mBuiltServerTime = -1.f;
	FTimerHandle mRiseTimer;
	double mRiseStart = 0.0;
	static constexpr float RiseDuration = 0.6f;

	/** Top / body material for the shown look (index look - 1 of the arrays, else the default). */
	UMaterialInterface* LookMaterial(const TArray<UMaterialInterface*>& Looks, UMaterialInterface* Default) const;

	/** Cyberpunk, unpainted: its own purple and cyan instead of the road swatch. */
	void AdjustColorsForLook(const struct FFactoryCustomizationData& Data, FLinearColor& Primary, FLinearColor& Secondary) const;

	UFUNCTION()
	void OnRep_Look() { RebuildMesh(); }

	UPROPERTY(SaveGame, ReplicatedUsing = OnRep_Look)
	uint8 mLook = 0;
	uint8 mPreviewLook = NoPreviewLook;

	/** Materials of looks 1, 2... (index look - 1) for the top and the body of the slab. */
	UPROPERTY(EditDefaultsOnly, Category = "Road Maker")
	TArray<UMaterialInterface*> mLookTopMaterials;
	UPROPERTY(EditDefaultsOnly, Category = "Road Maker")
	TArray<UMaterialInterface*> mLookBodyMaterials;

	/** Applies a material to a section, falling back to the first slot material. */
	void ApplyMaterial(int32 Section, UMaterialInterface* Material);

	/**
	 * Distance version: subclasses build a simpler copy of their mesh (coarser curve sampling, fewer
	 * fillet points) into mFarMesh with this. Beyond mLODDistance the engine draws only the far mesh,
	 * closer only the detailed one (plain draw distances, no ticking). Collision stays on mMesh.
	 */
	void ApplyFarSection(const FRMMesh& Data, int32 Section, UMaterialInterface* Material);
	void ClearFarMesh();

	/** Second distance level (beyond mLOD2Distance): an even simpler shape, no shadows. */
	void ApplyFar2Section(const FRMMesh& Data, int32 Section, UMaterialInterface* Material);
	void UpdateLODDistances();

	/**
	 * Long pieces are drawn in sections ("chunks") of about 100 m, each with its own detailed / far /
	 * second far mesh, so each section switches detail and is hidden out of view on its own, like a
	 * chain of normal pieces. It stays one piece. Chunk 0 is mMesh / mFarMesh / mFar2Mesh; the others
	 * are made here. Subclasses say how many chunks and which chunk a point (actor space) belongs to,
	 * call PrepareChunks() at the start of RebuildMesh and ApplyNearSection for the detailed sections.
	 */
	virtual int32 GetChunkCount() const { return 1; }
	virtual int32 GetChunkOf(const FVector& LocalPos) const { return 0; }
	void PrepareChunks();
	/** A detailed section (with collision if asked), split into the chunks. */
	void ApplyNearSection(const FRMMesh& Data, int32 Section, bool bCollision, UMaterialInterface* Material);
	/** Mesh component of a chunk: Level 0 detailed, 1 far, 2 second far. */
	UProceduralMeshComponent* GetChunkMesh(int32 Chunk, int32 Level) const;
	int32 GetBuiltChunkCount() const { return 1 + mChunkMeshes.Num() / 3; }
	/** Every mesh component of the piece (all chunks and levels): paint, colours. */
	void ForEachMeshComponent(TFunctionRef<void(UProceduralMeshComponent*)> Fn) const;

	/** The chunks after the first: [(chunk - 1) * 3 + level]. */
	UPROPERTY(Transient)
	TArray<UProceduralMeshComponent*> mChunkMeshes;
	TArray<int32> mChunkShownLOD;

public:
	/**
	 * Shows the detailed or the far mesh of every Road Maker piece in the world for this camera.
	 * Called a few times per second by the module (local player only); uses the distance to the
	 * nearest point of each piece's bounds, so long roads switch where you actually are.
	 */
	static void UpdateLODsForCamera(UWorld* World, const FVector& Camera);

	/** Console RM.ShowLOD: every piece shows this level (0 detailed, 1 far, 2 second far), -1 = by distance. */
	static int32 sForcedLOD;

	/** Debugging (RM.Wireframe): each mesh component of the piece with its level (0..2) and whether it is shown. */
	void GetMeshesByLevel(TArray<TPair<UProceduralMeshComponent*, int32>>& Out) const;

protected:
	/** 0 = detailed, 1 = far mesh, 2 = second far mesh (every chunk). */
	void SetShownLOD(int32 Level);
	void SetChunkShownLOD(int32 Chunk, int32 Level);
	int32 mShownLOD = 0;

	UPROPERTY(VisibleAnywhere, Category = "Road Maker")
	UProceduralMeshComponent* mMesh;

	/** Low-poly copy drawn beyond mLODDistance (no collision). */
	UPROPERTY(VisibleAnywhere, Category = "Road Maker")
	UProceduralMeshComponent* mFarMesh;

	/** Lowest-detail copy drawn beyond mLOD2Distance (no collision, no shadows). */
	UPROPERTY(VisibleAnywhere, Category = "Road Maker")
	UProceduralMeshComponent* mFar2Mesh;

	/** Switch distance in cm between the detailed and the far mesh. 0 = no far mesh. */
	UPROPERTY(EditDefaultsOnly, Category = "Road Maker|LOD")
	float mLODDistance = 8000.f;

	/** Switch distance in cm between the far mesh and the second far mesh. 0 = no second level. */
	UPROPERTY(EditDefaultsOnly, Category = "Road Maker|LOD")
	float mLOD2Distance = 0.f;

	/** How many recipe units this piece cost. Saved so the refund matches what was paid. */
	UPROPERTY(SaveGame, Replicated)
	int32 mCostMultiplier = 1;

	/** Texture tiling distance in cm. */
	UPROPERTY(EditDefaultsOnly, Category = "Road Maker")
	float mUVScale = 400.f;

private:
	/** Waiting in the mesh queue (see FRMDeferMeshes). */
	bool mMeshQueued = false;
	/** Builds queued meshes for up to a few ms (at least one); false once the queue is empty. */
	static bool BuildQueuedMeshes();

	/** Paths and tracks found on this piece, kept for a moment (the dismantle highlight asks every frame). */
	mutable TArray<TWeakObjectPtr<AActor>> mRiderCache;
	/** Vehicle path segments on this piece: not handed to the game as children (issue #11), removed after it. */
	mutable TArray<TWeakObjectPtr<AActor>> mPathCache;
	mutable double mRiderCacheTime = -1.0;
	/** Finds the tracks, markings (mRiderCache) and vehicle paths (mPathCache) on this piece; cached for 1 s. */
	void RefreshRiders(bool bForce) const;
};
