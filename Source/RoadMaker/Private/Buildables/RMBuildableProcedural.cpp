#include "Buildables/RMBuildableProcedural.h"
#include "Hologram/FGBlueprintHologram.h"
#include "Buildables/FGBuildableBlueprintDesigner.h"
#include "Holograms/RMHologramLook.h"
#include "Templates/RMRoadTemplate.h"
#include "RMSound.h"
#include "RoadMakerModule.h"
#include "FGFactoryColoringTypes.h"
#include "ProceduralMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "FGInventoryComponent.h"
#include "Materials/Material.h"
#include "Net/UnrealNetwork.h"
#include "EngineUtils.h"
#include "Components/SplineComponent.h"
#include "Buildables/FGBuildableRailroadTrack.h"
#include "Buildables/RMBuildableMarking.h"
#include "WheeledVehicles/FGVehiclePathSegment.h"
#include "WheeledVehicles/FGVehicleSubsystem.h"
#include "FGDismantleInterface.h"
#include "HAL/PlatformTime.h"
#include "Engine/World.h"
#include "GameFramework/GameStateBase.h"
#include "RMPerf.h"
#include "Containers/Ticker.h"
#include "HAL/IConsoleManager.h"

namespace RMRiders
{
	/** Vehicle paths left by dismantled roads: removed one per frame (defined with the rider code below). */
	void QueuePaths(const TArray<TWeakObjectPtr<AActor>>& Paths);
}

ARMBuildableProcedural::ARMBuildableProcedural(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	mMesh = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("ProceduralMesh"));
	if (RootComponent)
	{
		mMesh->SetupAttachment(RootComponent);
	}
	else
	{
		SetRootComponent(mMesh);
	}

	// Triangle collision straight from the render mesh: vehicles and pioneers can drive and walk on it,
	// and the build gun can aim at it for dismantling and fence placement.
	mMesh->bUseComplexAsSimpleCollision = true;
	mMesh->SetCollisionProfileName(TEXT("BlockAll"));
	mMesh->SetCastShadow(true);

	mFarMesh = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("ProceduralMeshFar"));
	mFarMesh->SetupAttachment(mMesh);
	mFarMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	mFarMesh->SetCanEverAffectNavigation(false);
	mFarMesh->SetCastShadow(true);

	mFar2Mesh = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("ProceduralMeshFar2"));
	mFar2Mesh->SetupAttachment(mMesh);
	mFar2Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	mFar2Mesh->SetCanEverAffectNavigation(false);
	mFar2Mesh->SetCastShadow(false);

	// No game build effect (it would hide the piece for the whole animation and show nothing); see StartRiseAnimation.
	mSkipBuildEffect = true;
}

namespace
{
	int32 GDeferMeshes = 0;
	TArray<TWeakObjectPtr<ARMBuildableProcedural>> GMeshQueue;
	int32 GMeshHead = 0;
	FTSTicker::FDelegateHandle GMeshTicker;
}

FRMDeferMeshes::FRMDeferMeshes()
{
	++GDeferMeshes;
}

FRMDeferMeshes::~FRMDeferMeshes()
{
	--GDeferMeshes;
}

bool FRMDeferMeshes::ClaimFrame()
{
	static uint64 Claimed = MAX_uint64;
	if (Claimed == GFrameCounter)
	{
		return false;
	}
	Claimed = GFrameCounter;
	return true;
}

void ARMBuildableProcedural::PostInitProperties()
{
	Super::PostInitProperties();
#if !WITH_EDITOR
	if (HasAnyFlags(RF_ClassDefaultObject))
	{
		AFGBlueprintHologram::RegisterCustomBuildableVisualization(GetClass(),
			AFGBlueprintHologram::FCreateBuildableVisualizationDelegate::CreateStatic(&ARMBuildableProcedural::ShowInBlueprintHologram));
	}
#endif
}

void ARMBuildableProcedural::JoinDesignerBefore(AFGBuildable* New, const AFGBuildable* From)
{
	if (New && From && From->GetBlueprintDesigner())
	{
		New->SetInsideBlueprintDesigner(From->GetBlueprintDesigner());
	}
}

void ARMBuildableProcedural::JoinDesignerAfter(AFGBuildable* New)
{
	AFGBuildableBlueprintDesigner* Designer = New ? New->GetBlueprintDesigner() : nullptr;
	if (!Designer)
	{
		return;
	}
	const bool bListed = Designer->GetBuildablesInBlueprintDesigner().Contains(New);
	if (!bListed)
	{
		Designer->OnBuildableConstructedInsideDesigner(New);
	}
	UE_LOG(LogRoadMaker, Verbose, TEXT("Blueprint designer: %s %s (%d buildings in the designer)"), *New->GetName(),
		bListed ? TEXT("was listed by its begin play") : TEXT("added"), Designer->GetBuildablesInBlueprintDesigner().Num());
}

