#include "Buildables/RMBuildableMarking.h"
#include "Buildables/RMBuildableRoad.h"
#include "FGFactoryColoringTypes.h"
#include "ProceduralMeshComponent.h"
#include "Net/UnrealNetwork.h"
#include "Buildables/RMSwatchGroupRoads.h"
#include "RMRoadUtils.h"
#include "FGRecipe.h"
#include "Engine/World.h"
#include "Kismet/GameplayStatics.h"
#include "Math/RotationMatrix.h"
#include "RoadMakerModule.h"
#include "EngineUtils.h"
#include "FGDismantleInterface.h"
#include "Buildables/FGBuildableBlueprintDesigner.h"
#include "FGVehicle.h"
#include "FGIconLibrary.h"
#include "FGIconDatabaseSubsystem.h"
#include "Engine/Engine.h"
#include "Engine/Texture2D.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "UObject/UObjectIterator.h"
#include "UObject/StrongObjectPtr.h"
#include "Customization/RMLaneText.h"
#include "Engine/TextureRenderTarget2D.h"

ARMBuildableMarking::ARMBuildableMarking(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	// Close: cut into slices lying on the road; further: a flat copy; far: not drawn.
	mLODDistance = DrapedDistance;
	mFarMesh->SetCullDistance(MaxDrawDistance);
	mFarMesh->SetCastShadow(false);

	// Paintable on its own (the paint gun, with the roads' swatch group); it starts in the road's line colours.
	mAllowColoring = true;
	mSwatchGroup = URMSwatchGroup_Roads::StaticClass();

	// Seen by the build gun (aim to dismantle, paint) but never in the way of pioneers, vehicles or the camera.
	mMesh->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	mMesh->SetCollisionResponseToAllChannels(ECR_Block);
	mMesh->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);
	mMesh->SetCollisionResponseToChannel(ECC_Vehicle, ECR_Ignore);
	mMesh->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
	mMesh->SetCastShadow(false);
}

void ARMBuildableMarking::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ARMBuildableMarking, mVariant);
	DOREPLIFETIME(ARMBuildableMarking, mLaneWidth);
	DOREPLIFETIME(ARMBuildableMarking, mText);
	DOREPLIFETIME(ARMBuildableMarking, mDrapeStart);
	DOREPLIFETIME(ARMBuildableMarking, mDrapeStep);
	DOREPLIFETIME(ARMBuildableMarking, mDrapePos);
	DOREPLIFETIME(ARMBuildableMarking, mDrapeRight);
	DOREPLIFETIME(ARMBuildableMarking, mDrapeUp);
}

void ARMBuildableMarking::SetShape(uint8 Variant, float LaneWidth)
{
	mVariant = Variant;
	mLaneWidth = LaneWidth;
	if (HasActorBegunPlay())
	{
		RebuildMesh();
		ForceNetUpdate(); // to clients now (issue #21)
	}
}

namespace
{
	/** Height of the top of a Road Maker road's detailed mesh under a world point (the one nearest NearZ, within 1 m). */
	bool RoadTopZ(UWorld* World, const FVector& At, float& OutZ)
	{
		bool bFound = false;
		float Best = 100.f;
		for (TActorIterator<ARMBuildableRoad> It(World); It; ++It)
		{
			ARMBuildableRoad* Road = *It;
			if (Road->IsActorBeingDestroyed())
			{
				continue;
			}
			TArray<TPair<UProceduralMeshComponent*, int32>> Meshes;
			Road->GetMeshesByLevel(Meshes);
			for (const TPair<UProceduralMeshComponent*, int32>& M : Meshes)
			{
				UProceduralMeshComponent* Comp = M.Key;
				if (M.Value != 0 || !Comp || Comp->GetNumSections() == 0)
				{
					continue;
				}
				const FBox Box = Comp->Bounds.GetBox().ExpandBy(FVector(10.f, 10.f, 150.f));
				if (!Box.IsInsideXY(At) || At.Z < Box.Min.Z || At.Z > Box.Max.Z)
				{
					continue;
				}
				const FProcMeshSection* Top = Comp->GetProcMeshSection(0); // section 0: the asphalt top
				if (!Top)
				{
					continue;
				}
				const FTransform X = Comp->GetComponentTransform();
				const FVector L = X.InverseTransformPosition(At);
				const TArray<uint32>& I = Top->ProcIndexBuffer;
				for (int32 K = 0; K + 2 < I.Num(); K += 3)
				{
					const FVector A = FVector(Top->ProcVertexBuffer[I[K]].Position);
					const FVector B = FVector(Top->ProcVertexBuffer[I[K + 1]].Position);
					const FVector C = FVector(Top->ProcVertexBuffer[I[K + 2]].Position);
					const float Den = (B.Y - C.Y) * (A.X - C.X) + (C.X - B.X) * (A.Y - C.Y);
					if (FMath::Abs(Den) < 1e-3f)
					{
						continue;
					}
					const float L1 = ((B.Y - C.Y) * (L.X - C.X) + (C.X - B.X) * (L.Y - C.Y)) / Den;
					const float L2 = ((C.Y - A.Y) * (L.X - C.X) + (A.X - C.X) * (L.Y - C.Y)) / Den;
					const float L3 = 1.f - L1 - L2;
					if (L1 < -1e-3f || L2 < -1e-3f || L3 < -1e-3f)
					{
						continue;
					}
					const FVector OnTop = X.TransformPosition(FVector(L.X, L.Y, L1 * A.Z + L2 * B.Z + L3 * C.Z));
					const float D = FMath::Abs(OnTop.Z - At.Z);
					if (D < Best)
					{
						Best = D;
						OutZ = OnTop.Z;
						bFound = true;
					}
				}
			}
		}
		return bFound;
	}
}

void ARMBuildableMarking::BeginPlay()
{
	Super::BeginPlay();
	if (mDrapePos.Num() >= 2)
	{
		// A moment later (the road under it may begin play after it, or still be waiting for its mesh), then again.
		GetWorldTimerManager().SetTimer(mDrapeTimer, FTimerDelegate::CreateUObject(this, &ARMBuildableMarking::DrapeOnRoadMesh), 0.5f, false);
	}
}

