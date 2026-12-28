#include "Customization/RMRoadLinePaint.h"
#include "Customization/RMRoadLookPaint.h"
#include "Buildables/RMBuildableSignWall.h"
#include "RoadMakerModule.h"
#include "Customization/RMRoadLineDescriptor.h"
#include "Buildables/RMBuildableRoad.h"
#include "Buildables/RMBuildableIntersection.h"
#include "Net/RMRemoteCallObject.h"
#include "Buildables/RMBuildableMarking.h"
#include "Customization/RMLaneText.h"
#include "ProceduralMeshComponent.h"
#include "Framework/Application/IInputProcessor.h"
#include "Framework/Application/SlateApplication.h"
#include "UObject/UnrealType.h"
#include "Equipment/FGBuildGun.h"
#include "Equipment/FGBuildGunPaint.h"
#include "FGCustomizationRecipe.h"
#include "FGFactoryCustomizationShortcut.h"
#include "FGCharacterPlayer.h"
#include "Patching/NativeHookManager.h"
#include "EnhancedInputSubsystems.h"
#include "InputAction.h"
#include "Engine/LocalPlayer.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/Spacer.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Components/Image.h"
#include "Containers/Ticker.h"
#include "Engine/Engine.h"
#include "Engine/Texture2D.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "UObject/UObjectIterator.h"
#include "UObject/StrongObjectPtr.h"
#include "Kismet/KismetRenderingLibrary.h"
#include "Engine/Canvas.h"
#include "Engine/TextureRenderTarget2D.h"
#include "TextureResource.h"

namespace
{
	TSubclassOf<URMRoadLineDescriptor> GActiveSides;
	TSubclassOf<URMRoadLineDescriptor> GActiveLanes;
	/** A lane marking option (arrow / digit) picked in the customizer, and the variant the mouse wheel chose. */
	TSubclassOf<URMRoadLineDescriptor> GActiveMarking;
	int32 GMarkingVariant = 0;
	/** Middle click on a marking: its option and variant, taken over when the customizer picks that option. */
	TSubclassOf<URMRoadLineDescriptor> GSampledMarking;
	int32 GSampledVariant = 0;
	/** Lane Text: the text of a sampled marking (middle click), and whether the text box should open next frame. */
	FString GSampledText;
	bool GOpenTextBoxPending = false;

	bool IsTextOption(const URMRoadLineDescriptor* D)
	{
		return D && D->mIsMarking && D->mMarkingKind == ERMMarkingKind::Text;
	}

	const URMRoadLineDescriptor* MarkingOption()
	{
		return GActiveMarking ? GActiveMarking->GetDefaultObject<URMRoadLineDescriptor>() : nullptr;
	}

	int32 MarkingVariantCount()
	{
		const URMRoadLineDescriptor* D = MarkingOption();
		return D ? ARMBuildableMarking::VariantCount(D->mMarkingKind) : 1;
	}

	/** The variant the mouse wheel picked, as shown in the hint (translatable; VehicleName stays English for the icon lookup). */
	FText MarkingVariantName()
	{
		const URMRoadLineDescriptor* D = MarkingOption();
		const int32 V = GMarkingVariant % FMath::Max(MarkingVariantCount(), 1);
		if (D && D->mMarkingKind == ERMMarkingKind::Digit)
		{
			return FText::AsNumber(V);
		}
		if (D && D->mMarkingKind == ERMMarkingKind::Vehicle)
		{
			static const FText VehicleNames[] = {
				NSLOCTEXT("RoadMaker", "MarkingTractor", "Tractor"),
				NSLOCTEXT("RoadMaker", "MarkingTruck", "Truck"),
				NSLOCTEXT("RoadMaker", "MarkingExplorer", "Explorer"),
				NSLOCTEXT("RoadMaker", "MarkingFactoryCart", "Factory Cart"),
				NSLOCTEXT("RoadMaker", "MarkingCyberwagon", "Cyberwagon"),
			};
			return VehicleNames[FMath::Clamp(V, 0, 4)];
		}
		static const FText ArrowNames[] = {
			NSLOCTEXT("RoadMaker", "ArrowStraight", "straight"),
			NSLOCTEXT("RoadMaker", "ArrowLeft", "left"),
			NSLOCTEXT("RoadMaker", "ArrowRight", "right"),
			NSLOCTEXT("RoadMaker", "ArrowStraightOrLeft", "straight or left"),
			NSLOCTEXT("RoadMaker", "ArrowStraightOrRight", "straight or right"),
			NSLOCTEXT("RoadMaker", "ArrowLeftOrRight", "left or right"),
		};
		return ArrowNames[FMath::Clamp(V, 0, 5)];
	}
}

bool RMRoadLinePaint::IsAnyActive()
{
	return GActiveSides || GActiveLanes || GActiveMarking;
}

FText RMRoadLinePaint::GetActiveText()
{
	if (GActiveMarking && IsTextOption(MarkingOption()))
	{
		const FString& Text = RMLaneText::GetToolText();
		return Text.IsEmpty() ? NSLOCTEXT("RoadMaker", "LaneTextHudEmpty", "Lane Text: press R to write the text")
			: FText::Format(NSLOCTEXT("RoadMaker", "LaneTextHud", "Lane Text: \"{0}\" (R: change the text, click: paint)"), FText::FromString(Text));
	}
	if (GActiveMarking)
	{
		return FText::Format(NSLOCTEXT("RoadMaker", "MarkingHud", "{0}: {1} (mouse wheel: next, click: paint)"),
			UFGItemDescriptor::GetItemName(GActiveMarking), MarkingVariantName());
	}
	TArray<FString> Parts;
	for (TSubclassOf<URMRoadLineDescriptor> D : { GActiveSides, GActiveLanes })
	{
		if (D)
		{
			Parts.Add(UFGItemDescriptor::GetItemName(D).ToString());
		}
	}
	return FText::Format(NSLOCTEXT("RoadMaker", "RoadLinesHud", "Road Lines: {0}"), FText::FromString(FString::Join(Parts, TEXT(" + "))));
}

/** Road under the player's crosshair, if any. */
ARMBuildableRoad* RMRoadLinePaint::TraceRoad(APlayerController* PC)
{
	return Cast<ARMBuildableRoad>(TraceTarget(PC));
}

bool RMRoadLinePaint::CanApplyTo(const AActor* Target)
{
	if (GActiveMarking)
	{
		// Markings go on roads only (not on walking paths).
		const ARMBuildableRoad* Road = Cast<ARMBuildableRoad>(Target);
		return Road && !Road->IsWalkingPath() && !Road->HasStairs();
	}
	if (const ARMBuildableRoad* AnyRoad = Cast<ARMBuildableRoad>(Target))
	{
		return IsAnyActive() && !AnyRoad->HasStairs(); // stairs have no lines
	}
	if (Cast<ARMBuildableIntersection>(Target))
	{
		return GActiveSides != nullptr;
	}
	return false;
}

void RMRoadLinePaint::ApplyToTarget(AActor* Target, TSubclassOf<URMRoadLineDescriptor> Sides, TSubclassOf<URMRoadLineDescriptor> Lanes)
{
	if (!Target || !Target->HasAuthority())
	{
		return;
	}
	if (ARMBuildableIntersection* Intersection = Cast<ARMBuildableIntersection>(Target))
	{
		if (Sides)
		{
			Intersection->SetSideLines(Sides->GetDefaultObject<URMRoadLineDescriptor>()->mSideLines);
		}
	}
	else if (ARMBuildableRoad* Road = Cast<ARMBuildableRoad>(Target))
	{
		FRMMarkings Markings = Road->GetMarkings();
		URMRoadLineDescriptor::ApplyTo(Sides, Markings);
		URMRoadLineDescriptor::ApplyTo(Lanes, Markings);
		Road->SetMarkings(Markings);
	}
}

namespace
{
	/** The road under the crosshair (through a marking lying on it), with the aimed point and the view direction. */
	bool TraceAim(APlayerController* PC, ARMBuildableRoad*& OutRoad, AActor*& OutActor, FVector& OutAim, FVector& OutLook)
	{
		OutRoad = nullptr;
		OutActor = nullptr;
		if (!PC || !PC->GetWorld())
		{
			return false;
		}
		FVector Eye;
		FRotator View;
		PC->GetPlayerViewPoint(Eye, View);
		FCollisionQueryParams Params(SCENE_QUERY_STAT(RMRoadLineTrace), true, PC->GetPawn());
		FHitResult Hit;
		if (!PC->GetWorld()->LineTraceSingleByChannel(Hit, Eye, Eye + View.Vector() * 10000.f, ECC_Visibility, Params))
		{
			return false;
		}
		AActor* Actor = Hit.GetActor();
		if (Actor && Actor->IsA<ARMBuildableMarking>())
		{
			Actor = ARMBuildableMarking::FindRoadAt(PC->GetWorld(), Hit.Location); // a marking: the road under it
		}
		if (!Cast<ARMBuildableRoad>(Actor) && !Cast<ARMBuildableIntersection>(Actor))
		{
			return false;
		}
		OutActor = Actor;
		OutRoad = Cast<ARMBuildableRoad>(Actor);
		OutAim = Hit.Location;
		OutLook = View.Vector();
		return true;
	}
}