void ARMBuildableProcedural::ShowInBlueprintHologram(AFGBlueprintHologram* Hologram, AFGBuildable* Buildable, USceneComponent* Root)
{
	ARMBuildableProcedural* Piece = Cast<ARMBuildableProcedural>(Buildable);
	if (!Hologram || !Piece || !Root || !Piece->mMesh)
	{
		return;
	}
	// The piece lives in the blueprint's own world, where it may never have begun play: build its mesh there first.
	if (Piece->mMesh->GetNumSections() == 0)
	{
		Piece->RebuildMesh();
	}
	RMRoadTemplate::NotePiece(Hologram, Piece); // for Road Mode (the blueprint read as a road template)
	const FTransform ActorT = Piece->GetActorTransform();
	TArray<UProceduralMeshComponent*> Sources;
	for (int32 Chunk = 0; Chunk < Piece->GetBuiltChunkCount(); ++Chunk)
	{
		if (UProceduralMeshComponent* Src = Piece->GetChunkMesh(Chunk, 0))
		{
			Sources.AddUnique(Src);
		}
	}
	// The paint lives in each mesh's custom primitive data (the materials read it): copied along.
	auto CopyLook = [](const UPrimitiveComponent* From, UPrimitiveComponent* To)
	{
		const TArray<float>& Data = From->GetCustomPrimitiveData().Data;
		for (int32 I = 0; I < Data.Num(); ++I)
		{
			To->SetCustomPrimitiveDataFloat(I, Data[I]);
		}
		// The hologram's valid look (stencil 2), like our own holograms.
		To->SetRenderCustomDepth(true);
		To->SetCustomDepthStencilValue(2);
		To->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		To->SetCastShadow(false);
	};
	int32 Copied = 0;
	for (UProceduralMeshComponent* Src : Sources)
	{
		// Not the invisible collision-only meshes (the gantry's boxes).
		if (Src->GetNumSections() == 0 || !Src->bRenderInMainPass)
		{
			continue;
		}
		UProceduralMeshComponent* Copy = NewObject<UProceduralMeshComponent>(Hologram);
		Copy->SetupAttachment(Root);
		Copy->SetRelativeTransform(Src->GetComponentTransform().GetRelativeTransform(ActorT));
		for (int32 I = 0; I < Src->GetNumSections(); ++I)
		{
			if (FProcMeshSection* Section = Src->GetProcMeshSection(I))
			{
				Copy->SetProcMeshSection(I, *Section);
				Copy->SetMaterial(I, RMHologramLook::HoloVersion(Src->GetMaterial(I)));
			}
		}
		CopyLook(Src, Copy);
		Copy->RegisterComponent();
		++Copied;
	}
	TArray<UStaticMeshComponent*> Parts;
	Piece->GetBlueprintPreviewParts(Parts);
	for (UStaticMeshComponent* Src : Parts)
	{
		if (!Src || !Src->GetStaticMesh())
		{
			continue;
		}
		UStaticMeshComponent* Copy = NewObject<UStaticMeshComponent>(Hologram);
		Copy->SetupAttachment(Root);
		Copy->SetRelativeTransform(Src->GetComponentTransform().GetRelativeTransform(ActorT));
		Copy->SetMobility(EComponentMobility::Movable);
		Copy->SetStaticMesh(Src->GetStaticMesh());
		for (int32 I = 0; I < Src->GetNumMaterials(); ++I)
		{
			Copy->SetMaterial(I, Src->GetMaterial(I));
		}
		CopyLook(Src, Copy);
		Copy->RegisterComponent();
		++Copied;
	}
	UE_LOG(LogRoadMaker, Verbose, TEXT("Blueprint hologram: %s shows %d mesh pieces"), *Piece->GetName(), Copied);
}

void ARMBuildableProcedural::BeginPlay()
{
	// Just built: not restored from a save, and not one of the actors that arrive with the world when it
	// loads or when a client joins (those all start within the first seconds).
	const UWorld* World = GetWorld();
	const bool bJustBuilt = !mLoadedFromSave && World && World->GetTimeSeconds() > 20.0;
	Super::BeginPlay();
	UpdateLODDistances();
	// The build animation and sound. A client can't tell a new piece from one it only now receives (joining, or
	// a piece sent late), so the server says when it was built (issue #32: old roads rose again after joining).
	const AGameStateBase* State = World ? World->GetGameState() : nullptr;
	bool bAnimate = bJustBuilt;
	if (!HasAuthority())
	{
		bAnimate = State && mBuiltServerTime >= 0.f
			&& FMath::Abs(State->GetServerWorldTimeSeconds() - mBuiltServerTime) < 10.0;
	}
	else if (bJustBuilt && State)
	{
		mBuiltServerTime = static_cast<float>(State->GetServerWorldTimeSeconds());
	}
	// Collision is worked out in the background (no hitch when a long road or fence is built, replaced or
	// rebuilt; the old collision stays until the new one is ready), except for pieces arriving with the
	// world: someone may be standing on them as the save loads.
	mMesh->bUseAsyncCooking = bJustBuilt;
	if (bJustBuilt && HasAuthority() && GDeferMeshes > 0)
	{
		// Built a moment later by the mesh queue (see FRMDeferMeshes), the rise animation with it.
		mMeshQueued = true;
		GMeshQueue.Add(this);
		if (!GMeshTicker.IsValid())
		{
			GMeshTicker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([](float)
			{
				const bool bMore = ARMBuildableProcedural::BuildQueuedMeshes();
				if (!bMore)
				{
					GMeshTicker.Reset();
				}
				return bMore;
			}));
		}
	}
	else
	{
		RebuildMesh();
	}
	mMesh->bUseAsyncCooking = true;
	if (bJustBuilt && HasAuthority())
	{
		// Vehicle paths built at the same time (a blueprint, Road Mode) check whether vehicles fit before this piece's
		// collision is ready (it is worked out in the background) and stay red: the paths around it are checked again
		// once it is (the game does the check itself, in the background).
		TWeakObjectPtr<ARMBuildableProcedural> Weak(this);
		for (const float Delay : { 2.f, 6.f })
		{
			FTimerHandle Handle;
			GetWorldTimerManager().SetTimer(Handle, FTimerDelegate::CreateLambda([Weak]()
			{
				ARMBuildableProcedural* Piece = Weak.Get();
				AFGVehicleSubsystem* Vehicles = Piece ? AFGVehicleSubsystem::Get(Piece->GetWorld()) : nullptr;
				if (Vehicles && !Piece->IsActorBeingDestroyed())
				{
					Vehicles->InvalidateVehiclePathsInVolume(Piece->GetComponentsBoundingBox(true).ExpandBy(500.f));
				}
			}), Delay, false);
		}
	}
	if (bAnimate && ShowsBuildAnimation() && !mMeshQueued)
	{
		StartRiseAnimation();
		// The game's build sound is played by its build effect, which Road Maker pieces skip (see the
		// constructor): play the same sound ourselves.
		RMSound::PlayBuild(this, GetBuildAnimDuration());
	}
}