void ARMBuildableMarking::DrapeOnRoadMesh()
{
	UWorld* World = GetWorld();
	if (!World || IsActorBeingDestroyed() || mDrapePos.Num() < 2)
	{
		return;
	}
	const FTransform T = GetActorTransform();
	int32 Found = 0;
	float Moved = 0.f;
	TArray<FVector> NewPos = mDrapePos;
	for (FVector& P : NewPos)
	{
		FVector W = T.TransformPosition(P);
		float Z;
		if (RoadTopZ(World, W, Z))
		{
			++Found;
			Moved = FMath::Max(Moved, FMath::Abs(Z - W.Z));
			W.Z = Z;
			P = T.InverseTransformPosition(W);
		}
	}
	// Points past the road's end or edge (the drape reaches a little beyond the marking) keep their height.
	if (Found > 0 && Found * 2 >= NewPos.Num())
	{
		if (Moved > 0.2f)
		{
			mDrapePos = NewPos;
			RebuildMesh();
			UE_LOG(LogRoadMaker, Verbose, TEXT("Marking %s laid on its road's mesh (moved up to %.1f cm)"), *GetName(), Moved);
		}
		// Once more a while later: a road built at the same time (Road Mode) may still have been in the mesh queue.
		if (++mDrapeTries < 2)
		{
			GetWorldTimerManager().SetTimer(mDrapeTimer, FTimerDelegate::CreateUObject(this, &ARMBuildableMarking::DrapeOnRoadMesh), 4.f, false);
		}
	}
	else if (++mDrapeTries < 6)
	{
		// The road's mesh is not there yet (being made, or the road not loaded yet): later.
		GetWorldTimerManager().SetTimer(mDrapeTimer, FTimerDelegate::CreateUObject(this, &ARMBuildableMarking::DrapeOnRoadMesh), 2.f, false);
	}
}

void ARMBuildableMarking::RebuildMesh()
{
	if (mDismantling)
	{
		return; // the dismantle effect holds the meshes as they are (issue #27)
	}
	mMesh->ClearAllMeshSections();
	ClearFarMesh();
	FRMMarkingDrape Drape;
	Drape.Start = mDrapeStart;
	Drape.Step = mDrapeStep;
	Drape.Pos = mDrapePos;
	Drape.Right = mDrapeRight;
	Drape.Up = mDrapeUp;
	// The cyberpunk look is the second entry (index look - 1); asphalt and concrete share the plain paint.
	UMaterialInterface* Material = GetPaintMaterial(GetShownLook(), mVariant);
	FRMMesh Paint;
	FRMMesh Flat; // far copy: flat, no slices
	if (mKind == ERMMarkingKind::Text)
	{
		BuildTextMeshFor(GetWorld(), mText, mLaneWidth, Paint, Drape.IsValid() ? &Drape : nullptr);
		BuildTextMeshFor(GetWorld(), mText, mLaneWidth, Flat, nullptr);
	}
	else
	{
		BuildMarkingMesh(mKind, mVariant, mLaneWidth, Paint, Drape.IsValid() ? &Drape : nullptr);
		BuildMarkingMesh(mKind, mVariant, mLaneWidth, Flat);
	}
	Paint.ApplyToSection(mMesh, 0, true);
	ApplyMaterial(0, Material);
	ApplyFarSection(Flat, 0, Material);
	ApplyMarkingColors(mCustomizationData);
	UpdateLODDistances();
}

void ARMBuildableMarking::ApplyCustomizationData_Implementation(const FFactoryCustomizationData& customizationData)
{
	Super::ApplyCustomizationData_Implementation(customizationData);
	ApplyMarkingColors(customizationData);
}

void ARMBuildableMarking::ApplyCustomizationData_Native(const FFactoryCustomizationData& customizationData)
{
	Super::ApplyCustomizationData_Native(customizationData);
	ApplyMarkingColors(customizationData);
}

void ARMBuildableMarking::ApplyMarkingColors(const FFactoryCustomizationData& Data)
{
	if (!mMesh)
	{
		return;
	}
	// Like the road's lines: asphalt and concrete paint in the primary colour (the middle lines' colour),
	// cyberpunk glows in the secondary colour (its lines' glow). A marking starts with a copy of its road's paint.
	for (UProceduralMeshComponent* M : { mMesh, mFarMesh })
	{
		ApplyMarkingColorsTo(M, Data);
	}
}

void ARMBuildableMarking::ApplyMarkingColorsTo(UPrimitiveComponent* M, const FFactoryCustomizationData& Data) const
{
	if (!M)
	{
		return;
	}
	const FResolvedFactoryCustomizationData Resolved(Data, mColorSlot);
	const FLinearColor P = Resolved.PrimaryColor;
	const FLinearColor S = Resolved.SecondaryColor;
	M->SetCustomPrimitiveDataVector4(ARMBuildableRoad::PrimaryColorIndex, FVector4(P.R, P.G, P.B, 1.0));
	M->SetCustomPrimitiveDataVector4(ARMBuildableRoad::SecondaryColorIndex, FVector4(S.R, S.G, S.B, 1.0));
}

void ARMBuildableMarking::SetDrape(const FRMMarkingDrape& Drape)
{
	mDrapeStart = Drape.Start;
	mDrapeStep = Drape.Step;
	mDrapePos = Drape.Pos;
	mDrapeRight = Drape.Right;
	mDrapeUp = Drape.Up;
	if (HasActorBegunPlay())
	{
		RebuildMesh();
		ForceNetUpdate(); // to clients now (issue #21)
	}
}

FVector FRMMarkingDrape::Map(float X, float Y, float Z, FVector* OutNormal) const
{
	// Between the two samples around X (straight on past the ends).
	const float T = (X - Start) / Step;
	const int32 I = FMath::Clamp(FMath::FloorToInt(T), 0, Pos.Num() - 2);
	const float A = T - I;
	const FVector P = FMath::Lerp(Pos[I], Pos[I + 1], A);
	const FVector R = FMath::Lerp(Right[I], Right[I + 1], FMath::Clamp(A, 0.f, 1.f)).GetSafeNormal();
	const FVector U = FMath::Lerp(Up[I], Up[I + 1], FMath::Clamp(A, 0.f, 1.f)).GetSafeNormal();
	if (OutNormal)
	{
		*OutNormal = U;
	}
	return P + R * Y + U * Z;
}

// ---------------------------------------------------------------------------------------------
// Shapes. Drawn in units (a lane-width-independent design) with X forward and Y right, then scaled
// so the marking is half the width given across and stretched 1.8 times along.
// ---------------------------------------------------------------------------------------------

namespace
{
	/** Collects the marking as convex polygons in cm (X along, Y across); they are cut and laid on the road after. */
	struct FShapeBuilder
	{
		TArray<TArray<FVector2D>>& Polys;
		float Scale;

		/** Digits are stretched along the road, like painted ones: seen from a driving car they would be squashed. */
		static constexpr float Stretch = 1.8f;
		FVector2D P(float X, float Y) const { return FVector2D(X * Scale * Stretch, Y * Scale); }

		/** A point in real proportions (no stretch: the arrow layout already has it). */
		FVector2D Real(float X, float Y) const { return FVector2D(X * Scale, Y * Scale); }

		void RectReal(float X0, float X1, float Y0, float Y1)
		{
			Polys.Add({ Real(X0, Y0), Real(X1, Y0), Real(X1, Y1), Real(X0, Y1) });
		}

		/** Rectangle from (X0, Y0) to (X1, Y1) in stretched units. */
		void Rect(float X0, float X1, float Y0, float Y1)
		{
			Polys.Add({ P(X0, Y0), P(X1, Y0), P(X1, Y1), P(X0, Y1) });
		}

