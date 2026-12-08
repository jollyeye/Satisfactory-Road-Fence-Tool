#include "Holograms/RMCurvedBeamHologram.h"
#include "Buildables/RMBuildableCurvedBeam.h"
#include "Holograms/RMDisqualifiers.h"
#include "Holograms/RMHologramLook.h"
#include "RoadMakerModule.h"
#include "UI/RMScreenHint.h"
#include "ProceduralMeshComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "GameFramework/PlayerController.h"
#include "Engine/World.h"
#include "HAL/PlatformTime.h"
#include "Math/RotationMatrix.h"
#include "Net/UnrealNetwork.h"

namespace RMCurvedBeamTool
{
	/** Length of the beam shown before the first click (cm): straight out of the aimed surface. */
	constexpr float StubLength = 200.f;
}

ARMCurvedBeamHologram::ARMCurvedBeamHologram()
{
	mPreviewMesh = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("PreviewMesh"));
	if (RootComponent)
	{
		mPreviewMesh->SetupAttachment(RootComponent);
	}
	else
	{
		SetRootComponent(mPreviewMesh);
	}
	mPreviewMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	mPreviewMesh->SetCastShadow(false);
	mCanLockHologram = false;
	mCanNudgeHologram = false;
}

void ARMCurvedBeamHologram::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ARMCurvedBeamHologram, mStep);
	DOREPLIFETIME(ARMCurvedBeamHologram, mEnd);
	DOREPLIFETIME(ARMCurvedBeamHologram, mControl1);
	DOREPLIFETIME(ARMCurvedBeamHologram, mControl2);
	DOREPLIFETIME(ARMCurvedBeamHologram, mEndUp);
}

void ARMCurvedBeamHologram::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	RMScreenHint::Hide();
	Super::EndPlay(EndPlayReason);
}

TSubclassOf<ARMBuildableCurvedBeam> ARMCurvedBeamHologram::GetBeamClass() const
{
	UClass* Build = GetBuildClass();
	return Build && Build->IsChildOf(ARMBuildableCurvedBeam::StaticClass()) ? Build : nullptr;
}

int32 ARMCurvedBeamHologram::GetBaseCostMultiplier() const
{
	return ARMBuildableCurvedBeam::CostUnits(ARMBuildableCurvedBeam::CurveLength(mEnd, mControl1, mControl2));
}

FVector ARMCurvedBeamHologram::DefaultUp(const FVector& Normal) const
{
	if (FMath::Abs(Normal.Z) < 0.95f)
	{
		return (FVector::UpVector - Normal * Normal.Z).GetSafeNormal(); // on a wall: the beam's up is up
	}
	// On a floor or ceiling: the view direction (so the beam is square to where the player looks).
	FVector View = FVector::ForwardVector;
	if (APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr)
	{
		if (PC->PlayerCameraManager)
		{
			View = PC->PlayerCameraManager->GetCameraRotation().Vector();
		}
	}
	const FVector Flat = View - Normal * FVector::DotProduct(View, Normal);
	return Flat.SizeSquared() > 1e-4f ? Flat.GetSafeNormal() : FVector::ForwardVector;
}

void ARMCurvedBeamHologram::SetHologramLocationAndRotation(const FHitResult& hitResult)
{
	if (!hitResult.bBlockingHit)
	{
		mHasEnd = false;
		RebuildPreview();
		UpdateHint();
		return;
	}
	const FVector Normal = hitResult.ImpactNormal.GetSafeNormal();
	const float Scroll = static_cast<float>(GetScrollRotateValue() - mScrollAtStepStart);
	if (mStep == 0)
	{
		// The base: on the aimed surface, the beam leaving straight out of it; scroll turns it about that line.
		const FVector Up = DefaultUp(Normal).RotateAngleAxis(Scroll, Normal);
		SetActorLocationAndRotation(hitResult.ImpactPoint, FRotationMatrix::MakeFromXZ(Normal, Up).Rotator());
		mEnd = FVector(RMCurvedBeamTool::StubLength, 0.f, 0.f);
		mControl1 = mEnd / 3.f;
		mControl2 = mEnd * (2.f / 3.f);
		mEndUp = FVector::UpVector;
		mLength = RMCurvedBeamTool::StubLength;
		mTwistDegrees = 0.f;
		mHasEnd = true;
	}
	else
	{
		// The end: arriving straight into the aimed surface. Its up before scrolling is the base's up carried along
		// the curve (no twist); scroll turns it, and the beam twists the shortest way round to it.
		const FTransform& T = GetActorTransform();
		mEnd = T.InverseTransformPosition(hitResult.ImpactPoint);
		const FVector EndDir = T.InverseTransformVectorNoScale(-Normal);
		ARMBuildableCurvedBeam::ControlPoints(mEnd, EndDir, mControl1, mControl2);
		TArray<FRMFrame> Untwisted;
		ARMBuildableCurvedBeam::SampleFrames(mEnd, mControl1, mControl2, FVector::ZeroVector, Untwisted, 100.f);
		const FRMFrame& Last = Untwisted.Last();
		mEndUp = Last.Up.RotateAngleAxis(Scroll, Last.Fwd);
		// The twist shown: the scroll, the shortest way round (what SampleFrames builds).
		mTwistDegrees = FRotator::NormalizeAxis(Scroll);
		mLength = Last.Dist;
		mHasEnd = mLength >= ARMBuildableCurvedBeam::MinLength && mLength <= ARMBuildableCurvedBeam::MaxLength;
	}
	RebuildPreview();
	UpdateHint();
}