bool ARMBuildableProcedural::BuildQueuedMeshes()
{
	// No frame of its own any more (2026-11-20): since the mesh diet our meshes are cheap, and taking whole frames
	// held back Road Mode's tiles (the game's buildings appeared late). The queue just keeps to its small budget.
	const double Start = FPlatformTime::Seconds();
	int32 Done = 0;
	while (GMeshHead < GMeshQueue.Num())
	{
		ARMBuildableProcedural* Piece = GMeshQueue[GMeshHead++].Get();
		if (!IsValid(Piece) || Piece->IsActorBeingDestroyed() || !Piece->mMeshQueued)
		{
			continue;
		}
		Piece->mMeshQueued = false;
		if (Piece->mDismantling)
		{
			continue;
		}
		const double T0 = FPlatformTime::Seconds();
		Piece->mMesh->bUseAsyncCooking = true; // collision in the background, as for any piece just built
		Piece->RebuildMesh();
		if (Piece->ShowsBuildAnimation())
		{
			Piece->StartRiseAnimation();
			// One build sound for pieces appearing together (not one per frame of the queue).
			static double LastSound = -10.0;
			if (T0 - LastSound > 0.5)
			{
				LastSound = T0;
				RMSound::PlayBuild(Piece, Piece->GetBuildAnimDuration());
			}
		}
		++Done;
		const double Ms = (FPlatformTime::Seconds() - T0) * 1000.0;
		if (Ms > 10.0)
		{
			UE_LOG(LogRoadMaker, Verbose, TEXT("Mesh queue: %s built in %.1f ms (%d waiting)"), *Piece->GetName(), Ms, GMeshQueue.Num() - GMeshHead);
		}
		if (FPlatformTime::Seconds() - Start > 0.006)
		{
			break;
		}
	}
	if (GMeshHead >= GMeshQueue.Num())
	{
		GMeshQueue.Reset();
		GMeshHead = 0;
		return false;
	}
	return true;
}

void ARMBuildableProcedural::FreezeForDismantle()
{
	// The build animation ends now: its reveal mesh would be destroyed at its end, while the dismantle effect
	// still holds it; the rise animation scales the actor under the effect. A mesh still waiting in the queue is
	// not built any more, and nothing rebuilds the meshes from now on (the effect holds them and their materials).
	if (mRevealing)
	{
		EndReveal();
	}
	if (UWorld* World = GetWorld())
	{
		if (World->GetTimerManager().IsTimerActive(mRiseTimer))
		{
			World->GetTimerManager().ClearTimer(mRiseTimer);
			SetActorScale3D(FVector::OneVector);
		}
	}
	mMeshQueued = false;
	mDismantling = true;
}

void ARMBuildableProcedural::Dismantle_Implementation()
{
	FreezeForDismantle();
	if (HasAuthority() && DismantlesRiders())
	{
		// The vehicle paths on it go after it, one per frame (handing them all to the game in the frame of a mass
		// dismantle broke its vehicle path network: issue #11).
		RefreshRiders(true);
		RMRiders::QueuePaths(mPathCache);
	}
	Super::Dismantle_Implementation();
}

void ARMBuildableProcedural::StartRiseAnimation()
{
	if (mDismantling)
	{
		return;
	}
	if (UsesReveal())
	{
		StartReveal();
		return;
	}
	if (UWorld* World = GetWorld())
	{
		mRiseStart = World->GetTimeSeconds();
		SetActorScale3D(FVector(1.f, 1.f, 0.02f));
		World->GetTimerManager().SetTimer(mRiseTimer, this, &ARMBuildableProcedural::StepRiseAnimation, 0.02f, true);
	}
}