		void Tri(const FVector2D& A, const FVector2D& B, const FVector2D& C)
		{
			Polys.Add({ A, B, C });
		}
	};

	/** The part of a convex polygon on one side of X = At (Keep +1: X >= At, -1: X <= At). */
	TArray<FVector2D> ClipX(const TArray<FVector2D>& In, float At, float Keep)
	{
		TArray<FVector2D> Out;
		for (int32 I = 0; I < In.Num(); ++I)
		{
			const FVector2D& A = In[I];
			const FVector2D& B = In[(I + 1) % In.Num()];
			const float DA = (A.X - At) * Keep;
			const float DB = (B.X - At) * Keep;
			if (DA >= 0.f)
			{
				Out.Add(A);
			}
			if ((DA >= 0.f) != (DB >= 0.f))
			{
				const float T = DA / (DA - DB);
				Out.Add(A + (B - A) * T);
			}
		}
		return Out;
	}

	/**
	 * Fan of a convex polygon, each corner placed by Place (position and normal). UVs are metres, or with IconHalf
	 * (half the icon's length along, half its width across) 0..1 over the icon: U to the right, V down from its top (forward).
	 */
	template <typename TPlace>
	void EmitPolygon(const TArray<FVector2D>& Poly, FRMMesh& Out, TPlace Place, const FVector2D* IconHalf = nullptr)
	{
		if (Poly.Num() < 3)
		{
			return;
		}
		TArray<int32> Ids;
		FVector Normal = FVector::UpVector;
		for (const FVector2D& V : Poly)
		{
			FVector N;
			const FVector Pos = Place(V, N);
			Normal = N;
			const FVector2D UV = IconHalf
				? FVector2D(0.5f + 0.5f * V.Y / IconHalf->Y, 0.5f - 0.5f * V.X / IconHalf->X)
				: FVector2D(V.X / 100.f, V.Y / 100.f);
			Ids.Add(Out.AddVertex(Pos, N, UV, FVector::ForwardVector));
		}
		for (int32 I = 1; I + 1 < Ids.Num(); ++I)
		{
			Out.AddTriangle(Ids[0], Ids[I], Ids[I + 1], Normal);
		}
	}

	// Arrows are laid out in real proportions (units across = units along, the stretch is already in the
	// numbers): every arrow fits the straight arrow's box, 1 wide and 3.96 long; only the turn-and-straight
	// and left-or-right arrows reach out a little to the side. Same layout as Tools/IconSource/arrow_layout.py.
	constexpr float ArrowTop = 1.98f, ArrowBottom = -1.98f;
	constexpr float ArrowShaft = 0.14f;      // shaft half width
	constexpr float ArrowHeadHalf = 0.5f;    // forward head half width
	constexpr float ArrowHeadLen = 1.53f;    // forward head length
	constexpr float ArrowSideLen = 0.5f;     // a side head's length (across)
	constexpr float ArrowSideBase = 1.3f;    // a side head's base (along)
	constexpr float ArrowBarThick = 0.4f;    // the bar from the shaft to a side head (along)
	constexpr float ArrowBranchBar = 0.16f;  // that bar's length on the branching arrows (across)

	void BuildArrow(FShapeBuilder& B, uint8 Variant)
	{
		auto Rect = [&B](float X0, float X1, float Y0, float Y1)
		{
			B.RectReal(X0, X1, FMath::Min(Y0, Y1), FMath::Max(Y0, Y1));
		};
		auto Forward = [&B](float Y)
		{
			B.Tri(B.Real(ArrowTop - ArrowHeadLen, Y - ArrowHeadHalf), B.Real(ArrowTop, Y), B.Real(ArrowTop - ArrowHeadLen, Y + ArrowHeadHalf));
		};
		// Side head pointing to Side (-1 left, +1 right), its base at BaseY, centred along at Xc.
		auto SideHead = [&B](float Side, float Xc, float BaseY)
		{
			B.Tri(B.Real(Xc - ArrowSideBase * 0.5f, BaseY), B.Real(Xc + ArrowSideBase * 0.5f, BaseY), B.Real(Xc, BaseY + Side * ArrowSideLen));
		};

		switch (Variant)
		{
		case 0: // straight
			Rect(ArrowBottom, ArrowTop - ArrowHeadLen, -ArrowShaft, ArrowShaft);
			Forward(0.f);
			break;
		case 1: // left: the shaft runs up the far side of the box and turns at the top
		case 2: // right
		{
			const float S = Variant == 1 ? -1.f : 1.f;
			const float Xc = ArrowTop - ArrowSideBase * 0.5f;
			const float ShaftY = -S * (ArrowHeadHalf - ArrowShaft);
			const float BaseY = S * (ArrowHeadHalf - ArrowSideLen);
			Rect(ArrowBottom, Xc + ArrowBarThick * 0.5f, ShaftY - ArrowShaft, ShaftY + ArrowShaft);
			Rect(Xc - ArrowBarThick * 0.5f, Xc + ArrowBarThick * 0.5f, ShaftY + S * ArrowShaft, BaseY);
			SideHead(S, Xc, BaseY);
			break;
		}
		case 3: // straight or left: the branch leaves the shaft just below the head
		case 4: // straight or right
		{
			const float S = Variant == 3 ? -1.f : 1.f;
			const float Tip = ArrowShaft + ArrowBranchBar + ArrowSideLen;
			const float Shift = -S * (Tip - ArrowHeadHalf) * 0.5f;
			Rect(ArrowBottom, ArrowTop - ArrowHeadLen, Shift - ArrowShaft, Shift + ArrowShaft);
			Forward(Shift);
			const float Xc = ArrowTop - ArrowHeadLen - 0.15f - ArrowSideBase * 0.5f;
			const float BaseY = Shift + S * (ArrowShaft + ArrowBranchBar);
			Rect(Xc - ArrowBarThick * 0.5f, Xc + ArrowBarThick * 0.5f, Shift + S * ArrowShaft, BaseY);
			SideHead(S, Xc, BaseY);
			break;
		}
		default: // left or right
		{
			const float Xc = ArrowTop - ArrowSideBase * 0.5f;
			Rect(ArrowBottom, Xc + ArrowBarThick * 0.5f, -ArrowShaft, ArrowShaft);
			for (const float S : { -1.f, 1.f })
			{
				const float BaseY = S * (ArrowShaft + ArrowBranchBar);
				Rect(Xc - ArrowBarThick * 0.5f, Xc + ArrowBarThick * 0.5f, S * ArrowShaft, BaseY);
				SideHead(S, Xc, BaseY);
			}
			break;
		}
		}
	}