namespace
{
	/** Local-only picture of the marking about to be painted (never replicated or saved). */
	struct FGhost
	{
		TWeakObjectPtr<AActor> Actor;
		TWeakObjectPtr<UProceduralMeshComponent> Mesh;
		int32 Variant = -1;
		float Width = -1.f;
	} GGhost;

	void DestroyGhost()
	{
		if (AActor* A = GGhost.Actor.Get())
		{
			A->Destroy();
		}
		GGhost = FGhost();
	}

	void UpdateGhost(APlayerController* PC, ARMBuildableRoad* Road)
	{
		const URMRoadLineDescriptor* D = MarkingOption();
		const ARMBuildableMarking* Default = D && D->mMarkingClass ? D->mMarkingClass->GetDefaultObject<ARMBuildableMarking>() : nullptr;
		ARMBuildableRoad* AimRoad;
		AActor* AimActor;
		FVector Aim, Look;
		FTransform T;
		float Width = 200.f;
		FRMMarkingDrape Drape;
		const bool bText = IsTextOption(D);
		const FString& Text = RMLaneText::GetToolText();
		if (!Default || !Road || !PC || !TraceAim(PC, AimRoad, AimActor, Aim, Look) || AimRoad != Road
			|| (bText ? Text.IsEmpty() || !ARMBuildableMarking::PlanText(Road, Aim, Look, Text.Len(), T, Width, Drape)
				: !ARMBuildableMarking::PlanOn(Road, Aim, Look, D->mMarkingKind, D->mMarkingSize, T, Width, Drape)))
		{
			DestroyGhost();
			return;
		}
		if (!GGhost.Actor.IsValid())
		{
			FActorSpawnParameters Params;
			Params.ObjectFlags = RF_Transient;
			AActor* A = PC->GetWorld()->SpawnActor<AActor>(AActor::StaticClass(), T, Params);
			if (!A)
			{
				return;
			}
			UProceduralMeshComponent* M = NewObject<UProceduralMeshComponent>(A, TEXT("Ghost"), RF_Transient);
			M->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			M->SetCastShadow(false);
			A->SetRootComponent(M);
			M->RegisterComponent();
			GGhost.Actor = A;
			GGhost.Mesh = M;
			GGhost.Variant = -1;
		}
		UProceduralMeshComponent* M = GGhost.Mesh.Get();
		if (!M)
		{
			DestroyGhost();
			return;
		}
		GGhost.Actor->SetActorTransform(T);
		const int32 Variant = GMarkingVariant % FMath::Max(MarkingVariantCount(), 1);
		const uint8 LookIndex = Road->GetLook();
		FLinearColor Primary, Secondary;
		Road->GetLineColours(Primary, Secondary);
		M->SetCustomPrimitiveDataVector4(ARMBuildableRoad::PrimaryColorIndex, FVector4(Primary.R, Primary.G, Primary.B, 1.0));
		M->SetCustomPrimitiveDataVector4(ARMBuildableRoad::SecondaryColorIndex, FVector4(Secondary.R, Secondary.G, Secondary.B, 1.0));
		// Rebuilt every tick: it lies on the road under it, which changes as the aim moves.
		GGhost.Variant = Variant;
		GGhost.Width = Width;
		FRMMesh Paint;
		if (bText)
		{
			ARMBuildableMarking::BuildTextMeshFor(PC->GetWorld(), Text, Width, Paint, &Drape);
		}
		else
		{
			ARMBuildableMarking::BuildMarkingMesh(D->mMarkingKind, static_cast<uint8>(Variant), Width, Paint, &Drape);
		}
		Paint.ApplyToSection(M, 0, false);
		M->SetMaterial(0, Default->GetPaintMaterial(LookIndex, static_cast<uint8>(Variant)));
	}
}

AActor* RMRoadLinePaint::TraceTarget(APlayerController* PC)
{
	ARMBuildableRoad* Road;
	AActor* Actor;
	FVector Aim, Look;
	return TraceAim(PC, Road, Actor, Aim, Look) ? Actor : nullptr;
}

bool RMRoadLinePaint::IsPaintStateActive(APlayerController* PC)
{
	AFGCharacterPlayer* Character = PC ? Cast<AFGCharacterPlayer>(PC->GetPawn()) : nullptr;
	AFGBuildGun* Gun = Character ? Character->GetBuildGun() : nullptr;
	return Gun && Gun->IsEquipped() && Cast<UFGBuildGunStatePaint>(Gun->GetCurrentState()) != nullptr;
}

TSharedRef<SWidget> URMRoadLinesHint::RebuildWidget()
{
	if (WidgetTree && !WidgetTree->RootWidget)
	{
		UVerticalBox* Screen = WidgetTree->ConstructWidget<UVerticalBox>();
		WidgetTree->RootWidget = Screen;
		UVerticalBoxSlot* Fill = Screen->AddChildToVerticalBox(WidgetTree->ConstructWidget<USpacer>());
		Fill->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
		Box = WidgetTree->ConstructWidget<UBorder>();
		Box->SetPadding(FMargin(12.f, 6.f));
		UVerticalBoxSlot* BoxSlot = Screen->AddChildToVerticalBox(Box);
		BoxSlot->SetHorizontalAlignment(HAlign_Center);
		BoxSlot->SetPadding(FMargin(0.f, 0.f, 0.f, 180.f));
		Text = WidgetTree->ConstructWidget<UTextBlock>();
		FSlateFontInfo Font = Text->GetFont();
		Font.Size = 16;
		Text->SetFont(Font);
		Text->SetColorAndOpacity(FSlateColor(FLinearColor::White));
		Box->SetContent(Text);
	}
	return Super::RebuildWidget();
}

void URMRoadLinesHint::NativeTick(const FGeometry& MyGeometry, float InDeltaTime)
{
	Super::NativeTick(MyGeometry, InDeltaTime);
	if (!Box || !Text)
	{
		return;
	}
	APlayerController* PC = GetOwningPlayer();
	// Lane Text picked (or R pressed): its text box, once the customizer menu is closed (a frame later, so the R that
	// opened it is not typed into it).
	if (GOpenTextBoxPending && PC && IsTextOption(MarkingOption()) && RMRoadLinePaint::IsPaintStateActive(PC) && !PC->ShouldShowMouseCursor())
	{
		GOpenTextBoxPending = false;
		RMLaneText::OpenTextBox(PC);
	}
	else if (GOpenTextBoxPending && !IsTextOption(MarkingOption()))
	{
		GOpenTextBoxPending = false;
	}
	const bool bShow = RMRoadLinePaint::IsAnyActive() && RMRoadLinePaint::IsPaintStateActive(PC) && !RMLaneText::IsTextBoxOpen();
	Box->SetVisibility(bShow ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed);
	if (!bShow)
	{
		UpdatePreview(nullptr);
		DestroyGhost();
		return;
	}
	AActor* Target = RMRoadLinePaint::TraceTarget(PC);
	UpdatePreview(GActiveMarking || !RMRoadLinePaint::CanApplyTo(Target) ? nullptr : Target);
	if (GActiveMarking && RMRoadLinePaint::CanApplyTo(Target))
	{
		UpdateGhost(PC, Cast<ARMBuildableRoad>(Target));
	}
	else
	{
		DestroyGhost();
	}
	if (RMRoadLinePaint::CanApplyTo(Target))
	{
		Text->SetText(Cast<ARMBuildableIntersection>(Target)
			? FText::Format(NSLOCTEXT("RoadMaker", "IntersectionLinesHud", "Intersection: {0}"), UFGItemDescriptor::GetItemName(GActiveSides))
			: RMRoadLinePaint::GetActiveText());
		Box->SetBrushColor(FLinearColor(0.02f, 0.02f, 0.025f, 0.75f));
	}
	else if (Target)
	{
		// An intersection with only a lane option picked: lanes do not exist there.
		Text->SetText(GActiveMarking ? NSLOCTEXT("RoadMaker", "MarkingsOnRoads", "Lane markings go on roads")
			: NSLOCTEXT("RoadMaker", "IntersectionSidesOnly", "Intersections take Sidelines only"));
		Box->SetBrushColor(FLinearColor(0.6f, 0.08f, 0.05f, 0.85f));
	}
	else
	{
		// Same warning as before: the option only applies to roads.
		Text->SetText(NSLOCTEXT("RoadMaker", "AimAtRoadLines", "Aim at a road"));
		Box->SetBrushColor(FLinearColor(0.6f, 0.08f, 0.05f, 0.85f));
	}
}

void URMRoadLinesHint::NativeDestruct()
{
	UpdatePreview(nullptr);
	DestroyGhost();
	Super::NativeDestruct();
}