void ARMBuildableProcedural::StepRiseAnimation()
{
	const UWorld* World = GetWorld();
	const float T = World ? FMath::Clamp(static_cast<float>(World->GetTimeSeconds() - mRiseStart) / RiseDuration, 0.f, 1.f) : 1.f;
	const float Eased = T * T * (3.f - 2.f * T);
	SetActorScale3D(FVector(1.f, 1.f, FMath::Max(0.02f, Eased)));
	if (T >= 1.f)
	{
		SetActorScale3D(FVector::OneVector);
		if (World)
		{
			GetWorldTimerManager().ClearTimer(mRiseTimer);
		}
	}
}

void ARMBuildableProcedural::UpdateLODDistances()
{
	// Start detailed; UpdateLODsForCamera switches as the camera moves.
	SetShownLOD(0);
}

void ARMBuildableProcedural::SetShownLOD(int32 Level)
{
	if (!mMesh || !mFarMesh || !mFar2Mesh)
	{
		return;
	}
	mShownLOD = Level;
	for (int32 Chunk = 0; Chunk < GetBuiltChunkCount(); ++Chunk)
	{
		SetChunkShownLOD(Chunk, Level);
	}
}

void ARMBuildableProcedural::SetChunkShownLOD(int32 Chunk, int32 Level)
{
	if (mChunkShownLOD.Num() != GetBuiltChunkCount())
	{
		mChunkShownLOD.Init(0, GetBuiltChunkCount());
	}
	mChunkShownLOD[Chunk] = Level;
	// Checked every time: the game's own build/dismantle effects may change visibility too.
	for (int32 L = 0; L < 3; ++L)
	{
		UProceduralMeshComponent* M = GetChunkMesh(Chunk, L);
		if (M && M->IsVisible() != (Level == L))
		{
			M->SetVisibility(Level == L); // collision (on the detailed meshes) is unaffected by visibility
		}
	}
}

UProceduralMeshComponent* ARMBuildableProcedural::GetChunkMesh(int32 Chunk, int32 Level) const
{
	if (Chunk == 0)
	{
		return Level == 0 ? mMesh : Level == 1 ? mFarMesh : mFar2Mesh;
	}
	const int32 Index = (Chunk - 1) * 3 + Level;
	return mChunkMeshes.IsValidIndex(Index) ? mChunkMeshes[Index] : nullptr;
}

void ARMBuildableProcedural::ForEachMeshComponent(TFunctionRef<void(UProceduralMeshComponent*)> Fn) const
{
	for (UProceduralMeshComponent* M : { mMesh, mFarMesh, mFar2Mesh })
	{
		if (M)
		{
			Fn(M);
		}
	}
	for (UProceduralMeshComponent* M : mChunkMeshes)
	{
		if (M)
		{
			Fn(M);
		}
	}
}

void ARMBuildableProcedural::PrepareChunks()
{
	const int32 Wanted = FMath::Max(1, GetChunkCount());
	const int32 WantedExtra = (Wanted - 1) * 3;
	// Fewer chunks than before: the extra components go (not once dismantled: the dismantle effect holds them).
	while (!mDismantling && mChunkMeshes.Num() > WantedExtra)
	{
		if (UProceduralMeshComponent* M = mChunkMeshes.Pop())
		{
			// Its stable name freed now (a destroyed component keeps it until garbage collection): a later chunk with
			// the same index gets the name again.
			M->Rename(nullptr, nullptr, REN_DontCreateRedirectors | REN_DoNotDirty | REN_NonTransactional);
			M->DestroyComponent();
		}
	}
	for (UProceduralMeshComponent* M : mChunkMeshes)
	{
		M->ClearAllMeshSections();
	}
	// More: copies of the detailed / far / second far setup, attached to the main mesh.
	while (mChunkMeshes.Num() < WantedExtra)
	{
		const int32 Level = mChunkMeshes.Num() % 3;
		// Same name on the server and every client, and net addressable (issue #10): a player walking on a long road's
		// later piece stands on this component, and the client names it to the server as its movement base. With a
		// made-up name the server could not find it and kept correcting the player (rubber banding while walking).
		const FName Name(*FString::Printf(TEXT("RMChunk_%d"), mChunkMeshes.Num()));
		if (UObject* Old = StaticFindObjectFast(nullptr, this, Name))
		{
			Old->Rename(nullptr, nullptr, REN_DontCreateRedirectors | REN_DoNotDirty | REN_NonTransactional);
		}
		UProceduralMeshComponent* M = NewObject<UProceduralMeshComponent>(this, Name, RF_Transient);
		M->SetNetAddressable();
		M->SetupAttachment(mMesh);
		if (Level == 0)
		{
			M->bUseComplexAsSimpleCollision = true;
			M->bUseAsyncCooking = mMesh->bUseAsyncCooking;
			M->SetCollisionProfileName(mMesh->GetCollisionProfileName());
			M->SetCastShadow(mMesh->CastShadow);
		}
		else
		{
			M->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			M->SetCanEverAffectNavigation(false);
			M->SetCastShadow(Level == 1 ? mFarMesh->CastShadow : mFar2Mesh->CastShadow);
		}
		M->RegisterComponent();
		mChunkMeshes.Add(M);
	}
	for (UProceduralMeshComponent* M : mChunkMeshes)
	{
		if (M && M->GetCollisionEnabled() != ECollisionEnabled::NoCollision)
		{
			M->bUseAsyncCooking = mMesh->bUseAsyncCooking;
		}
	}
	mChunkShownLOD.Init(mShownLOD, GetBuiltChunkCount());
}