	void BuildDigit(FShapeBuilder& B, uint8 Digit)
	{
		// Seven segments in a box 1 wide and 1.8 tall (X is up: the top of the digit points forward).
		const float T = 0.24f;       // stroke
		const float L = -0.9f, H = 0.9f; // bottom / top (X)
		const float Lo = -0.5f, Hi = 0.5f; // left / right (Y)
		const float Mid = 0.f;
		auto Top = [&]() { B.Rect(H - T, H, Lo, Hi); };
		auto Bottom = [&]() { B.Rect(L, L + T, Lo, Hi); };
		auto Middle = [&]() { B.Rect(Mid - T * 0.5f, Mid + T * 0.5f, Lo, Hi); };
		// Verticals run between the horizontals, so no two pieces overlap.
		auto UpperRight = [&]() { B.Rect(Mid + T * 0.5f, H - T, Hi - T, Hi); };
		auto LowerRight = [&]() { B.Rect(L + T, Mid - T * 0.5f, Hi - T, Hi); };
		auto UpperLeft = [&]() { B.Rect(Mid + T * 0.5f, H - T, Lo, Lo + T); };
		auto LowerLeft = [&]() { B.Rect(L + T, Mid - T * 0.5f, Lo, Lo + T); };

		switch (Digit)
		{
		case 0: Top(); Bottom(); UpperRight(); LowerRight(); UpperLeft(); LowerLeft(); break;
		case 1:
			B.Rect(L, H, -T * 0.5f, T * 0.5f);              // the bar
			B.Rect(H - T, H, -T * 0.5f - 0.25f, -T * 0.5f); // flag at the top
			B.Rect(L, L + T, -0.3f, -T * 0.5f);             // foot, left half
			B.Rect(L, L + T, T * 0.5f, 0.3f);               // foot, right half
			break;
		case 2: Top(); Middle(); Bottom(); UpperRight(); LowerLeft(); break;
		case 3: Top(); Middle(); Bottom(); UpperRight(); LowerRight(); break;
		case 4: Middle(); UpperLeft(); UpperRight(); LowerRight(); B.Rect(H - T, H, Lo, Lo + T); B.Rect(H - T, H, Hi - T, Hi); break;
		case 5: Top(); Middle(); Bottom(); UpperLeft(); LowerRight(); break;
		case 6: Top(); Middle(); Bottom(); UpperLeft(); LowerLeft(); LowerRight(); break;
		case 7: Top(); UpperRight(); LowerRight(); break;
		case 8: Top(); Middle(); Bottom(); UpperLeft(); UpperRight(); LowerLeft(); LowerRight(); break;
		default: Top(); Middle(); Bottom(); UpperLeft(); UpperRight(); LowerRight(); break; // 9
		}
	}
}

namespace
{
	// A vehicle icon: a square texture drawn IconWidth of the width given across, stretched IconStretch times along
	// (like the digits: seen from a driving car a square would look squashed).
	constexpr float IconWidth = 0.6f;
	constexpr float IconStretch = 2.4f; // 1.6 x 1.5 (tested 2026-11-13: longer reads better)

	FVector2D IconHalfSize(float LaneWidth)
	{
		const float HalfAcross = LaneWidth * IconWidth * 0.5f;
		return FVector2D(HalfAcross * IconStretch, HalfAcross);
	}
}

float ARMBuildableMarking::HalfLength(ERMMarkingKind Kind, float LaneWidth)
{
	const float Scale = LaneWidth * 0.5f;
	if (Kind == ERMMarkingKind::Vehicle)
	{
		return IconHalfSize(LaneWidth).X;
	}
	if (Kind == ERMMarkingKind::Text)
	{
		return TextLength(1, LaneWidth) * 0.5f; // one character (the real length needs the text)
	}
	return Kind == ERMMarkingKind::Arrow ? ArrowTop * Scale : 0.9f * FShapeBuilder::Stretch * Scale;
}

void ARMBuildableMarking::BuildMarkingMesh(ERMMarkingKind Kind, uint8 Variant, float LaneWidth, FRMMesh& Out, const FRMMarkingDrape* Drape)
{
	if (Kind == ERMMarkingKind::Text)
	{
		return; // its mesh needs its text: BuildTextMeshFor (and it is not drawn on the map)
	}
	Variant = static_cast<uint8>(FMath::Clamp<int32>(Variant, 0, VariantCount(Kind) - 1));
	// One size for every shape, so the turn arrows match the straight one: its head is half the width given.
	TArray<TArray<FVector2D>> Polys;
	FShapeBuilder B{ Polys, LaneWidth * 0.5f };
	const FVector2D IconHalf = IconHalfSize(LaneWidth);
	const FVector2D* UVIcon = nullptr;
	if (Kind == ERMMarkingKind::Arrow)
	{
		BuildArrow(B, Variant);
	}
	else if (Kind == ERMMarkingKind::Digit)
	{
		BuildDigit(B, Variant);
	}
	else
	{
		// One quad; the material cuts the icon out of it.
		Polys.Add({ FVector2D(-IconHalf.X, -IconHalf.Y), FVector2D(IconHalf.X, -IconHalf.Y), FVector2D(IconHalf.X, IconHalf.Y), FVector2D(-IconHalf.X, IconHalf.Y) });
		UVIcon = &IconHalf;
	}

	if (!Drape || !Drape->IsValid())
	{
		for (const TArray<FVector2D>& Poly : Polys)
		{
			EmitPolygon(Poly, Out, [](const FVector2D& V, FVector& N) { N = FVector::UpVector; return FVector(V.X, V.Y, Lift); }, UVIcon);
		}
		return;
	}
	// Cut every piece at the samples, so each slice lies on the road between two of them.
	auto Place = [Drape](const FVector2D& V, FVector& N) { return Drape->Map(V.X, V.Y, Lift, &N); };
	for (const TArray<FVector2D>& Poly : Polys)
	{
		float MinX = TNumericLimits<float>::Max(), MaxX = -TNumericLimits<float>::Max();
		for (const FVector2D& V : Poly)
		{
			MinX = FMath::Min(MinX, V.X);
			MaxX = FMath::Max(MaxX, V.X);
		}
		const int32 K0 = FMath::FloorToInt((MinX - Drape->Start) / Drape->Step);
		const int32 K1 = FMath::CeilToInt((MaxX - Drape->Start) / Drape->Step);
		for (int32 K = K0; K < K1; ++K)
		{
			const float X0 = Drape->Start + K * Drape->Step;
			const float X1 = X0 + Drape->Step;
			EmitPolygon(ClipX(ClipX(Poly, X0, 1.f), X1, -1.f), Out, Place, UVIcon);
		}
	}
}

// ---------------------------------------------------------------------------------------------
// Finding the road and the lane, and painting a marking
// ---------------------------------------------------------------------------------------------

ARMBuildableRoad* ARMBuildableMarking::FindRoadAt(UWorld* World, const FVector& Location)
{
	TArray<ARMBuildableRoad*> Roads;
	RMRoadUtils::GatherNearby(World, Location, 150.f, Roads);
	ARMBuildableRoad* Best = nullptr;
	float BestDist = TNumericLimits<float>::Max();
	for (ARMBuildableRoad* Road : Roads)
	{
		if (!Road || Road->GetIsDismantled() || Road->IsActorBeingDestroyed())
		{
			continue;
		}
		TArray<FRMFrame> Frames;
		Road->GetWorldFrames(Frames, 50.f);
		for (const FRMFrame& F : Frames)
		{
			const FVector Rel = Location - F.Pos;
			// Within the road's width.
			if (FMath::Abs(FVector::DotProduct(Rel, F.Right)) > Road->GetRoadWidth() * 0.5f + 20.f)
			{
				continue;
			}
			const float D = Rel.SizeSquared();
			if (D < BestDist)
			{
				BestDist = D;
				Best = Road;
			}
		}
	}
	return Best;
}