bool ARMCurvedBeamHologram::DoMultiStepPlacement(bool isInputFromARelease)
{
	// One action per click, even if the game reports the click twice (press and release).
	const double Now = FPlatformTime::Seconds();
	if (Now - mLastClickTime < 0.25)
	{
		return false;
	}
	mLastClickTime = Now;
	if (mStep == 0)
	{
		if (mHasEnd)
		{
			mStep = 1;
			mScrollAtStepStart = GetScrollRotateValue();
		}
		return false;
	}
	return mHasEnd;
}

void ARMCurvedBeamHologram::CheckValidPlacement()
{
	// No Super call on purpose (see the gantry): the beam goes from surface to surface, anything in between is fine.
	if (mStep == 1 && mLength < ARMBuildableCurvedBeam::MinLength)
	{
		AddConstructDisqualifier(URMCD_TooShort::StaticClass());
	}
	else if (mStep == 1 && mLength > ARMBuildableCurvedBeam::MaxLength)
	{
		AddConstructDisqualifier(URMCD_BeamTooLong::StaticClass());
	}
}

void ARMCurvedBeamHologram::UpdateHint()
{
	if (mStep == 0)
	{
		RMScreenHint::Show(GetWorld(), NSLOCTEXT("RoadMaker", "CurvedBeamBaseHint", "Curved Beam: click a surface for the base (scroll turns the base)"));
	}
	else if (mLength > ARMBuildableCurvedBeam::MaxLength)
	{
		RMScreenHint::Show(GetWorld(), FText::Format(NSLOCTEXT("RoadMaker", "CurvedBeamTooLongHint", "Curved Beam: too long ({0} m, at most {1} m)"),
			FText::AsNumber(FMath::RoundToInt(mLength / 100.f)), FText::AsNumber(FMath::RoundToInt(ARMBuildableCurvedBeam::MaxLength / 100.f))), true);
	}
	else
	{
		RMScreenHint::Show(GetWorld(), FText::Format(NSLOCTEXT("RoadMaker", "CurvedBeamEndHint", "Curved Beam: click a surface for the end (scroll turns the end). {0} m long, twist {1} degrees"),
			FText::AsNumber(FMath::RoundToInt(mLength / 100.f)), FText::AsNumber(FMath::RoundToInt(mTwistDegrees))));
	}
}

void ARMCurvedBeamHologram::ConfigureActor(AFGBuildable* inBuildable) const
{
	Super::ConfigureActor(inBuildable);
	if (ARMBuildableCurvedBeam* Beam = Cast<ARMBuildableCurvedBeam>(inBuildable))
	{
		Beam->SetShape(mEnd, mControl1, mControl2, mEndUp);
		Beam->SetCostMultiplier(GetBaseCostMultiplier());
	}
}

AActor* ARMCurvedBeamHologram::Construct(TArray<AActor*>& out_children, FNetConstructionID constructionID)
{
	AActor* Built = Super::Construct(out_children, constructionID);
	if (Built)
	{
		mStep = 0; // the next beam starts over
		mScrollAtStepStart = GetScrollRotateValue();
	}
	return Built;
}

void ARMCurvedBeamHologram::RebuildPreview()
{
	if (mShownEnd.Equals(mEnd, 0.5f) && mShownControl1.Equals(mControl1, 0.5f) && mShownControl2.Equals(mControl2, 0.5f)
		&& mShownEndUp.Equals(mEndUp, 0.001f))
	{
		return;
	}
	mShownEnd = mEnd;
	mShownControl1 = mControl1;
	mShownControl2 = mControl2;
	mShownEndUp = mEndUp;
	const FRMGameBeamMesh& Beam = ARMBuildableCurvedBeam::GetGameBeamMesh(GetBeamClass());
	TArray<FRMFrame> Frames;
	ARMBuildableCurvedBeam::SampleFrames(mEnd, mControl1, mControl2, mEndUp, Frames);
	FRMMesh Mesh;
	ARMBuildableCurvedBeam::BuildMesh(Beam, Frames, Mesh);
	mPreviewMesh->ClearAllMeshSections();
	Mesh.ApplyToSection(mPreviewMesh, 0, false);
	UpdateHologramLook();
}

void ARMCurvedBeamHologram::SetMaterialState(EHologramMaterialState state)
{
	Super::SetMaterialState(state);
	UpdateHologramLook();
}

void ARMCurvedBeamHologram::UpdateHologramLook()
{
	if (mPreviewMesh->GetNumSections() == 0)
	{
		return;
	}
	// The beam's own material (with the paint) and the game's outline, like the gantry; red when it can't be built.
	const uint8 Stencil = GetStencilForHologramMaterialState(mPlacementMaterialState);
	UMaterialInterface* Material = ARMBuildableCurvedBeam::GetGameBeamMesh(GetBeamClass()).Material;
	if (mPlacementMaterialState == EHologramMaterialState::HMS_ERROR && mInvalidPlacementMaterial)
	{
		Material = mInvalidPlacementMaterial;
	}
	RMHologramLook::Apply(mPreviewMesh, Material ? Material : mValidPlacementMaterial.Get(), Stencil);
}