namespace
{
	/** Splits a mesh into chunks by the chunk of each triangle's centre. */
	void ChunkSplitMesh(const FRMMesh& In, int32 Count, TFunctionRef<int32(const FVector&)> ChunkOf, TArray<FRMMesh>& Out)
	{
		Out.SetNum(Count);
		for (FRMMesh& M : Out)
		{
			M.Reset();
		}
		TArray<TArray<int32>> Remap;
		Remap.SetNum(Count);
		for (TArray<int32>& R : Remap)
		{
			R.Init(INDEX_NONE, In.Vertices.Num());
		}
		const bool bN = In.Normals.Num() == In.Vertices.Num();
		const bool bUV = In.UVs.Num() == In.Vertices.Num();
		const bool bT = In.Tangents.Num() == In.Vertices.Num();
		const bool bM1 = In.MarkUV1.Num() == In.Vertices.Num();
		const bool bM2 = In.MarkUV2.Num() == In.Vertices.Num();
		const bool bM3 = In.MarkUV3.Num() == In.Vertices.Num();
		for (int32 K = 0; K + 2 < In.Triangles.Num(); K += 3)
		{
			const FVector Centre = (In.Vertices[In.Triangles[K]] + In.Vertices[In.Triangles[K + 1]] + In.Vertices[In.Triangles[K + 2]]) / 3.f;
			const int32 C = FMath::Clamp(ChunkOf(Centre), 0, Count - 1);
			FRMMesh& M = Out[C];
			for (int32 J = 0; J < 3; ++J)
			{
				const int32 V = In.Triangles[K + J];
				int32& Mapped = Remap[C][V];
				if (Mapped == INDEX_NONE)
				{
					Mapped = M.Vertices.Add(In.Vertices[V]);
					if (bN) { M.Normals.Add(In.Normals[V]); }
					if (bUV) { M.UVs.Add(In.UVs[V]); }
					if (bT) { M.Tangents.Add(In.Tangents[V]); }
					if (bM1) { M.MarkUV1.Add(In.MarkUV1[V]); }
					if (bM2) { M.MarkUV2.Add(In.MarkUV2[V]); }
					if (bM3) { M.MarkUV3.Add(In.MarkUV3[V]); }
				}
				M.Triangles.Add(Mapped);
			}
		}
	}
}

void ARMBuildableProcedural::ApplyNearSection(const FRMMesh& Data, int32 Section, bool bCollision, UMaterialInterface* Material)
{
	UMaterialInterface* Mat = Material ? Material : UMaterial::GetDefaultMaterial(MD_Surface);
	const int32 Count = GetBuiltChunkCount();
	if (Count <= 1)
	{
		Data.ApplyToSection(mMesh, Section, bCollision);
		mMesh->SetMaterial(Section, Mat);
		return;
	}
	TArray<FRMMesh> Parts;
	ChunkSplitMesh(Data, Count, [this](const FVector& P) { return GetChunkOf(P); }, Parts);
	for (int32 C = 0; C < Count; ++C)
	{
		if (UProceduralMeshComponent* M = GetChunkMesh(C, 0))
		{
			Parts[C].ApplyToSection(M, Section, bCollision);
			M->SetMaterial(Section, Mat);
		}
	}
}

int32 ARMBuildableProcedural::sForcedLOD = -1;

void ARMBuildableProcedural::GetMeshesByLevel(TArray<TPair<UProceduralMeshComponent*, int32>>& Out) const
{
	for (int32 Chunk = 0; Chunk < GetBuiltChunkCount(); ++Chunk)
	{
		for (int32 L = 0; L < 3; ++L)
		{
			if (UProceduralMeshComponent* M = GetChunkMesh(Chunk, L))
			{
				Out.Emplace(M, L);
			}
		}
	}
}