namespace
{
	/** Where on the road: the frame index along it, the lane centre across, which way it faces. */
	struct FMarkingSpot
	{
		float Dist = 0.f;
		float Offset = 0.f;
		float DirSign = 1.f;
		float LaneWidth = 200.f;
		FTransform Transform;
	};

	bool FindMarkingSpot(const ARMBuildableRoad* Road, const TArray<FRMFrame>& Frames, const FVector& Aim, const FVector& LookDir, FMarkingSpot& Out)
	{
		if (!Road || Frames.Num() < 2)
		{
			return false;
		}
		// The spot along the road: the frame nearest the aim; the lane: the centre nearest across.
		const FRMFrame* Near = &Frames[0];
		float Best = TNumericLimits<float>::Max();
		for (const FRMFrame& F : Frames)
		{
			const float D = FVector::DistSquared(F.Pos, Aim);
			if (D < Best)
			{
				Best = D;
				Near = &F;
			}
		}
		TArray<float> Offsets;
		Road->GetLaneCentres(Offsets, Out.LaneWidth);
		const float U = FVector::DotProduct(Aim - Near->Pos, Near->Right);
		float BestOff = TNumericLimits<float>::Max();
		for (float O : Offsets)
		{
			if (FMath::Abs(O - U) < BestOff)
			{
				BestOff = FMath::Abs(O - U);
				Out.Offset = O;
			}
		}
		Out.Dist = Near->Dist;
		Out.DirSign = FVector::DotProduct(LookDir, Near->Fwd) >= 0.f ? 1.f : -1.f;
		Out.Transform = FTransform(FRotationMatrix::MakeFromXZ(Near->Fwd * Out.DirSign, Near->Up).ToQuat(), Near->Pos + Near->Right * Out.Offset);
		return true;
	}

	/** The road's frame at a distance along it, straight on past its ends. */
	FRMFrame MarkingFrameAtDist(const TArray<FRMFrame>& Frames, float Dist)
	{
		if (Dist <= 0.f)
		{
			FRMFrame F = Frames[0];
			F.Pos += F.Fwd * Dist;
			return F;
		}
		if (Dist >= Frames.Last().Dist)
		{
			FRMFrame F = Frames.Last();
			F.Pos += F.Fwd * (Dist - F.Dist);
			return F;
		}
		for (int32 I = 1; I < Frames.Num(); ++I)
		{
			if (Frames[I].Dist >= Dist)
			{
				const FRMFrame& A = Frames[I - 1];
				const FRMFrame& B = Frames[I];
				const float T = FMath::Clamp((Dist - A.Dist) / FMath::Max(B.Dist - A.Dist, KINDA_SMALL_NUMBER), 0.f, 1.f);
				FRMFrame F = A;
				F.Pos = FMath::Lerp(A.Pos, B.Pos, T);
				F.Fwd = FMath::Lerp(A.Fwd, B.Fwd, T).GetSafeNormal();
				F.Right = FMath::Lerp(A.Right, B.Right, T).GetSafeNormal();
				F.Up = FMath::Lerp(A.Up, B.Up, T).GetSafeNormal();
				F.Dist = Dist;
				return F;
			}
		}
		return Frames.Last();
	}
}

bool ARMBuildableMarking::FindPlacement(const ARMBuildableRoad* Road, const FVector& Aim, const FVector& LookDir, FTransform& OutTransform, float& OutLaneWidth)
{
	TArray<FRMFrame> Frames;
	if (Road)
	{
		Road->GetWorldFrames(Frames, 25.f);
	}
	FMarkingSpot Spot;
	if (!FindMarkingSpot(Road, Frames, Aim, LookDir, Spot))
	{
		return false;
	}
	OutTransform = Spot.Transform;
	OutLaneWidth = FMath::Min(Spot.LaneWidth, MaxLaneWidth);
	return true;
}

bool ARMBuildableMarking::PlanOn(const ARMBuildableRoad* Road, const FVector& Aim, const FVector& LookDir, ERMMarkingKind Kind, float SizeMultiplier,
	FTransform& OutTransform, float& OutWidth, FRMMarkingDrape& OutDrape)
{
	float LaneWidth = 200.f;
	FTransform T;
	FRMMarkingDrape Probe;
	if (!PlanRange(Road, Aim, LookDir, 0.f, 0.f, T, LaneWidth, Probe))
	{
		return false;
	}
	OutWidth = FMath::Min(LaneWidth, MaxLaneWidth) * SizeMultiplier;
	// The road surface along the lane, every 50 cm over the marking's length (plus a little), in its local space.
	const float Half = HalfLength(Kind, OutWidth) + 25.f;
	return PlanRange(Road, Aim, LookDir, -Half, Half, OutTransform, LaneWidth, OutDrape);
}

bool ARMBuildableMarking::PlanRange(const ARMBuildableRoad* Road, const FVector& Aim, const FVector& LookDir, float FromX, float ToX,
	FTransform& OutTransform, float& OutLaneWidth, FRMMarkingDrape& OutDrape)
{
	TArray<FRMFrame> Frames;
	if (Road)
	{
		Road->GetWorldFrames(Frames, 25.f);
	}
	FMarkingSpot Spot;
	if (!FindMarkingSpot(Road, Frames, Aim, LookDir, Spot))
	{
		return false;
	}
	OutTransform = Spot.Transform;
	OutLaneWidth = Spot.LaneWidth;
	// The road surface along the lane, about every 50 cm from FromX to ToX, in the marking's local space.
	const float Span = FMath::Max(ToX - FromX, 1.f);
	const int32 Count = FMath::Max(2, FMath::CeilToInt(Span / 50.f) + 1);
	OutDrape = FRMMarkingDrape();
	OutDrape.Step = Span / (Count - 1);
	OutDrape.Start = FromX;
	for (int32 K = 0; K < Count; ++K)
	{
		const float X = OutDrape.Start + K * OutDrape.Step;
		const FRMFrame F = MarkingFrameAtDist(Frames, Spot.Dist + Spot.DirSign * X);
		OutDrape.Pos.Add(OutTransform.InverseTransformPosition(F.Pos + F.Right * Spot.Offset));
		OutDrape.Right.Add(OutTransform.InverseTransformVectorNoScale(F.Right * Spot.DirSign));
		OutDrape.Up.Add(OutTransform.InverseTransformVectorNoScale(F.Up));
	}
	return true;
}