void URMRoadLinesHint::UpdatePreview(AActor* Target)
{
	AActor* Old = mPreviewTarget.Get();
	if (Old && Old != Target)
	{
		if (ARMBuildableRoad* Road = Cast<ARMBuildableRoad>(Old))
		{
			Road->SetPreviewMarkings(TOptional<FRMMarkings>());
		}
		else if (ARMBuildableIntersection* X = Cast<ARMBuildableIntersection>(Old))
		{
			X->SetPreviewSideLines(TOptional<bool>());
		}
	}
	mPreviewTarget = Target;
	if (ARMBuildableRoad* Road = Cast<ARMBuildableRoad>(Target))
	{
		FRMMarkings M = Road->GetMarkings();
		URMRoadLineDescriptor::ApplyTo(GActiveSides, M);
		URMRoadLineDescriptor::ApplyTo(GActiveLanes, M);
		M.Lanes = FMath::Clamp<uint8>(M.Lanes, 1, 4);
		Road->SetPreviewMarkings(M);
	}
	else if (ARMBuildableIntersection* X = Cast<ARMBuildableIntersection>(Target))
	{
		if (GActiveSides)
		{
			X->SetPreviewSideLines(GActiveSides->GetDefaultObject<URMRoadLineDescriptor>()->mSideLines);
		}
	}
}

#if !WITH_EDITOR

namespace
{
	TWeakObjectPtr<URMRoadLinesHint> GRoadLinesHint;

	void EnsureHint(UFGBuildGunStatePaint* State)
	{
		if (GRoadLinesHint.IsValid() || !State)
		{
			return;
		}
		AFGBuildGun* Gun = State->GetBuildGun();
		APawn* Pawn = Gun ? Cast<APawn>(Gun->GetOwner()) : nullptr;
		APlayerController* PC = Pawn ? Cast<APlayerController>(Pawn->GetController()) : nullptr;
		if (!PC || !PC->IsLocalController())
		{
			return;
		}
		if (URMRoadLinesHint* Hint = CreateWidget<URMRoadLinesHint>(PC, URMRoadLinesHint::StaticClass()))
		{
			Hint->SetVisibility(ESlateVisibility::HitTestInvisible);
			Hint->AddToViewport(500);
			GRoadLinesHint = Hint;
		}
	}

	/** A customization was picked in the customizer: track Road Lines picks, drop them otherwise. */
	void OnCustomizationPicked(UFGBuildGunStatePaint* State, TSubclassOf<UFGFactoryCustomizationDescriptor> Desc)
	{
		if (Desc && Desc->IsChildOf(URMRoadLineDescriptor::StaticClass()))
		{
			TSubclassOf<URMRoadLineDescriptor> Option(Desc.Get());
			const URMRoadLineDescriptor* Picked = Option->GetDefaultObject<URMRoadLineDescriptor>();
			if (Picked->mIsMarking)
			{
				// A marking replaces the line options (the click paints it); a line option replaces the marking.
				if (GActiveMarking != Option)
				{
					GMarkingVariant = 0;
				}
				const bool bNewPick = GActiveMarking != Option;
				if (GSampledMarking == Option)
				{
					GMarkingVariant = GSampledVariant;
					GSampledMarking = nullptr;
					if (IsTextOption(Picked))
					{
						RMLaneText::SetToolText(GSampledText); // a clone: the same text, no box
					}
				}
				else if (IsTextOption(Picked) && bNewPick)
				{
					GOpenTextBoxPending = true; // Lane Text picked: write (or confirm) its text
				}
				GActiveMarking = Option;
				GActiveSides = nullptr;
				GActiveLanes = nullptr;
			}
			else if (Picked->mIsSideLineOption)
			{
				GActiveSides = Option;
				GActiveMarking = nullptr;
			}
			else
			{
				GActiveLanes = Option;
				GActiveMarking = nullptr;
			}
			EnsureHint(State);
			UE_LOG(LogRoadMaker, Verbose, TEXT("Road Lines: selected %s"), *Desc->GetName());
		}
		else if (Desc)
		{
			GActiveSides = nullptr;
			GActiveLanes = nullptr;
			GActiveMarking = nullptr;
			// Road Lines options are material-type descriptors. If the paint gun still holds one as
			// its active material (e.g. a colour was picked after it), drop it so it never gets
			// applied to a building as a material.
			if (State)
			{
				TSubclassOf<UFGFactoryCustomizationDescriptor_Material> Material = State->GetActiveMaterialDesc();
				if (Material && Material->IsChildOf(URMRoadLineDescriptor::StaticClass()))
				{
					State->SetActiveMaterialDesc(nullptr);
				}
			}
		}
	}
}


namespace
{
	/**
	 * The customizer's own menu tiles never show a mod option's icon (they keep whatever the reused
	 * tile showed before). While the paint gun is out, find tiles labelled with a Road Lines option
	 * name and put that option's icon into the tile's icon image (plain texture or material).
	 */
	/**
	 * Option name -> its descriptor class. The icon is asked from the class each time: keeping the
	 * texture itself broke after loading another save (the textures are freed and loaded again, the
	 * kept pointers went stale and the tiles kept the previous tab's pictures).
	 */
	TMap<FString, TWeakObjectPtr<UClass>> GIconsByName;

	UTexture2D* IconFor(const FString& Name)
	{
		const TWeakObjectPtr<UClass>* Class = GIconsByName.Find(Name);
		const UClass* C = Class ? Class->Get() : nullptr;
		const URMRoadLineDescriptor* D = C ? C->GetDefaultObject<URMRoadLineDescriptor>() : nullptr;
		return D ? D->GetIcon() : nullptr;
	}
	bool GLoggedTileLayout = false;