void ARMBuildableProcedural::UpdateLODsForCamera(UWorld* World, const FVector& Camera)
{
	if (!World)
	{
		return;
	}
	if (sForcedLOD >= 0)
	{
		for (TActorIterator<ARMBuildableProcedural> It(World); It; ++It)
		{
			ARMBuildableProcedural* Piece = *It;
			if (!Piece || !Piece->mMesh)
			{
				continue;
			}
			for (int32 Chunk = 0; Chunk < Piece->GetBuiltChunkCount(); ++Chunk)
			{
				int32 Level = sForcedLOD;
				while (Level > 0 && (!Piece->GetChunkMesh(Chunk, Level) || Piece->GetChunkMesh(Chunk, Level)->GetNumSections() == 0))
				{
					--Level; // not made for this piece: the next more detailed one
				}
				Piece->SetChunkShownLOD(Chunk, Level);
			}
		}
		return;
	}
	for (TActorIterator<ARMBuildableProcedural> It(World); It; ++It)
	{
		ARMBuildableProcedural* Piece = *It;
		if (!Piece || !Piece->mMesh || Piece->mLODDistance <= 0.f || Piece->mFarMesh->GetNumSections() == 0)
		{
			if (Piece)
			{
				Piece->SetShownLOD(0);
			}
			continue;
		}
		// Each chunk (long pieces) switches on its own, by the distance to its own bounds.
		const int32 Chunks = Piece->GetBuiltChunkCount();
		if (Piece->mChunkShownLOD.Num() != Chunks)
		{
			Piece->mChunkShownLOD.Init(Piece->mShownLOD, Chunks);
		}
		for (int32 Chunk = 0; Chunk < Chunks; ++Chunk)
		{
			UProceduralMeshComponent* Near = Piece->GetChunkMesh(Chunk, 0);
			if (!Near)
			{
				continue;
			}
			const float Dist = FMath::Sqrt(Near->Bounds.GetBox().ComputeSquaredDistanceToPoint(Camera));
			const int32 Shown = Piece->mChunkShownLOD[Chunk];
			// A little hysteresis so standing at a switch distance does not flicker.
			auto Beyond = [Dist](float Switch, bool bBeyondNow) { return Dist > (bBeyondNow ? Switch * 0.9f : Switch); };
			int32 Level = Beyond(Piece->mLODDistance, Shown >= 1) ? 1 : 0;
			UProceduralMeshComponent* Far2 = Piece->GetChunkMesh(Chunk, 2);
			if (Level == 1 && Piece->mLOD2Distance > Piece->mLODDistance && Far2 && Far2->GetNumSections() > 0
				&& Beyond(Piece->mLOD2Distance, Shown >= 2))
			{
				Level = 2;
			}
			Piece->SetChunkShownLOD(Chunk, Level);
		}
		Piece->mShownLOD = Piece->mChunkShownLOD.Num() > 0 ? Piece->mChunkShownLOD[0] : 0;
	}
}

void ARMBuildableProcedural::ClearFarMesh()
{
	for (int32 Chunk = 0; Chunk < GetBuiltChunkCount(); ++Chunk)
	{
		for (int32 Level = 1; Level < 3; ++Level)
		{
			if (UProceduralMeshComponent* M = GetChunkMesh(Chunk, Level))
			{
				M->ClearAllMeshSections();
			}
		}
	}
}

namespace
{
	void ApplyLevelSection(const FRMMesh& Data, int32 Section, UMaterialInterface* Material, int32 Count, TFunctionRef<UProceduralMeshComponent*(int32)> MeshOf, TFunctionRef<int32(const FVector&)> ChunkOf)
	{
		UMaterialInterface* Mat = Material ? Material : UMaterial::GetDefaultMaterial(MD_Surface);
		if (Count <= 1)
		{
			if (UProceduralMeshComponent* M = MeshOf(0))
			{
				Data.ApplyToSection(M, Section, false);
				M->SetMaterial(Section, Mat);
			}
			return;
		}
		TArray<FRMMesh> Parts;
		ChunkSplitMesh(Data, Count, ChunkOf, Parts);
		for (int32 C = 0; C < Count; ++C)
		{
			if (UProceduralMeshComponent* M = MeshOf(C))
			{
				Parts[C].ApplyToSection(M, Section, false);
				M->SetMaterial(Section, Mat);
			}
		}
	}
}

void ARMBuildableProcedural::ApplyFarSection(const FRMMesh& Data, int32 Section, UMaterialInterface* Material)
{
	if (!mFarMesh || mLODDistance <= 0.f || IsRunningDedicatedServer())
	{
		return;
	}
	ApplyLevelSection(Data, Section, Material, GetBuiltChunkCount(),
		[this](int32 C) { return GetChunkMesh(C, 1); }, [this](const FVector& P) { return GetChunkOf(P); });
}

void ARMBuildableProcedural::ApplyFar2Section(const FRMMesh& Data, int32 Section, UMaterialInterface* Material)
{
	if (!mFar2Mesh || mLOD2Distance <= 0.f || IsRunningDedicatedServer())
	{
		return;
	}
	ApplyLevelSection(Data, Section, Material, GetBuiltChunkCount(),
		[this](int32 C) { return GetChunkMesh(C, 2); }, [this](const FVector& P) { return GetChunkOf(P); });
}

void ARMBuildableProcedural::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ARMBuildableProcedural, mCostMultiplier);
	DOREPLIFETIME(ARMBuildableProcedural, mLook);
	DOREPLIFETIME_CONDITION(ARMBuildableProcedural, mBuiltServerTime, COND_InitialOnly);
}

void ARMBuildableProcedural::PostLoadGame_Implementation(int32 saveVersion, int32 gameVersion)
{
	Super::PostLoadGame_Implementation(saveVersion, gameVersion);
	mLoadedFromSave = true;
	// Saved inputs are restored by now; the mesh itself is never saved.
	RebuildMesh();
}

void ARMBuildableProcedural::GetDismantleRefund_Implementation(TArray<FInventoryStack>& out_refund, bool noBuildCostEnabled) const
{
	Super::GetDismantleRefund_Implementation(out_refund, noBuildCostEnabled);
	for (FInventoryStack& Stack : out_refund)
	{
		Stack.NumItems *= mCostMultiplier;
	}
}

void ARMBuildableProcedural::ApplyMaterial(int32 Section, UMaterialInterface* Material)
{
	// Every section needs a material: the game's build/dismantle effect reads them all and
	// crashes on an empty slot. Fall back to the engine default until a real one is assigned.
	if (mMesh)
	{
		mMesh->SetMaterial(Section, Material ? Material : UMaterial::GetDefaultMaterial(MD_Surface));
	}
}