namespace
{
	// Lane Text tiles (1.5.0): as long as a lane number (its box 1.8 tall, stretched 1.8 along), a little wider than one
	// (a glyph cell has margins), with a gap between characters. In units of half the drawn width, like the digits.
	constexpr float TextTileAlong = 1.8f * 1.8f;
	constexpr float TextTileAcross = 1.2f;
	constexpr float TextGap = 0.25f; // halved after the first look (2026-11-22)
}

float ARMBuildableMarking::TextLength(int32 NumChars, float LaneWidth)
{
	const float Scale = FMath::Min(LaneWidth, MaxLaneWidth) * 0.5f;
	return NumChars <= 0 ? 0.f : (NumChars * TextTileAlong + (NumChars - 1) * TextGap) * Scale;
}

void ARMBuildableMarking::BuildTextMesh(int32 NumChars, TFunctionRef<FBox2D(int32)> CellUV, float LaneWidth, FRMMesh& Out, const FRMMarkingDrape* Drape)
{
	const float Scale = FMath::Min(LaneWidth, MaxLaneWidth) * 0.5f;
	const float Len = TextTileAlong * Scale;
	const float HalfAcross = TextTileAcross * Scale * 0.5f;
	const float Shift = -TextLength(NumChars, LaneWidth) * 0.5f; // centred on the aimed spot
	for (int32 I = 0; I < NumChars; ++I)
	{
		// The first character farthest: character I is (NumChars - 1 - I) tiles from the near end.
		const float X0 = Shift + (NumChars - 1 - I) * (TextTileAlong + TextGap) * Scale;
		const float X1 = X0 + Len;
		const FBox2D Cell = CellUV(I);
		// Its top (v min) away from the viewer (X1), its left (u min) on the viewer's left (-Y).
		auto UVOf = [&](const FVector2D& V)
		{
			return FVector2D(FMath::Lerp(Cell.Min.X, Cell.Max.X, (V.Y + HalfAcross) / (2.f * HalfAcross)),
				FMath::Lerp(Cell.Min.Y, Cell.Max.Y, (X1 - V.X) / Len));
		};
		const TArray<FVector2D> Quad = { FVector2D(X0, -HalfAcross), FVector2D(X1, -HalfAcross), FVector2D(X1, HalfAcross), FVector2D(X0, HalfAcross) };
		auto Emit = [&](const TArray<FVector2D>& Poly)
		{
			if (Poly.Num() < 3)
			{
				return;
			}
			TArray<int32> Ids;
			FVector Normal = FVector::UpVector;
			for (const FVector2D& V : Poly)
			{
				FVector N = FVector::UpVector;
				const FVector Pos = Drape && Drape->IsValid() ? Drape->Map(V.X, V.Y, Lift, &N) : FVector(V.X, V.Y, Lift);
				Normal = N;
				Ids.Add(Out.AddVertex(Pos, N, UVOf(V), FVector::ForwardVector));
			}
			for (int32 K = 1; K + 1 < Ids.Num(); ++K)
			{
				Out.AddTriangle(Ids[0], Ids[K], Ids[K + 1], Normal);
			}
		};
		if (!Drape || !Drape->IsValid())
		{
			Emit(Quad);
			continue;
		}
		// Cut at the drape's samples so each slice lies on the road between two of them.
		const int32 K0 = FMath::FloorToInt((X0 - Drape->Start) / Drape->Step);
		const int32 K1 = FMath::CeilToInt((X1 - Drape->Start) / Drape->Step);
		for (int32 K = K0; K < K1; ++K)
		{
			const float A = Drape->Start + K * Drape->Step;
			Emit(ClipX(ClipX(Quad, A, 1.f), A + Drape->Step, -1.f));
		}
	}
}

bool ARMBuildableMarking::PlanText(const ARMBuildableRoad* Road, const FVector& Aim, const FVector& LookDir, int32 NumChars,
	FTransform& OutTransform, float& OutWidth, FRMMarkingDrape& OutDrape)
{
	float LaneWidth = 200.f;
	FTransform T;
	FRMMarkingDrape Probe;
	if (NumChars <= 0 || !PlanRange(Road, Aim, LookDir, 0.f, 0.f, T, LaneWidth, Probe))
	{
		return false;
	}
	OutWidth = FMath::Min(LaneWidth, MaxLaneWidth);
	const float Half = TextLength(NumChars, OutWidth) * 0.5f + 25.f;
	return PlanRange(Road, Aim, LookDir, -Half, Half, OutTransform, LaneWidth, OutDrape);
}

void ARMBuildableMarking::BuildTextMeshFor(UWorld* World, const FString& Text, float LaneWidth, FRMMesh& Out, const FRMMarkingDrape* Drape)
{
	// A dedicated server draws nothing (no font rendering): the tiles still give it the marking's shape.
	if (World && !IsRunningDedicatedServer())
	{
		RMLaneText::EnsureGlyphs(World, Text);
	}
	BuildTextMesh(Text.Len(), [&Text](int32 I) { return RMLaneText::CellUV(Text[I]); }, LaneWidth, Out, Drape);
}

UMaterialInterface* ARMBuildableMarking::GetPaintMaterial(uint8 Look, uint8 Variant) const
{
	UMaterialInterface* Base = Look > 0 && mLookTopMaterials.IsValidIndex(Look - 1) && mLookTopMaterials[Look - 1] ? mLookTopMaterials[Look - 1] : mMarkingMaterial;
	if (mKind == ERMMarkingKind::Text && Base)
	{
		// The icon paint with the shared glyph texture: one instance per paint material for the session.
		static TMap<TWeakObjectPtr<UMaterialInterface>, TStrongObjectPtr<UMaterialInstanceDynamic>> TextInstances;
		UWorld* World = GetWorld();
		if (!World)
		{
			for (const FWorldContext& Context : GEngine ? GEngine->GetWorldContexts() : TIndirectArray<FWorldContext>())
			{
				if (Context.WorldType == EWorldType::Game && Context.World())
				{
					World = Context.World();
				}
			}
		}
		UTextureRenderTarget2D* Glyphs = IsRunningDedicatedServer() ? nullptr : RMLaneText::GetGlyphTexture(World);
		if (!Glyphs)
		{
			return Base;
		}
		if (const TStrongObjectPtr<UMaterialInstanceDynamic>* Found = TextInstances.Find(Base))
		{
			if (Found->IsValid())
			{
				Found->Get()->SetTextureParameterValue(TEXT("Icon"), Glyphs); // the texture may have been made again
				return Found->Get();
			}
		}
		UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(Base, GetTransientPackage());
		MID->SetTextureParameterValue(TEXT("Icon"), Glyphs);
		TextInstances.Add(Base, TStrongObjectPtr<UMaterialInstanceDynamic>(MID));
		return MID;
	}
	if (mKind != ERMMarkingKind::Vehicle || !Base)
	{
		return Base;
	}
	// One instance per paint material and vehicle, kept for the session (the colours come from the mesh's custom data).
	static TMap<TPair<TWeakObjectPtr<UMaterialInterface>, int32>, TStrongObjectPtr<UMaterialInstanceDynamic>> Instances;
	const TPair<TWeakObjectPtr<UMaterialInterface>, int32> Key(Base, Variant);
	if (const TStrongObjectPtr<UMaterialInstanceDynamic>* Found = Instances.Find(Key))
	{
		if (Found->IsValid())
		{
			return Found->Get();
		}
	}
	UTexture2D* Icon = VehicleIcon(Variant);
	UMaterialInstanceDynamic* MID = Icon ? UMaterialInstanceDynamic::Create(Base, GetTransientPackage()) : nullptr;
	if (!MID)
	{
		return Base; // no icon (yet): the plain square
	}
	MID->SetTextureParameterValue(TEXT("Icon"), Icon);
	Instances.Add(Key, TStrongObjectPtr<UMaterialInstanceDynamic>(MID));
	return MID;
}