	/**
	 * The Lane Vehicle option's icon: its road tile (shipped with the mod, an empty lane) with the game's own Factory Cart
	 * sign icon drawn on top. Made once in the running game (the game's picture is never shipped with the mod): drawn on a
	 * render target, read back and put in a texture, which then replaces the option's icons.
	 */
	void EnsureVehicleOptionIcon()
	{
		static TStrongObjectPtr<UTexture2D> GComposite;
		static int32 GTries = 0;
		if (GComposite.IsValid() || GTries >= 5)
		{
			return;
		}
		UWorld* World = nullptr;
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			if (Context.WorldType == EWorldType::Game && Context.World())
			{
				World = Context.World();
				break;
			}
		}
		UTexture2D* Cart = World ? ARMBuildableMarking::VehicleIcon(3) : nullptr;
		if (!Cart)
		{
			return; // no game loaded yet
		}
		// The option is found once and kept (a sweep of every loaded class; at most 5 searches) (issue #3).
		static TWeakObjectPtr<URMRoadLineDescriptor> GOption;
		static int32 GOptionSearches = 0;
		URMRoadLineDescriptor* Option = GOption.Get();
		if (!Option && GOptionSearches < 5)
		{
			++GOptionSearches;
			for (TObjectIterator<UClass> It; It && !Option; ++It)
			{
				if (It->IsChildOf(URMRoadLineDescriptor::StaticClass()) && !It->HasAnyClassFlags(CLASS_Abstract))
				{
					URMRoadLineDescriptor* D = It->GetDefaultObject<URMRoadLineDescriptor>();
					if (D && D->mIsMarking && D->mMarkingKind == ERMMarkingKind::Vehicle)
					{
						Option = D;
					}
				}
			}
			GOption = Option;
		}
		UTexture2D* Tile = Option ? Option->GetIcon() : nullptr;
		if (!Tile)
		{
			return;
		}
		// Textures stream in: until shown, only a small mip of the tile (and maybe the cart) is loaded, and drawing then
		// gives a blurry road. Ask for every mip and come back once they are all in.
		bool bReady = true;
		for (UTexture2D* T : { Tile, Cart })
		{
			T->SetForceMipLevelsToBeResident(30.f);
			if (T->IsStreamable() && T->GetNumResidentMips() < T->GetNumMips())
			{
				bReady = false;
			}
		}
		if (!bReady)
		{
			return; // asked again on the next tick
		}
		++GTries;
		constexpr int32 Size = 256;
		UTextureRenderTarget2D* RT = UKismetRenderingLibrary::CreateRenderTarget2D(World, Size, Size, RTF_RGBA8_SRGB, FLinearColor::Transparent);
		if (!RT)
		{
			return;
		}
		UCanvas* Canvas = nullptr;
		FVector2D CanvasSize;
		FDrawToRenderTargetContext Ctx;
		UKismetRenderingLibrary::BeginDrawCanvasToRenderTarget(World, RT, Canvas, CanvasSize, Ctx);
		if (Canvas)
		{
			Canvas->K2_DrawTexture(Tile, FVector2D::ZeroVector, CanvasSize, FVector2D::ZeroVector, FVector2D::UnitVector,
				FLinearColor::White, BLEND_Translucent);
			// The cart in the middle of the lane (the lane is about 120 px wide on the 256 px tile).
			const FVector2D CartSize = CanvasSize * (112.f / Size);
			Canvas->K2_DrawTexture(Cart, (CanvasSize - CartSize) * 0.5f, CartSize, FVector2D::ZeroVector, FVector2D::UnitVector,
				FLinearColor(0.94f, 0.94f, 0.92f, 1.f), BLEND_Translucent);
		}
		UKismetRenderingLibrary::EndDrawCanvasToRenderTarget(World, Ctx);
		TArray<FColor> Pixels;
		FTextureRenderTargetResource* Res = RT->GameThread_GetRenderTargetResource();
		if (!Res || !Res->ReadPixels(Pixels) || Pixels.Num() != Size * Size)
		{
			UE_LOG(LogRoadMaker, Warning, TEXT("Lane Vehicle icon: could not read the drawn icon"));
			return;
		}
		UTexture2D* Icon = UTexture2D::CreateTransient(Size, Size, PF_B8G8R8A8, TEXT("T_RM_LaneVehicleIcon"));
		if (!Icon || !Icon->GetPlatformData() || Icon->GetPlatformData()->Mips.Num() == 0)
		{
			return;
		}
		Icon->SRGB = true;
		Icon->CompressionSettings = TC_EditorIcon;
		FTexture2DMipMap& Mip = Icon->GetPlatformData()->Mips[0];
		void* Data = Mip.BulkData.Lock(LOCK_READ_WRITE);
		FMemory::Memcpy(Data, Pixels.GetData(), Pixels.Num() * sizeof(FColor));
		Mip.BulkData.Unlock();
		Icon->UpdateResource();
		GComposite.Reset(Icon);
		for (const TCHAR* Name : { TEXT("mIcon"), TEXT("mSmallIcon"), TEXT("mPersistentBigIcon") })
		{
			if (FObjectPropertyBase* Prop = FindFProperty<FObjectPropertyBase>(Option->GetClass(), Name))
			{
				Prop->SetObjectPropertyValue_InContainer(Option, Icon);
			}
		}
		UE_LOG(LogRoadMaker, Verbose, TEXT("Lane Vehicle icon: road tile %dx%d (%d of %d mips) + %s %dx%d (%s)"), Tile->GetSizeX(), Tile->GetSizeY(),
			Tile->GetNumResidentMips(), Tile->GetNumMips(), *Cart->GetName(), Cart->GetSizeX(), Cart->GetSizeY(), GPixelFormats[Cart->GetPixelFormat()].Name);
	}

	void BuildIconTable()
	{
		// Built once; again if a class went away (another save loaded).
		bool bStale = GIconsByName.Num() == 0;
		for (const auto& Pair : GIconsByName)
		{
			bStale |= !Pair.Value.IsValid();
		}
		if (!bStale)
		{
			return;
		}
		GIconsByName.Reset();
		for (TObjectIterator<UClass> It; It; ++It)
		{
			if (It->IsChildOf(URMRoadLineDescriptor::StaticClass()) && !It->HasAnyClassFlags(CLASS_Abstract)
				&& *It != URMRoadLineDescriptor::StaticClass())
			{
				URMRoadLineDescriptor* D = It->GetDefaultObject<URMRoadLineDescriptor>();
				if (D && D->GetIcon())
				{
					GIconsByName.Add(UFGItemDescriptor::GetItemName(*It).ToString(), *It);
				}
			}
		}
	}

	/** All widgets of a tile, including those inside nested user widgets (the icon is). */
	void CollectWidgets(UUserWidget* Root, TArray<UWidget*>& Out, int32 Depth = 0)
	{
		if (!Root || !Root->WidgetTree || Depth > 4)
		{
			return;
		}
		TArray<UWidget*> Widgets;
		Root->WidgetTree->GetAllWidgets(Widgets);
		for (UWidget* W : Widgets)
		{
			Out.Add(W);
			if (UUserWidget* Nested = Cast<UUserWidget>(W))
			{
				CollectWidgets(Nested, Out, Depth + 1);
			}
		}
	}

	/**
	 * Tiles we changed, so the game's own look can be put back when the menu reuses a tile for a
	 * colour, material or pattern (tiles are pooled across tabs).
	 */
	struct FPatchedTile
	{
		TWeakObjectPtr<UTextBlock> Label;
		TWeakObjectPtr<UImage> Icon;
		FSlateBrush OriginalBrush;
		// The brush copy does not keep its material alive; without this the game frees the
		// original icon material while our picture is shown, and restoring it crashes.
		TStrongObjectPtr<UObject> OriginalResource;
		TArray<TPair<TWeakObjectPtr<UTextBlock>, ESlateVisibility>> HiddenTexts;
		/** The Road Lines picture we put in. */
		TWeakObjectPtr<UTexture2D> OurIcon;
		FLinearColor OriginalColor = FLinearColor::White;
		/** The tile's own icon material (the game sets each option's picture on it). */
		TWeakObjectPtr<UMaterialInstanceDynamic> Mid;
		TStrongObjectPtr<UTexture> OriginalTexture;
		float OriginalIsColor = 0.f;
	};
	TArray<FPatchedTile> GPatched;

	bool IsRoadLinesLabel(const UTextBlock* Label)
	{
		return Label && GIconsByName.Contains(Label->GetText().ToString().TrimStartAndEnd());
	}

	/** Puts the game's look back on tiles that no longer show a Road Lines option. */
	void RestoreReusedTiles()
	{
		for (int32 I = GPatched.Num() - 1; I >= 0; --I)
		{
			FPatchedTile& T = GPatched[I];
			if (T.Label.IsValid() && IsRoadLinesLabel(T.Label.Get()))
			{
				continue;
			}
			// The picture is a parameter of the tile's icon material, which the game sets again for
			// whatever option it puts in the tile. Only if it is still our picture (the game has not
			// refilled the tile yet) do we put the old values back.
			if (UMaterialInstanceDynamic* Mid = T.Mid.Get())
			{
				UTexture* Current = nullptr;
				Mid->GetTextureParameterValue(FHashedMaterialParameterInfo(TEXT("Texture")), Current);
				if (T.OurIcon.IsValid() && Current == T.OurIcon.Get())
				{
					// Only the picture: the colour flag is the game's (it sets it for colour swatches,
					// and putting back the old one turned swatches into stale pictures).
					Mid->SetTextureParameterValue(TEXT("Texture"), T.OriginalTexture.Get());
				}
			}
			for (const auto& Hidden : T.HiddenTexts)
			{
				if (UTextBlock* Text = Hidden.Key.Get())
				{
					Text->SetVisibility(Hidden.Value);
				}
			}
			GPatched.RemoveAtSwap(I);
		}
	}

	FPatchedTile* FindPatched(const UTextBlock* Label)
	{
		return GPatched.FindByPredicate([Label](const FPatchedTile& T) { return T.Label.Get() == Label; });
	}

	void PutIconInTile(UTextBlock* Label, UUserWidget* Tile, UTexture2D* Icon)
	{
		TArray<UWidget*> Widgets;
		CollectWidgets(Tile, Widgets);

		FPatchedTile* Patched = FindPatched(Label);
		for (UWidget* W : Widgets)
		{
			UImage* Image = Cast<UImage>(W);
			UUserWidget* Owner = W->GetTypedOuter<UUserWidget>();
			// The option picture is the image "mIcon" of the customizer icon widget. It is normally a
			// material that paints swatch colours; we draw the Road Lines picture in its place.
			if (!Image || Image->GetName() != TEXT("mIcon") || !Owner || !Owner->GetClass()->GetName().Contains(TEXT("CustomiserIcon")))
			{
				continue;
			}
			if (!Patched)
			{
				FPatchedTile New;
				New.Label = Label;
				New.Icon = Image;
				New.OriginalBrush = Image->GetBrush();
				New.OriginalColor = Image->GetColorAndOpacity();
				New.OriginalResource.Reset(New.OriginalBrush.GetResourceObject());
				// The "Edit" label left over from the colour tab: Road Lines options are not editable.
				for (UWidget* Other : Widgets)
				{
					UTextBlock* Text = Cast<UTextBlock>(Other);
					if (Text && Text->GetText().ToString().Equals(TEXT("Edit"), ESearchCase::IgnoreCase))
					{
						New.HiddenTexts.Emplace(Text, Text->GetVisibility());
						Text->SetVisibility(ESlateVisibility::Collapsed);
					}
				}
				Patched = &GPatched.Add_GetRef(New);
				if (!GLoggedTileLayout)
				{
					GLoggedTileLayout = true;
					UE_LOG(LogRoadMaker, Verbose, TEXT("Road Lines icons: drawing into %s.mIcon (was %s)"),
						*Owner->GetClass()->GetName(),
						New.OriginalBrush.GetResourceObject() ? *New.OriginalBrush.GetResourceObject()->GetName() : TEXT("none"));
					if (const UMaterialInstance* MI = Cast<UMaterialInstance>(New.OriginalBrush.GetResourceObject()))
					{
						for (const FTextureParameterValue& P : MI->TextureParameterValues)
						{
							UE_LOG(LogRoadMaker, Verbose, TEXT("  icon material texture %s = %s"), *P.ParameterInfo.Name.ToString(), P.ParameterValue ? *P.ParameterValue->GetPathName() : TEXT("none"));
						}
						for (const FScalarParameterValue& P : MI->ScalarParameterValues)
						{
							UE_LOG(LogRoadMaker, Verbose, TEXT("  icon material scalar %s = %f"), *P.ParameterInfo.Name.ToString(), P.ParameterValue);
						}
						for (const FVectorParameterValue& P : MI->VectorParameterValues)
						{
							UE_LOG(LogRoadMaker, Verbose, TEXT("  icon material vector %s = %s"), *P.ParameterInfo.Name.ToString(), *P.ParameterValue.ToString());
						}
					}
				}
			}
			// Draw our picture through the tile's own icon material (its "Texture" parameter), the
			// way the game draws pattern and material icons. The brush itself is left alone, so the
			// game can refill the tile for other tabs.
			UMaterialInstanceDynamic* Mid = Cast<UMaterialInstanceDynamic>(Image->GetBrush().GetResourceObject());
			if (!Mid)
			{
				return;
			}
			UTexture* Current = nullptr;
			Mid->GetTextureParameterValue(FHashedMaterialParameterInfo(TEXT("Texture")), Current);
			if (Current != Icon)
			{
				if (Patched->Mid.Get() != Mid || !Patched->OurIcon.IsValid())
				{
					Patched->Mid = Mid;
					Patched->OriginalTexture.Reset(Current);
					Mid->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("IsColor")), Patched->OriginalIsColor);
				}
				Patched->OurIcon = Icon;
				Mid->SetTextureParameterValue(TEXT("Texture"), Icon);
				Mid->SetScalarParameterValue(TEXT("IsColor"), 0.f);
			}
			return;
		}
	}

	TArray<FString> GetKeysOf(const TMap<FString, TWeakObjectPtr<UClass>>& Map)
	{
		TArray<FString> Keys;
		Map.GetKeys(Keys);
		return Keys;
	}

	/**
	 * The info box beside the customizer menu (Widget_BuildMenu_InfoBox) shows the hovered option: its
	 * name (mItemName), and either a plain picture (mPreviewIcon, used for the Material tab) or a live
	 * preview of a foundation (an image drawn with the material MM_UI_CustomiserPreview). For a Road
	 * Lines option the game shows that foundation preview. When the name is a Road Lines option, the
	 * foundation preview is hidden and the option's icon shown in mPreviewIcon; the game's own
	 * visibility is put back when another option is shown.
	 */
	struct FInfoBoxPatch
	{
		TWeakObjectPtr<UImage> Image;
		ESlateVisibility Original = ESlateVisibility::Visible;
		ESlateVisibility Ours = ESlateVisibility::Visible;
	};
	TArray<FInfoBoxPatch> GInfoBoxPatches;

	void SetPatchedVisibility(UImage* Image, ESlateVisibility Visibility)
	{
		FInfoBoxPatch* Patch = GInfoBoxPatches.FindByPredicate([Image](const FInfoBoxPatch& P) { return P.Image.Get() == Image; });
		if (!Patch)
		{
			Patch = &GInfoBoxPatches.Add_GetRef({ Image, Image->GetVisibility(), Visibility });
		}
		Patch->Ours = Visibility;
		if (Image->GetVisibility() != Visibility)
		{
			Image->SetVisibility(Visibility);
		}
	}

	void FixInfoBoxPicture()
	{
		bool bShowingOurs = false;
		for (TObjectIterator<UUserWidget> It; It; ++It)
		{
			UUserWidget* Box = *It;
			if (!Box || Box->IsTemplate() || !Box->IsVisible() || !Box->GetClass()->GetName().Contains(TEXT("BuildMenu_InfoBox")))
			{
				continue;
			}
			TArray<UWidget*> Widgets;
			CollectWidgets(Box, Widgets);
			UTexture2D* Icon = nullptr;
			UImage* PreviewIcon = nullptr;
			TArray<UImage*> LivePreviews;
			for (UWidget* W : Widgets)
			{
				if (const UTextBlock* Text = Cast<UTextBlock>(W))
				{
					if (Text->GetName() == TEXT("mItemName"))
					{
						Icon = IconFor(Text->GetText().ToString().TrimStartAndEnd());
					}
				}
				else if (UImage* Image = Cast<UImage>(W))
				{
					const UObject* Res = Image->GetBrush().GetResourceObject();
					if (Image->GetName() == TEXT("mPreviewIcon"))
					{
						PreviewIcon = Image;
					}
					else if (Res && Res->GetName().Contains(TEXT("CustomiserPreview")))
					{
						LivePreviews.Add(Image);
					}
				}
			}
			if (!Icon || !PreviewIcon)
			{
				continue;
			}
			bShowingOurs = true;
			for (UImage* Live : LivePreviews)
			{
				SetPatchedVisibility(Live, ESlateVisibility::Collapsed);
			}
			SetPatchedVisibility(PreviewIcon, ESlateVisibility::HitTestInvisible);
			if (PreviewIcon->GetBrush().GetResourceObject() != Icon)
			{
				FSlateBrush Brush = PreviewIcon->GetBrush();
				const FVector2D Size = Brush.GetImageSize();
				Brush.SetResourceObject(Icon);
				Brush.SetImageSize(Size.X > 1.f ? Size : FVector2D(256.f, 256.f));
				PreviewIcon->SetBrush(Brush);
			}
		}
		if (!bShowingOurs && GInfoBoxPatches.Num() > 0)
		{
			for (const FInfoBoxPatch& P : GInfoBoxPatches)
			{
				// Only if the game has not set it itself for the option it shows now.
				UImage* Image = P.Image.Get();
				if (Image && Image->GetVisibility() == P.Ours)
				{
					Image->SetVisibility(P.Original);
				}
			}
			GInfoBoxPatches.Reset();
		}
	}

	bool FixCustomizerIcons(float)
	{
		UWorld* World = nullptr;
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			if (Context.WorldType == EWorldType::Game && Context.World())
			{
				World = Context.World();
				break;
			}
		}
		// The customizer menu runs while the build gun is out (in its menu state, not the paint state).
		APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
		AFGCharacterPlayer* Character = PC ? Cast<AFGCharacterPlayer>(PC->GetPawn()) : nullptr;
		AFGBuildGun* Gun = Character ? Character->GetBuildGun() : nullptr;
		// Only while a menu is open (the mouse cursor shows: build menu / customizer): the rest of the time there is
		// no tile to fix, and this pass sweeps every widget (issue #3).
		if (!Gun || !Gun->IsEquipped() || !PC->ShouldShowMouseCursor())
		{
			return true;
		}
		EnsureVehicleOptionIcon();
		BuildIconTable();
		RestoreReusedTiles();
		FixInfoBoxPicture();
		// The label dump below is a debugging aid (set to false to get it back): left on, it formatted up to
		// 60 strings on every pass (issue #3).
		static bool bLoggedLabels = true;
		TArray<FString> SeenLabels;
		int32 Matches = 0;
		for (TObjectIterator<UTextBlock> It; It; ++It)
		{
			UTextBlock* Label = *It;
			if (!Label || Label->IsTemplate() || !Label->IsVisible())
			{
				continue;
			}
			const FString Text = Label->GetText().ToString();
			if (!bLoggedLabels && SeenLabels.Num() < 60 && !Text.IsEmpty())
			{
				SeenLabels.Add(FString::Printf(TEXT("%s<%s>"), *Text, *Label->GetClass()->GetName()));
			}
			if (UTexture2D* Icon = IconFor(Text.TrimStartAndEnd()))
			{
				++Matches;
				PutIconInTile(Label, Label->GetTypedOuter<UUserWidget>(), Icon);
			}
		}
		// Once per session, when the Road Lines tab is open but no tile was matched, log what the
		// menu labels look like (helps if the game draws its labels differently).
		if (!bLoggedLabels && Matches == 0 && RMRoadLinePaint::IsAnyLabelVisible(SeenLabels))
		{
			bLoggedLabels = true;
			UE_LOG(LogRoadMaker, Verbose, TEXT("Road Lines icons: no tile matched. Labels: %s | Known: %s"),
				*FString::Join(SeenLabels, TEXT(", ")), *FString::Join(GetKeysOf(GIconsByName), TEXT(", ")));
		}
		return true;
	}
}