namespace RMRiders
{
	TAutoConsoleVariable<int32> CVarDismantleRiders(TEXT("RM.DismantleRiders"), 1,
		TEXT("1: dismantling a road or intersection also removes the vehicle paths, tracks and lane markings on it. 0: they stay (issue #11 fallback)."));

	TAutoConsoleVariable<int32> CVarPathsAsChildren(TEXT("RM.DismantlePathsAsChildren"), 0,
		TEXT("1: vehicle paths on a dismantled road go with it as its children, in the same frame (before 1.5.1). 0: removed after it, one per frame (issue #11)."));

	/** Not destroyed, not on its way out, not dismantled already (by another piece of the same mass dismantle). */
	bool IsAlive(const AActor* Actor)
	{
		if (!IsValid(Actor) || Actor->IsActorBeingDestroyed())
		{
			return false;
		}
		const AFGBuildable* Buildable = Cast<AFGBuildable>(Actor);
		return !Buildable || !Buildable->GetIsDismantled();
	}

	/** Vehicle paths left by dismantled roads: removed one per frame, as if dismantled by hand (issue #11). */
	TArray<TWeakObjectPtr<AActor>> GPathQueue;
	FTSTicker::FDelegateHandle GPathTicker;

	void QueuePaths(const TArray<TWeakObjectPtr<AActor>>& Paths)
	{
		for (const TWeakObjectPtr<AActor>& P : Paths)
		{
			GPathQueue.AddUnique(P);
		}
		if (GPathQueue.Num() == 0 || GPathTicker.IsValid())
		{
			return;
		}
		GPathTicker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([](float)
		{
			while (GPathQueue.Num() > 0)
			{
				AActor* Path = GPathQueue[0].Get();
				GPathQueue.RemoveAt(0);
				if (Path && IsAlive(Path) && Path->Implements<UFGDismantleInterface>())
				{
					IFGDismantleInterface::Execute_Dismantle(Path);
					break; // one per frame
				}
			}
			if (GPathQueue.Num() == 0)
			{
				GPathTicker.Reset();
				return false;
			}
			return true;
		}));
	}
}

void ARMBuildableProcedural::RefreshRiders(bool bForce) const
{
	UWorld* World = GetWorld();
	if (!DismantlesRiders() || !mMesh || !World || RMRiders::CVarDismantleRiders.GetValueOnGameThread() == 0)
	{
		mRiderCache.Reset();
		mPathCache.Reset();
		return;
	}
	const double Now = FPlatformTime::Seconds();
	if (bForce || mRiderCacheTime < 0.0 || Now - mRiderCacheTime > 1.0)
	{
		RMPerf::FScope Perf(TEXT("dismantle: finding riders (tracks, paths, markings)"), GetName());
		mRiderCacheTime = Now;
		mRiderCache.Reset();
		mPathCache.Reset();
		const FBox Box = GetComponentsBoundingBox().ExpandBy(FVector(200.f, 200.f, 500.f)); // every section of long pieces

		// On this piece = right above its surface (a short trace down hits this piece's mesh).
		auto IsOnThis = [this](const FVector& P)
		{
			FHitResult Hit;
			FCollisionQueryParams Params(SCENE_QUERY_STAT(RMRiders), true);
			// Every section's detailed mesh (long pieces are drawn in sections).
			for (int32 C = 0; C < GetBuiltChunkCount(); ++C)
			{
				UProceduralMeshComponent* M = GetChunkMesh(C, 0);
				if (M && M->LineTraceComponent(Hit, P + FVector(0.f, 0.f, 150.f), P - FVector(0.f, 0.f, 250.f), Params))
				{
					return true;
				}
			}
			return false;
		};
		// Most of the spline (at least 4 of 7 samples) must lie on this piece, so a path or track that
		// only touches it at one end stays with the road or intersection it really runs on.
		auto MostlyOnThis = [&IsOnThis](const USplineComponent* Spline)
		{
			const float Length = Spline->GetSplineLength();
			int32 On = 0;
			for (int32 K = 0; K <= 6; ++K)
			{
				if (IsOnThis(Spline->GetLocationAtDistanceAlongSpline(Length * K / 6.f, ESplineCoordinateSpace::World)))
				{
					++On;
				}
			}
			return On >= 4;
		};
		auto Consider = [&](AActor* Actor, const USplineComponent* Spline, TArray<TWeakObjectPtr<AActor>>& Into)
		{
			if (Actor && Spline && RMRiders::IsAlive(Actor) && Box.Intersect(Spline->Bounds.GetBox()) && MostlyOnThis(Spline))
			{
				Into.Add(Actor);
			}
		};
		for (TActorIterator<AFGBuildableRailroadTrack> It(World); It; ++It)
		{
			Consider(*It, It->GetSplineComponent(), mRiderCache);
		}
		for (TActorIterator<AFGVehiclePathSegment> It(World); It; ++It)
		{
			Consider(*It, It->GetSplineComponent(), RMRiders::CVarPathsAsChildren.GetValueOnGameThread() != 0 ? mRiderCache : mPathCache);
		}
		// Lane markings painted on this piece go with it.
		for (TActorIterator<ARMBuildableMarking> It(World); It; ++It)
		{
			ARMBuildableMarking* Marking = *It;
			if (Marking && RMRiders::IsAlive(Marking) && Marking != this && Box.IsInside(Marking->GetActorLocation()) && IsOnThis(Marking->GetActorLocation()))
			{
				mRiderCache.Add(Marking);
			}
		}
	}

}