const TCHAR* ARMBuildableMarking::VehicleName(int32 Variant)
{
	static const TCHAR* Names[] = { TEXT("Tractor"), TEXT("Truck"), TEXT("Explorer"), TEXT("Factory Cart"), TEXT("Cyberwagon") };
	return Names[FMath::Clamp(Variant, 0, 4)];
}

namespace
{
	/** The game world (the icon database lives there). */
	UWorld* MarkingGameWorld()
	{
		for (const FWorldContext& Context : GEngine ? GEngine->GetWorldContexts() : TIndirectArray<FWorldContext>())
		{
			if (Context.WorldType == EWorldType::Game && Context.World())
			{
				return Context.World();
			}
		}
		return nullptr;
	}

	/**
	 * The vehicle's sign icon ("Tractor Icon", "Factory Cart™ Icon"...: the monochrome icons the signs and map stamps
	 * offer), the largest one with that name. Sharper than the map icons (64 px).
	 */
	UTexture2D* SignIconFor(UWorld* World, const FString& Name, bool& bOutDatabaseFound)
	{
		AFGIconDatabaseSubsystem* Db = World ? AFGIconDatabaseSubsystem::Get(World) : nullptr;
		bOutDatabaseFound = Db != nullptr && Db->GetAllIconData().Num() > 0;
		if (!bOutDatabaseFound)
		{
			return nullptr;
		}
		TArray<FIconData> Icons;
		Db->GetAllIconDataForType(EIconType::ESIT_Monochrome, true, Icons);
		static bool bListed = false;
		if (!bListed)
		{
			bListed = true;
			TArray<FString> Names;
			for (const FIconData& D : Icons)
			{
				const FString N = D.IconName.ToString();
				for (const TCHAR* Word : { TEXT("tractor"), TEXT("truck"), TEXT("explorer"), TEXT("cart"), TEXT("cyber"), TEXT("wagon") })
				{
					if (N.Contains(Word))
					{
						Names.Add(N);
						break;
					}
				}
			}
			UE_LOG(LogRoadMaker, Verbose, TEXT("Vehicle markings: sign icons with vehicle names: %s"), *FString::Join(Names, TEXT(", ")));
		}
		UTexture2D* Best = nullptr;
		for (const FIconData& D : Icons)
		{
			FString IconName = D.IconName.ToString().Replace(TEXT("\u2122"), TEXT("")).Replace(TEXT("(TM)"), TEXT("")).TrimStartAndEnd();
			IconName.RemoveFromEnd(TEXT(" Icon"), ESearchCase::IgnoreCase);
			if (!IconName.TrimStartAndEnd().Equals(Name, ESearchCase::IgnoreCase))
			{
				continue;
			}
			UTexture2D* T = Cast<UTexture2D>(D.Texture.LoadSynchronous());
			if (T && (!Best || T->GetSizeX() > Best->GetSizeX()))
			{
				Best = T;
			}
		}
		return Best;
	}
}

UTexture2D* ARMBuildableMarking::VehicleIcon(int32 Variant)
{
	Variant = FMath::Clamp(Variant, 0, 4);
	// The game's vehicle classes (the golden Factory Cart has the same icon as the plain one). Their map icon is set on
	// the class default object. If a path moves in an update, the vehicle classes the game has loaded are searched by name.
	struct FVehicleClass
	{
		const TCHAR* Path;
		const TCHAR* ClassName;
	};
	static const FVehicleClass Classes[] = {
		{ TEXT("/Game/FactoryGame/Buildable/Vehicle/Tractor/BP_Tractor.BP_Tractor_C"), TEXT("BP_Tractor_C") },
		{ TEXT("/Game/FactoryGame/Buildable/Vehicle/Truck/BP_Truck.BP_Truck_C"), TEXT("BP_Truck_C") },
		{ TEXT("/Game/FactoryGame/Buildable/Vehicle/Explorer/BP_Explorer.BP_Explorer_C"), TEXT("BP_Explorer_C") },
		{ TEXT("/Game/FactoryGame/Buildable/Vehicle/Golfcart/BP_Golfcart.BP_Golfcart_C"), TEXT("BP_Golfcart_C") },
		{ TEXT("/Game/FactoryGame/Buildable/Vehicle/Cyberwagon/Testa_BP_WB.Testa_BP_WB_C"), TEXT("Testa_BP_WB_C") },
	};
	static TStrongObjectPtr<UTexture2D> Icons[5];
	static bool bTried[5] = {};
	if (bTried[Variant])
	{
		return Icons[Variant].Get();
	}

	// First choice: the sign icon of that vehicle (the icon database exists once a game is loaded; until then, nothing is kept).
	bool bDatabase = false;
	UTexture2D* Icon = SignIconFor(MarkingGameWorld(), VehicleName(Variant), bDatabase);
	if (!bDatabase)
	{
		return nullptr;
	}
	bTried[Variant] = true;
	const TCHAR* From = TEXT("sign icons");
	UClass* Class = nullptr;
	if (!Icon)
	{
		// Then the map icon on the vehicle class.
		Class = LoadObject<UClass>(nullptr, Classes[Variant].Path, nullptr, LOAD_NoWarn | LOAD_Quiet);
		if (!Class || !Class->IsChildOf(AFGVehicle::StaticClass()))
		{
			Class = nullptr;
			for (TObjectIterator<UClass> It; It; ++It)
			{
				if (It->IsChildOf(AFGVehicle::StaticClass()) && It->GetName() == Classes[Variant].ClassName)
				{
					Class = *It;
					break;
				}
			}
		}
		const AFGVehicle* Vehicle = Class ? Class->GetDefaultObject<AFGVehicle>() : nullptr;
		Icon = Vehicle ? Vehicle->mActorRepresentationTexture.Get() : nullptr;
		From = Class ? Classes[Variant].Path : TEXT("-");
	}
	if (Icon)
	{
		Icons[Variant].Reset(Icon);
		UE_LOG(LogRoadMaker, Verbose, TEXT("Vehicle marking %s: icon %s (%dx%d) from %s"), VehicleName(Variant), *Icon->GetPathName(),
			Icon->GetSizeX(), Icon->GetSizeY(), From);
	}
	else
	{
		UE_LOG(LogRoadMaker, Warning, TEXT("Vehicle marking %s: no icon (no sign icon of that name; class %s %s)"), VehicleName(Variant), Classes[Variant].Path,
			Class ? TEXT("found, no texture") : TEXT("not found"));
	}
	return Icon;
}