namespace
{
	/** The hotbar shortcut a hotbar entry widget shows (found once per widget class by reflection). */
	UFGHotbarShortcut* GetEntryShortcut(UUserWidget* Entry)
	{
		static TMap<TWeakObjectPtr<UClass>, FObjectPropertyBase*> PropByClass;
		UClass* Class = Entry->GetClass();
		FObjectPropertyBase** Found = PropByClass.Find(Class);
		if (!Found)
		{
			FObjectPropertyBase* Prop = nullptr;
			for (TFieldIterator<FObjectPropertyBase> It(Class); It; ++It)
			{
				if (It->PropertyClass && It->PropertyClass->IsChildOf(UFGHotbarShortcut::StaticClass()))
				{
					Prop = *It;
					break;
				}
			}
			UE_LOG(LogRoadMaker, Verbose, TEXT("Road Lines hotbar: %s shortcut property = %s"), *Class->GetName(), Prop ? *Prop->GetName() : TEXT("none"));
			Found = &PropByClass.Add(Class, Prop);
		}
		return *Found ? Cast<UFGHotbarShortcut>((*Found)->GetObjectPropertyValue_InContainer(Entry)) : nullptr;
	}

	/**
	 * The hotbar draws customizer shortcuts with the customizer icon material, but its Blueprint only
	 * fills it in for the game's own swatches, patterns and materials: a Road Lines shortcut is left
	 * with the bare material (a white / magenta swatch). Fill it in the way the game does for
	 * materials: a dynamic instance with Texture = the option's icon and IsColor = 0.
	 */
	/**
	 * The Road Lines option a widget stands for, if any: one of its properties holds a hotbar shortcut, a customization
	 * recipe or the option (descriptor) itself. Properties found once per widget class.
	 */
	TSubclassOf<UFGFactoryCustomizationDescriptor> FindRoadLinesDesc(UObject* Widget)
	{
		auto FromClass = [](UClass* C) -> TSubclassOf<UFGFactoryCustomizationDescriptor>
		{
			if (!C)
			{
				return nullptr;
			}
			if (C->IsChildOf(URMRoadLineDescriptor::StaticClass()))
			{
				return C;
			}
			if (C->IsChildOf(UFGCustomizationRecipe::StaticClass()))
			{
				TSubclassOf<UFGFactoryCustomizationDescriptor> D = UFGCustomizationRecipe::GetCustomizationDescriptor(TSubclassOf<UFGCustomizationRecipe>(C));
				return D && D->IsChildOf(URMRoadLineDescriptor::StaticClass()) ? D : nullptr;
			}
			return nullptr;
		};
		for (TFieldIterator<FProperty> It(Widget->GetClass()); It; ++It)
		{
			if (const FClassProperty* CP = CastField<FClassProperty>(*It))
			{
				if (TSubclassOf<UFGFactoryCustomizationDescriptor> D = FromClass(Cast<UClass>(CP->GetObjectPropertyValue_InContainer(Widget))))
				{
					return D;
				}
			}
			else if (const FObjectPropertyBase* OP = CastField<FObjectPropertyBase>(*It))
			{
				UObject* V = OP->GetObjectPropertyValue_InContainer(Widget);
				if (UFGFactoryCustomizationShortcut* S = Cast<UFGFactoryCustomizationShortcut>(V))
				{
					if (TSubclassOf<UFGFactoryCustomizationDescriptor> D = FromClass(S->GetCustomizationRecipe()))
					{
						return D;
					}
				}
			}
		}
		return nullptr;
	}