void ARMBuildableProcedural::GetChildDismantleActors_Implementation(TArray<AActor*>& out_ChildDismantleActors) const
{
	Super::GetChildDismantleActors_Implementation(out_ChildDismantleActors);
	if (!DismantlesRiders())
	{
		return;
	}
	RefreshRiders(false);
	for (const TWeakObjectPtr<AActor>& Weak : mRiderCache)
	{
		AActor* Actor = Weak.Get();
		if (!Actor || !RMRiders::IsAlive(Actor) || out_ChildDismantleActors.Contains(Actor))
		{
			continue;
		}
		out_ChildDismantleActors.Add(Actor);
		// Their own attached pieces too (e.g. a track's switch control).
		if (Actor->Implements<UFGDismantleInterface>())
		{
			TArray<AActor*> Sub;
			IFGDismantleInterface::Execute_GetChildDismantleActors(Actor, Sub);
			for (AActor* S : Sub)
			{
				if (RMRiders::IsAlive(S))
				{
					out_ChildDismantleActors.AddUnique(S);
				}
			}
		}
	}
}

TSubclassOf<UFGFactoryCustomizationDescriptor_Swatch> ARMBuildableProcedural::sDefaultRoadSwatch;

void ARMBuildableProcedural::SetLook(uint8 Look)
{
	if (Look == mLook)
	{
		return;
	}
	mLook = Look;
	if (HasActorBegunPlay())
	{
		RebuildMesh();
		ForceNetUpdate(); // to clients now (issue #21)
	}
}

void ARMBuildableProcedural::SetPreviewLook(uint8 Look)
{
	if (Look == mPreviewLook)
	{
		return;
	}
	mPreviewLook = Look;
	if (HasActorBegunPlay())
	{
		RebuildMesh();
	}
}

UMaterialInterface* ARMBuildableProcedural::LookMaterial(const TArray<UMaterialInterface*>& Looks, UMaterialInterface* Default) const
{
	const uint8 Look = GetShownLook();
	return Look > 0 && Looks.IsValidIndex(Look - 1) && Looks[Look - 1] ? Looks[Look - 1] : Default;
}

void ARMBuildableProcedural::GetPaintColours(FLinearColor& OutPrimary, FLinearColor& OutSecondary) const
{
	const FResolvedFactoryCustomizationData Resolved(mCustomizationData, mColorSlot);
	OutPrimary = Resolved.PrimaryColor;
	OutSecondary = Resolved.SecondaryColor;
	AdjustColorsForLook(mCustomizationData, OutPrimary, OutSecondary);
}

void ARMBuildableProcedural::AdjustColorsForLook(const FFactoryCustomizationData& Data, FLinearColor& Primary, FLinearColor& Secondary) const
{
	// Every look uses the colours as painted; unpainted roads show the game's default swatch (FICSIT orange).
}

void ARMBuildableProcedural::FillEmptyMaterialSlots() const
{
	UMaterialInterface* Fallback = nullptr;
	TArray<UMeshComponent*> Meshes;
	GetComponents<UMeshComponent>(Meshes);
	for (UMeshComponent* M : Meshes)
	{
		for (int32 I = 0; M && I < M->GetNumMaterials() && !Fallback; ++I)
		{
			Fallback = M->GetMaterial(I);
		}
	}
	if (!Fallback)
	{
		Fallback = UMaterial::GetDefaultMaterial(MD_Surface);
	}
	int32 Filled = 0;
	for (UMeshComponent* M : Meshes)
	{
		for (int32 I = 0; M && I < M->GetNumMaterials(); ++I)
		{
			if (!M->GetMaterial(I))
			{
				M->SetMaterial(I, Fallback);
				++Filled;
			}
		}
	}
	if (Filled > 0)
	{
		UE_LOG(LogRoadMaker, Log, TEXT("%s: %d empty material slot(s) filled before the game's build effect"), *GetName(), Filled);
	}
}

TSoftClassPtr<UFGMaterialEffect_Build> ARMBuildableProcedural::GetBuildEffectTemplate_Implementation() const
{
	FillEmptyMaterialSlots();
	return Super::GetBuildEffectTemplate_Implementation();
}

TSoftClassPtr<UFGMaterialEffect_Build> ARMBuildableProcedural::GetDismantleEffectTemplate_Implementation() const
{
	// Issue #27: on a client the dismantle only arrives as this effect (Dismantle_Implementation runs on the server).
	// A piece cut off and dismantled at once (Smooth Joint, the intersection tools) was still in its build animation
	// there: the reveal mesh was destroyed at its end, or the queued / replicated mesh rebuilt, while the effect held
	// those meshes, and it crashed on them. Freeze the piece here too, before the effect takes its meshes.
	const_cast<ARMBuildableProcedural*>(this)->FreezeForDismantle();
	FillEmptyMaterialSlots();
	return Super::GetDismantleEffectTemplate_Implementation();
}