ARMBuildableMarking* ARMBuildableMarking::SpawnOn(TSubclassOf<ARMBuildableMarking> Class, TSubclassOf<UFGRecipe> Recipe, ARMBuildableRoad* Road,
	uint8 Variant, float SizeMultiplier, const FVector& Aim, const FVector& LookDir, const FFactoryCustomizationData* Paint, int32 Look,
	const FString& Text)
{
	UWorld* World = Road ? Road->GetWorld() : nullptr;
	const ARMBuildableMarking* Default = Class ? Class->GetDefaultObject<ARMBuildableMarking>() : nullptr;
	FTransform T;
	float Width = 200.f;
	FRMMarkingDrape Drape;
	const bool bText = Default && Default->mKind == ERMMarkingKind::Text;
	const FString CleanText = bText ? RMLaneText::Sanitize(Text) : FString();
	if (!World || !Default || (bText ? CleanText.IsEmpty() || !PlanText(Road, Aim, LookDir, CleanText.Len(), T, Width, Drape)
		: !PlanOn(Road, Aim, LookDir, Default->mKind, SizeMultiplier, T, Width, Drape)))
	{
		return nullptr;
	}
	ARMBuildableMarking* New = World->SpawnActorDeferred<ARMBuildableMarking>(Class, T, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (!New)
	{
		return nullptr;
	}
	const uint8 Count = static_cast<uint8>(VariantCount(New->mKind));
	New->SetBuiltWithRecipe(Recipe);
	New->mText = CleanText;
	New->SetShape(Variant % Count, Width);
	New->SetDrape(Drape);
	// Painted like the road (its look and paint), unless it keeps its own (a moved marking).
	New->SetLook(Look >= 0 ? static_cast<uint8>(Look) : Road->GetLook());
	New->SetCustomizationData_Native(Paint ? *Paint : Road->GetCustomizationData_Native());
	// Painted on a road inside a blueprint designer: part of that design (set before begin play, which tells the
	// designer; without it the blueprint left the markings out).
	JoinDesignerBefore(New, Road);
	UGameplayStatics::FinishSpawningActor(New, T);
	JoinDesignerAfter(New);
	UE_LOG(LogRoadMaker, Verbose, TEXT("Marking %s painted on %s (designer: %s)"), *New->GetName(), *Road->GetName(),
		Road->GetBlueprintDesigner() ? *Road->GetBlueprintDesigner()->GetName() : TEXT("none"));
	return New;
}

int32 ARMBuildableMarking::MoveMarkings(ARMBuildableRoad* From, ARMBuildableRoad* To)
{
	UWorld* World = From ? From->GetWorld() : nullptr;
	UProceduralMeshComponent* FromMesh = From ? From->GetProceduralMesh() : nullptr;
	if (!World || !To || !FromMesh || !From->HasAuthority())
	{
		return 0;
	}
	TArray<FRMFrame> OldFrames, NewFrames;
	From->GetWorldFrames(OldFrames, 25.f);
	To->GetWorldFrames(NewFrames, 25.f);
	if (OldFrames.Num() < 2 || NewFrames.Num() < 2)
	{
		return 0;
	}
	const float OldLength = FMath::Max(OldFrames.Last().Dist, 1.f);
	const float NewLength = NewFrames.Last().Dist;

	TArray<ARMBuildableMarking*> OnRoad;
	for (TActorIterator<ARMBuildableMarking> It(World); It; ++It)
	{
		ARMBuildableMarking* M = *It;
		if (!M || !IsValid(M) || M->GetIsDismantled() || M->IsActorBeingDestroyed())
		{
			continue;
		}
		// On this road = over its surface: across within its width, just above it, along within its ends.
		const FVector P = M->GetActorLocation();
		if (!From->GetComponentsBoundingBox().ExpandBy(100.f).IsInside(P)) // all of the road (long roads: every section)
		{
			continue;
		}
		const FRMFrame* Near = &OldFrames[0];
		float Best = TNumericLimits<float>::Max();
		for (const FRMFrame& F : OldFrames)
		{
			const float D = FVector::DistSquared(F.Pos, P);
			if (D < Best)
			{
				Best = D;
				Near = &F;
			}
		}
		const FVector Rel = P - Near->Pos;
		if (FMath::Abs(FVector::DotProduct(Rel, Near->Right)) <= From->GetRoadWidth() * 0.5f
			&& FMath::Abs(FVector::DotProduct(Rel, Near->Up)) < 60.f && FMath::Abs(FVector::DotProduct(Rel, Near->Fwd)) < 30.f)
		{
			OnRoad.Add(M);
		}
	}

	int32 Moved = 0;
	for (ARMBuildableMarking* M : OnRoad)
	{
		// Where it is on the old road: share of the length, offset across, direction.
		const FVector P = M->GetActorLocation();
		const FRMFrame* Near = &OldFrames[0];
		float Best = TNumericLimits<float>::Max();
		for (const FRMFrame& F : OldFrames)
		{
			const float D = FVector::DistSquared(F.Pos, P);
			if (D < Best)
			{
				Best = D;
				Near = &F;
			}
		}
		const float Share = Near->Dist / OldLength;
		const float Across = FVector::DotProduct(P - Near->Pos, Near->Right);
		const float Dir = FVector::DotProduct(M->GetActorForwardVector(), Near->Fwd) >= 0.f ? 1.f : -1.f;

		const FRMFrame F = MarkingFrameAtDist(NewFrames, Share * NewLength);
		const FVector Aim = F.Pos + F.Right * Across;
		const FFactoryCustomizationData Paint = M->GetCustomizationData_Native();
		ARMBuildableMarking* New = SpawnOn(M->GetClass(), M->GetBuiltWithRecipe(), To, M->GetVariant(), 1.f, Aim, F.Fwd * Dir, &Paint, M->GetLook(), M->GetText());
		if (New)
		{
			++Moved;
		}
		UE_LOG(LogRoadMaker, Verbose, TEXT("Marking move: %s at %s (share %.2f, across %.0f) -> %s at %s"), *M->GetName(), *P.ToCompactString(),
			Share, Across, New ? *New->GetName() : TEXT("none"), New ? *New->GetActorLocation().ToCompactString() : TEXT("-"));
		// Out of the way at once (like a replaced road), then dismantled.
		M->SetActorEnableCollision(false);
		M->SetActorHiddenInGame(true);
		IFGDismantleInterface::Execute_Dismantle(M);
	}
	if (Moved > 0)
	{
		UE_LOG(LogRoadMaker, Verbose, TEXT("Moved %d lane marking(s) from %s to %s"), Moved, *From->GetName(), *To->GetName());
	}
	return Moved;
}