	/**
	 * Other menus that show a customizer option the same way (the E radial menu of options in the same category, asked
	 * 2026-11-22): a customizer picture left bare (no Texture) whose widget, or a widget around it, stands for a Road Lines
	 * option gets that option's icon. Logged once per widget class.
	 */
	void FixOtherCustomiserIcons()
	{
		static TMap<TWeakObjectPtr<UClass>, bool> GIsIconWidget;
		static TSet<FString> GLogged;
		for (TObjectIterator<UUserWidget> It; It; ++It)
		{
			UUserWidget* IconWidget = *It;
			if (!IconWidget || IconWidget->IsTemplate() || !IconWidget->IsVisible())
			{
				continue;
			}
			UClass* C = IconWidget->GetClass();
			const bool* Known = GIsIconWidget.Find(C);
			if (!(Known ? *Known : GIsIconWidget.Add(C, C->GetName().Contains(TEXT("CustomiserIcon")))))
			{
				continue;
			}
			UImage* Image = nullptr;
			TArray<UWidget*> Widgets;
			CollectWidgets(IconWidget, Widgets);
			for (UWidget* W : Widgets)
			{
				if (UImage* I = Cast<UImage>(W); I && I->GetName() == TEXT("mIcon"))
				{
					Image = I;
					break;
				}
			}
			UObject* Res = Image ? Image->GetBrush().GetResourceObject() : nullptr;
			UMaterialInstanceDynamic* Mid = Cast<UMaterialInstanceDynamic>(Res);
			UTexture* Current = nullptr;
			if (Mid)
			{
				Mid->GetTextureParameterValue(FHashedMaterialParameterInfo(TEXT("Texture")), Current);
			}
			if (!Image || !Cast<UMaterialInterface>(Res) || (Mid && Current && !Current->GetName().StartsWith(TEXT("T_RoadLines"))
				&& !Current->GetName().StartsWith(TEXT("T_Icon"))))
			{
				continue; // not a customizer picture, or the game filled it (not bare)
			}
			// The option: on the icon widget or a widget around it.
			TSubclassOf<UFGFactoryCustomizationDescriptor> Desc;
			TArray<FString> Chain;
			for (UObject* O = IconWidget; O && !Desc; O = O->GetOuter())
			{
				if (UUserWidget* U = Cast<UUserWidget>(O))
				{
					Chain.Add(U->GetClass()->GetName());
					Desc = FindRoadLinesDesc(U);
				}
			}
			const FString Key = FString::Join(Chain, TEXT(" < "));
			if (!GLogged.Contains(Key) && !Key.Contains(TEXT("HotbarEntry")))
			{
				GLogged.Add(Key);
				UE_LOG(LogRoadMaker, Display, TEXT("Road Lines icons: bare customizer picture in %s -> %s"), *Key, Desc ? *Desc->GetName() : TEXT("no Road Lines option found"));
			}
			UTexture2D* Icon = Desc ? UFGItemDescriptor::GetBigIcon(TSubclassOf<UFGItemDescriptor>(Desc.Get())) : nullptr;
			if (!Icon)
			{
				continue;
			}
			if (!Mid)
			{
				Mid = UMaterialInstanceDynamic::Create(Cast<UMaterialInterface>(Res), Image);
				Image->SetBrushFromMaterial(Mid);
			}
			if (Current != Icon)
			{
				Mid->SetTextureParameterValue(TEXT("Texture"), Icon);
				Mid->SetScalarParameterValue(TEXT("IsColor"), 0.f);
			}
		}
	}

	bool FixRoadLinesHotbarIcons(float)
	{
		EnsureVehicleOptionIcon();
		FixOtherCustomiserIcons();
		// Whether a widget class is a hotbar entry, decided once per class (no class-name string per widget per pass).
		static TMap<TWeakObjectPtr<UClass>, bool> GIsHotbarEntry;
		for (TObjectIterator<UUserWidget> It; It; ++It)
		{
			UUserWidget* Entry = *It;
			if (!Entry || Entry->IsTemplate() || !Entry->IsVisible())
			{
				continue;
			}
			UClass* EntryClass = Entry->GetClass();
			const bool* Known = GIsHotbarEntry.Find(EntryClass);
			const bool bEntry = Known ? *Known : GIsHotbarEntry.Add(EntryClass, EntryClass->GetName().Contains(TEXT("HotbarEntry")));
			if (!bEntry)
			{
				continue;
			}
			UFGFactoryCustomizationShortcut* Shortcut = Cast<UFGFactoryCustomizationShortcut>(GetEntryShortcut(Entry));
			TSubclassOf<UFGCustomizationRecipe> Recipe = Shortcut ? Shortcut->GetCustomizationRecipe() : nullptr;
			TSubclassOf<UFGFactoryCustomizationDescriptor> Desc = Recipe ? UFGCustomizationRecipe::GetCustomizationDescriptor(Recipe) : nullptr;
			if (!Desc || !Desc->IsChildOf(URMRoadLineDescriptor::StaticClass()))
			{
				continue;
			}
			UTexture2D* Icon = Shortcut->GetDisplayImage();
			if (!Icon)
			{
				continue;
			}
			TArray<UWidget*> Widgets;
			CollectWidgets(Entry, Widgets);
			for (UWidget* W : Widgets)
			{
				UImage* Image = Cast<UImage>(W);
				UUserWidget* Owner = W->GetTypedOuter<UUserWidget>();
				if (!Image || Image->GetName() != TEXT("mIcon") || !Owner || !Owner->GetClass()->GetName().Contains(TEXT("CustomiserIcon")))
				{
					continue;
				}
				UObject* Res = Image->GetBrush().GetResourceObject();
				UMaterialInstanceDynamic* Mid = Cast<UMaterialInstanceDynamic>(Res);
				if (!Mid)
				{
					UMaterialInterface* Base = Cast<UMaterialInterface>(Res);
					if (!Base)
					{
						continue;
					}
					Mid = UMaterialInstanceDynamic::Create(Base, Image);
					Image->SetBrushFromMaterial(Mid);
				}
				UTexture* Current = nullptr;
				Mid->GetTextureParameterValue(FHashedMaterialParameterInfo(TEXT("Texture")), Current);
				float IsColor = 1.f;
				Mid->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("IsColor")), IsColor);
				if (Current != Icon || IsColor != 0.f)
				{
					Mid->SetTextureParameterValue(TEXT("Texture"), Icon);
					Mid->SetScalarParameterValue(TEXT("IsColor"), 0.f);
				}
			}
		}
		return true;
	}
}

namespace
{
	/**
	 * Road Lines options are material-type options that no building maps to, so the paint gun's own
	 * check flags every target as "Invalid customization target!". Our hint shows the real state, so
	 * the game's message is dropped while a Road Lines option is selected.
	 */
	void ClearPaintDisqualifiers(UFGBuildGunStatePaint* State)
	{
		static FArrayProperty* Prop = FindFProperty<FArrayProperty>(UFGBuildGunStatePaint::StaticClass(), TEXT("mConstructDisqualifiers"));
		if (!State || !Prop)
		{
			return;
		}
		FScriptArrayHelper Array(Prop, Prop->ContainerPtrToValuePtr<void>(State));
		if (Array.Num() > 0)
		{
			Array.EmptyValues();
		}
	}
}

namespace
{
	/** While a marking is selected in the paint gun the mouse wheel picks the arrow / digit instead of anything else. */
	/** Paint recipe to go to once the build gun is in hand (a marking sampled with something else in hand). */
	TSubclassOf<UFGCustomizationRecipe> GSamplePendingRecipe;
	int32 GSamplePendingFrames = 0;

	/**
	 * Issue #13 (1.6.1): the selection above is kept in plain statics, which the garbage collector does not see. When a
	 * save is loaded from a running game the old world goes, the descriptor classes can be freed, and the every-frame
	 * tickers (IsAnyActive) then read a dead class: a crash 0.3 s after the load. A selection belongs to its world, so
	 * it is dropped when a game world is cleaned up (before the garbage collection that frees them).
	 */
	void ForgetSelection(UWorld* World, bool, bool)
	{
		if (World && World->WorldType != EWorldType::Game && World->WorldType != EWorldType::PIE)
		{
			return; // a preview world (the blueprint designer): the game world and its selection stay
		}
		GActiveSides = nullptr;
		GActiveLanes = nullptr;
		GActiveMarking = nullptr;
		GMarkingVariant = 0;
		GSampledMarking = nullptr;
		GSampledVariant = 0;
		GSampledText.Reset();
		GOpenTextBoxPending = false;
		GSamplePendingRecipe = nullptr;
		GSamplePendingFrames = 0;
	}

	/**
	 * Middle click on a lane marking: picks that marking (same arrow / digit / vehicle) in the customizer,
	 * ready to paint another, like middle click on a building picks it in the build gun. True when the
	 * click was on a marking (the game's own sample is then skipped: it would pick the hidden marking tool).
	 */
	bool TrySampleMarking(APlayerController* PC)
	{
		AFGCharacterPlayer* Player = PC ? Cast<AFGCharacterPlayer>(PC->GetPawn()) : nullptr;
		AFGBuildGun* Gun = Player ? Player->GetBuildGun() : nullptr;
		// Only with the build gun out (build, dismantle or paint), like the game's own sample.
		if (!Gun || !PC->IsLocalController() || PC->ShouldShowMouseCursor())
		{
			return false;
		}
		FVector Eye;
		FRotator View;
		PC->GetPlayerViewPoint(Eye, View);
		FCollisionQueryParams Params(SCENE_QUERY_STAT(RMMarkingSample), true, Player);
		FHitResult Hit;
		if (!PC->GetWorld()->LineTraceSingleByChannel(Hit, Eye, Eye + View.Vector() * Gun->GetBuildGunRange(), ECC_Visibility, Params))
		{
			return false;
		}
		const ARMBuildableMarking* Marking = Cast<ARMBuildableMarking>(Hit.GetActor());
		if (!Marking)
		{
			return false;
		}
		// The build gun in hand (build, dismantle or paint), or something else: then it is taken out, like the
		// game's own sample does for buildings (its sample of a marking would show "N/A": the marking's hidden
		// build recipe is locked).
		const bool bGunInHand = Gun->IsEquipped() && Player->GetEquipmentInSlot(EEquipmentSlot::ES_ARMS) == Gun;
		// The customizer option that paints this kind of marking, and its recipe.
		TSubclassOf<URMRoadLineDescriptor> Option;
		for (TObjectIterator<UClass> It; It && !Option; ++It)
		{
			if (It->IsChildOf(URMRoadLineDescriptor::StaticClass()) && !It->HasAnyClassFlags(CLASS_Abstract))
			{
				const URMRoadLineDescriptor* D = It->GetDefaultObject<URMRoadLineDescriptor>();
				if (D && D->mIsMarking && D->mMarkingClass && Marking->IsA(D->mMarkingClass))
				{
					Option = *It;
				}
			}
		}
		TSubclassOf<UFGCustomizationRecipe> Recipe;
		for (TObjectIterator<UClass> It; Option && It && !Recipe; ++It)
		{
			if (It->IsChildOf(UFGCustomizationRecipe::StaticClass()) && !It->HasAnyClassFlags(CLASS_Abstract)
				&& UFGCustomizationRecipe::GetCustomizationDescriptor(TSubclassOf<UFGCustomizationRecipe>(*It)) == Option.Get())
			{
				Recipe = *It;
			}
		}
		if (!Recipe)
		{
			UE_LOG(LogRoadMaker, Verbose, TEXT("Marking sample: no customizer option for %s (option %s)"), *Marking->GetClass()->GetName(),
				Option ? *Option->GetName() : TEXT("none"));
			return false;
		}
		GSampledMarking = Option;
		GSampledVariant = Marking->GetVariant();
		GSampledText = Marking->GetText();
		if (GActiveMarking == Option)
		{
			GMarkingVariant = GSampledVariant;
			if (IsTextOption(Option->GetDefaultObject<URMRoadLineDescriptor>()))
			{
				RMLaneText::SetToolText(GSampledText);
			}
		}
		if (bGunInHand)
		{
			Gun->GotoPaintState(Recipe);
		}
		else
		{
			// Out with the build gun in its paint state; the recipe once it is in hand (see TickSamplePending).
			Player->ToggleBuildGunPaint();
			GSamplePendingRecipe = Recipe;
			GSamplePendingFrames = 120;
		}
		UE_LOG(LogRoadMaker, Verbose, TEXT("Marking sample: %s on %s, variant %d, recipe %s, build gun %s"), *Option->GetName(),
			*Marking->GetClass()->GetName(), GSampledVariant, *Recipe->GetName(), bGunInHand ? TEXT("in hand") : TEXT("taken out"));
		return true;
	}

	/** Each frame while a sample waits for the build gun to come out. */
	void TickSamplePending(APlayerController* PC)
	{
		if (GSamplePendingFrames <= 0)
		{
			return;
		}
		--GSamplePendingFrames;
		AFGCharacterPlayer* Player = PC ? Cast<AFGCharacterPlayer>(PC->GetPawn()) : nullptr;
		AFGBuildGun* Gun = Player ? Player->GetBuildGun() : nullptr;
		if (Gun && GSamplePendingRecipe && Gun->IsEquipped() && Player->GetEquipmentInSlot(EEquipmentSlot::ES_ARMS) == Gun)
		{
			Gun->GotoPaintState(GSamplePendingRecipe);
			GSamplePendingRecipe = nullptr;
			GSamplePendingFrames = 0;
		}
	}

	APlayerController* GameWorldPlayer()
	{
		if (GEngine)
		{
			for (const FWorldContext& Context : GEngine->GetWorldContexts())
			{
				if (Context.WorldType == EWorldType::Game && Context.World())
				{
					return Context.World()->GetFirstPlayerController();
				}
			}
		}
		return nullptr;
	}

	/**
	 * Whether a key is bound to the game's "Sample" action (middle mouse by default, rebindable in Options >
	 * Controls). The game's sample actions are found once by name; their keys are read again every 2 s.
	 */
	bool IsSampleKey(APlayerController* PC, const FKey& Key)
	{
		static TArray<TWeakObjectPtr<UInputAction>> Actions;
		static int32 Searches = 0;
		static TArray<FKey> Keys;
		static double NextRead = 0.0;
		const double Now = FPlatformTime::Seconds();
		// Looked for again while none is found (they load with the player's input, not in the main menu).
		if (Actions.Num() == 0 && Now >= NextRead && Searches < 30)
		{
			++Searches;
			TArray<FString> Names;
			for (TObjectIterator<UInputAction> It; It; ++It)
			{
				const FString Name = It->GetName();
				if (!It->HasAnyFlags(RF_ClassDefaultObject) && Name.Contains(TEXT("Sample")) && !Name.Contains(TEXT("Gamepad"))
					&& !Name.Contains(TEXT("Hotbar")))
				{
					Actions.Add(*It);
					Names.Add(Name);
				}
			}
			if (Names.Num() > 0 || Searches == 1)
			{
				UE_LOG(LogRoadMaker, Verbose, TEXT("Marking sample: game sample actions: %s"), Names.Num() ? *FString::Join(Names, TEXT(", ")) : TEXT("none yet (middle mouse)"));
			}
		}
		if (Now >= NextRead)
		{
			NextRead = Now + 2.0;
			Keys.Reset();
			ULocalPlayer* LP = PC ? PC->GetLocalPlayer() : nullptr;
			UEnhancedInputLocalPlayerSubsystem* Input = LP ? LP->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>() : nullptr;
			for (const TWeakObjectPtr<UInputAction>& Action : Actions)
			{
				if (Input && Action.IsValid())
				{
					for (const FKey& K : Input->QueryKeysMappedToAction(Action.Get()))
					{
						if (!K.IsGamepadKey())
						{
							Keys.AddUnique(K);
						}
					}
				}
			}
			if (Keys.Num() == 0)
			{
				Keys.Add(EKeys::MiddleMouseButton); // nothing found (the action not loaded or not mapped right now)
			}
		}
		return Keys.Contains(Key);
	}

	class FMarkingWheel : public IInputProcessor
	{
	public:
		virtual void Tick(const float, FSlateApplication&, TSharedRef<ICursor>) override
		{
			if (GSamplePendingFrames > 0)
			{
				TickSamplePending(GameWorldPlayer());
			}
		}
		/**
		 * The game's Sample key (middle click by default): a lane marking aimed at is picked in the customizer
		 * (the game's sample never sees it). Mouse buttons and keyboard keys both, as bound in Options.
		 */
		virtual bool HandleMouseButtonDownEvent(FSlateApplication&, const FPointerEvent& MouseEvent) override
		{
			return OnSampleKey(MouseEvent.GetEffectingButton());
		}
		virtual bool HandleKeyDownEvent(FSlateApplication&, const FKeyEvent& KeyEvent) override
		{
			if (!KeyEvent.IsRepeat() && KeyEvent.GetKey() == EKeys::R && OnTextKey())
			{
				return true;
			}
			return !KeyEvent.IsRepeat() && OnSampleKey(KeyEvent.GetKey());
		}
	private:
		/** R with Lane Text in hand (markings have no build modes): its text box again. */
		static bool OnTextKey()
		{
			APlayerController* PC = GameWorldPlayer();
			if (!PC || !IsTextOption(MarkingOption()) || RMLaneText::IsTextBoxOpen() || PC->ShouldShowMouseCursor()
				|| !RMRoadLinePaint::IsPaintStateActive(PC))
			{
				return false;
			}
			GOpenTextBoxPending = true;
			return true;
		}

		static bool OnSampleKey(const FKey& Key)
		{
			APlayerController* PC = GameWorldPlayer();
			if (!PC || !IsSampleKey(PC, Key))
			{
				return false;
			}
			NoteSampledPiece(PC); // a road / walking path: its look and lines for the new hologram
			return TrySampleMarking(PC);
		}

		/** The road piece under the crosshair, noted for the hologram the game's sample makes. */
		static void NoteSampledPiece(APlayerController* PC)
		{
			if (PC->ShouldShowMouseCursor() || !PC->GetPawn())
			{
				return;
			}
			FVector Eye;
			FRotator View;
			PC->GetPlayerViewPoint(Eye, View);
			FCollisionQueryParams Params(SCENE_QUERY_STAT(RMPieceSample), true, PC->GetPawn());
			FHitResult Hit;
			if (PC->GetWorld()->LineTraceSingleByChannel(Hit, Eye, Eye + View.Vector() * 10000.f, ECC_Visibility, Params))
			{
				RMRoadSample::Note(Cast<ARMBuildableRoad>(Hit.GetActor()));
				RMRoadSample::NoteSignWall(Cast<ARMBuildableSignWall>(Hit.GetActor())); // its design for the next sign wall
			}
		}
	public:
		virtual bool HandleMouseWheelOrGestureEvent(FSlateApplication&, const FPointerEvent& WheelEvent, const FPointerEvent*) override
		{
			if (!GActiveMarking || WheelEvent.GetWheelDelta() == 0.f || !GEngine)
			{
				return false;
			}
			APlayerController* PC = nullptr;
			for (const FWorldContext& Context : GEngine->GetWorldContexts())
			{
				if (Context.WorldType == EWorldType::Game && Context.World())
				{
					PC = Context.World()->GetFirstPlayerController();
					break;
				}
			}
			if (!RMRoadLinePaint::IsPaintStateActive(PC))
			{
				return false; // in the customizer menu or another state: the game keeps the wheel
			}
			const int32 Count = FMath::Max(MarkingVariantCount(), 1);
			GMarkingVariant = ((GMarkingVariant + (WheelEvent.GetWheelDelta() > 0.f ? 1 : -1)) % Count + Count) % Count;
			return true;
		}
	};
}

void RMRoadLinePaint::InstallHooks()
{
	FWorldDelegates::OnWorldCleanup.AddStatic(&ForgetSelection); // issue #13
	// The wheel: registered once Slate is up.
	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([](float)
	{
		if (!FSlateApplication::IsInitialized())
		{
			return !IsRunningDedicatedServer();
		}
		FSlateApplication::Get().RegisterInputPreProcessor(MakeShared<FMarkingWheel>());
		return false;
	}), 1.0f);
	SUBSCRIBE_METHOD_VIRTUAL_AFTER(UFGBuildGunStatePaint::TickState_Implementation, GetMutableDefault<UFGBuildGunStatePaint>(),
		[](UFGBuildGunStatePaint* State, float DeltaTime)
		{
			if (IsAnyActive())
			{
				ClearPaintDisqualifiers(State);
			}
		});

	// Road Lines tiles in the customizer menu: put our icons in, ten times a second while it is open.
	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&FixCustomizerIcons), 0.1f);

	// Road Lines shortcuts on the hotbar: their picture (the game leaves it as a blank swatch).
	// Once a second is enough: a newly bound shortcut is handled by the every-frame burst below (issue #3).
	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&FixRoadLinesHotbarIcons), 1.0f);
	// The Quick Switch radial menu (E) of Road Lines options: every frame while a Road Lines option is in hand (the only
	// time it shows ours), so its icons are there as it opens (once a second took up to a second, 2026-11-22).
	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([](float)
		{
			if (RMRoadLinePaint::IsAnyActive())
			{
				FixOtherCustomiserIcons();
			}
			return true;
		}));
	// Right after a shortcut is bound, check every frame for a moment, so the blank swatch is not seen.
	static int32 GHotbarFastFrames = 0;
	SUBSCRIBE_METHOD_AFTER(UFGFactoryCustomizationShortcut::SetCustomizationRecipe,
		[](UFGFactoryCustomizationShortcut*, TSubclassOf<UFGCustomizationRecipe>, bool)
		{
			GHotbarFastFrames = 30;
		});
	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([](float DeltaTime)
		{
			if (GHotbarFastFrames > 0)
			{
				--GHotbarFastFrames;
				FixRoadLinesHotbarIcons(DeltaTime);
			}
			return true;
		}));

	SUBSCRIBE_METHOD_AFTER(UFGBuildGunStatePaint::SetActiveCustomization,
		[](UFGBuildGunStatePaint* State, TSubclassOf<UFGFactoryCustomizationDescriptor> Desc)
		{
			OnCustomizationPicked(State, Desc);
		});

	SUBSCRIBE_METHOD_AFTER(UFGBuildGunStatePaint::SetActiveRecipe,
		[](UFGBuildGunStatePaint* State, TSubclassOf<UFGCustomizationRecipe> Recipe)
		{
			if (Recipe)
			{
				OnCustomizationPicked(State, UFGCustomizationRecipe::GetCustomizationDescriptor(Recipe));
			}
		});

	SUBSCRIBE_METHOD_AFTER(UFGBuildGunStatePaint::ClearAllCustomizations, [](UFGBuildGunStatePaint* State)
	{
		GActiveSides = nullptr;
		GActiveLanes = nullptr;
		GActiveMarking = nullptr;
	});

	SUBSCRIBE_METHOD_AFTER(UFGBuildGunStatePaint::RemoveCustomization,
		[](UFGBuildGunStatePaint* State, TSubclassOf<UFGFactoryCustomizationDescriptor> Desc)
		{
			if (Desc == GActiveSides.Get())
			{
				GActiveSides = nullptr;
			}
			if (Desc == GActiveLanes.Get())
			{
				GActiveLanes = nullptr;
			}
			if (Desc == GActiveMarking.Get())
			{
				GActiveMarking = nullptr;
			}
		});

	// Fire with a Road Lines option selected: apply it to the aimed road instead of painting.
	SUBSCRIBE_METHOD(AFGBuildGun::OnPrimaryFirePressed, [](auto& Scope, AFGBuildGun* Gun)
	{
		if (!IsAnyActive() || !Gun || !Cast<UFGBuildGunStatePaint>(Gun->GetCurrentState()))
		{
			return;
		}
		Scope.Cancel();
		APawn* Pawn = Cast<APawn>(Gun->GetOwner());
		APlayerController* PC = Pawn ? Cast<APlayerController>(Pawn->GetController()) : nullptr;
		if (GActiveMarking)
		{
			ARMBuildableRoad* Road = nullptr;
			AActor* Actor = nullptr;
			FVector Aim;
			FVector Look;
			if (!TraceAim(PC, Road, Actor, Aim, Look) || !Road)
			{
				return; // the hint says "Aim at a road"
			}
			const URMRoadLineDescriptor* D = MarkingOption();
			const FString Text = IsTextOption(D) ? RMLaneText::GetToolText() : FString();
			if (IsTextOption(D) && Text.IsEmpty())
			{
				GOpenTextBoxPending = true; // nothing to paint yet: write it first
				return;
			}
			if (Road->HasAuthority())
			{
				ARMBuildableMarking::SpawnOn(D->mMarkingClass, D->mMarkingRecipe, Road, static_cast<uint8>(GMarkingVariant), D->mMarkingSize, Aim, Look,
					nullptr, -1, Text);
			}
			else if (URMRemoteCallObject* RCO = URMRemoteCallObject::Get(PC))
			{
				RCO->ServerPaintMarking(GActiveMarking, Road, GMarkingVariant, Aim, Look, Text);
			}
			return;
		}
		AActor* Target = TraceTarget(PC);
		if (!CanApplyTo(Target))
		{
			return; // the hint already says what is wrong
		}
		if (Target->HasAuthority())
		{
			ApplyToTarget(Target, GActiveSides, GActiveLanes);
		}
		else if (URMRemoteCallObject* RCO = URMRemoteCallObject::Get(PC))
		{
			// Multiplayer client: only the server may change the road.
			RCO->ServerApplyRoadLines(Target, GActiveSides, GActiveLanes);
		}
		else
		{
			UE_LOG(LogRoadMaker, Warning, TEXT("Road Lines: no remote call object, cannot apply as a client"));
		}
	});
}

#else

void RMRoadLinePaint::InstallHooks() {}

#endif
