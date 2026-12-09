#include "Holograms/RMCurvedBeamHologram.h"
#include "Buildables/RMBuildableCurvedBeam.h"
#include "Holograms/RMDisqualifiers.h"
#include "Holograms/RMBeamSnap.h"
#include "Holograms/RMBeamFollow.h"
#include "Hologram/FGHologramBuildModeDescriptor.h"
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
#include "Equipment/FGBuildGunBuild.h"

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
	mCanLockHologram = true; // H locks the end where it is; the nudge keys then move it (NudgeHologram)
	mCanNudgeHologram = true;
}

void ARMCurvedBeamHologram::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ARMCurvedBeamHologram, mStep);
	DOREPLIFETIME(ARMCurvedBeamHologram, mEnd);
	DOREPLIFETIME(ARMCurvedBeamHologram, mControl1);
	DOREPLIFETIME(ARMCurvedBeamHologram, mControl2);
	DOREPLIFETIME(ARMCurvedBeamHologram, mEndUp);
	DOREPLIFETIME(ARMCurvedBeamHologram, mPathPoints);
	DOREPLIFETIME(ARMCurvedBeamHologram, mPathUps);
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
	if (IsFollowMode() && mPathPoints.Num() >= 2)
	{
		TArray<FRMFrame> Frames;
		ARMBuildableCurvedBeam::SamplePathFrames(mPathPoints, mPathUps, Frames, 100.f);
		return ARMBuildableCurvedBeam::CostUnits(Frames.Num() > 0 ? Frames.Last().Dist : 0.f);
	}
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

bool ARMCurvedBeamHologram::IsValidHitResult(const FHitResult& hitResult) const
{
	// Any surface: the game's own rule refuses some (walls), which hid the beam.
	return hitResult.bBlockingHit;
}

void ARMCurvedBeamHologram::SetHologramLocationAndRotation(const FHitResult& hitResult)
{
	if (IsHologramLocked())
	{
		Place(); // locked (H): stays where it is, only the nudge and the scroll move it
		return;
	}
	if (IsFollowMode())
	{
		FRMBeamCourse Course;
		RMBeamFollow::Find(GetWorld(), hitResult, ARMBuildableCurvedBeam::MaxLength, Course);
		mCoursePoints = MoveTemp(Course.Points);
		mCourseUps = MoveTemp(Course.Ups);
		mCourseRights = MoveTemp(Course.Rights);
		mNudge = FVector::ZeroVector;
		PlaceFollow();
		return;
	}
	if (!hitResult.bBlockingHit)
	{
		mHasEnd = false;
		RebuildPreview();
		UpdateHint();
		return;
	}
	// Where the end goes: a snap point (beam ends, grids on foundations and walls, road ends...), else as aimed.
	FRMBeamSnap Snap;
	mSnapped = RMBeamSnap::Find(GetWorld(), hitResult, Snap);
	mAimPoint = mSnapped ? Snap.Location : FVector(hitResult.ImpactPoint);
	mAimNormal = mSnapped ? Snap.Normal.GetSafeNormal() : hitResult.ImpactNormal.GetSafeNormal();
	mAimUp = mSnapped ? Snap.Up : FVector::ZeroVector;
	mAimExactUp = mSnapped && Snap.bExactUp;
	mNudge = FVector::ZeroVector;
	Place();
}

bool ARMCurvedBeamHologram::IsFollowMode() const
{
	return mBuildModeFollow && IsCurrentBuildMode(mBuildModeFollow);
}

void ARMCurvedBeamHologram::GetSupportedBuildModes_Implementation(TArray<TSubclassOf<UFGBuildGunModeDescriptor>>& out_buildmodes) const
{
	Super::GetSupportedBuildModes_Implementation(out_buildmodes); // the default: two clicks
	if (mBuildModeFollow)
	{
		out_buildmodes.AddUnique(TSubclassOf<UFGBuildGunModeDescriptor>(mBuildModeFollow.Get()));
	}
}

void ARMCurvedBeamHologram::OnBuildModeChanged(TSubclassOf<UFGHologramBuildModeDescriptor> buildMode)
{
	Super::OnBuildModeChanged(buildMode);
	// Either mode starts over (no half-placed base carried into Follow the Curve, or back).
	mStep = 0;
	mNudge = FVector::ZeroVector;
	mScrollAtStepStart = GetScrollRotateValue();
	mCoursePoints.Reset();
	mPathPoints.Reset();
	mPathUps.Reset();
	mShownEnd = FVector(-1.f);
	mShownPathKey = 0;
	if (IsHologramLocked())
	{
		LockHologramPosition(false);
	}
}

void ARMCurvedBeamHologram::PlaceFollow()
{
	mPathPoints.Reset();
	mPathUps.Reset();
	mSnapped = false;
	mTwistDegrees = 0.f;
	if (mCoursePoints.Num() < 2)
	{
		mHasEnd = false;
		mLength = 0.f;
		RebuildPreview();
		UpdateHint();
		return;
	}
	// The nudge: sideways (along each point's right) and up / down (its up); forward does nothing here. Scroll rolls
	// the beam about its own centre line (every point's up turned the same about the course's direction there).
	const float Roll = static_cast<float>(GetScrollRotateValue() - mScrollAtStepStart);
	const int32 N = mCoursePoints.Num();
	TArray<FVector> World, Ups;
	for (int32 I = 0; I < N; ++I)
	{
		World.Add(mCoursePoints[I] + mCourseRights[I] * mNudge.Y + mCourseUps[I] * mNudge.Z);
		const FVector Along = (mCoursePoints[FMath::Min(I + 1, N - 1)] - mCoursePoints[FMath::Max(I - 1, 0)]).GetSafeNormal();
		Ups.Add(Along.IsNearlyZero() ? mCourseUps[I] : mCourseUps[I].RotateAngleAxis(Roll, Along));
	}
	const FVector Fwd0 = (World[1] - World[0]).GetSafeNormal();
	SetActorLocationAndRotation(World[0], FRotationMatrix::MakeFromXZ(Fwd0, Ups[0]).Rotator());
	const FTransform& T = GetActorTransform();
	for (int32 I = 0; I < N; ++I)
	{
		mPathPoints.Add(T.InverseTransformPosition(World[I]));
		mPathUps.Add(T.InverseTransformVectorNoScale(Ups[I]));
	}
	TArray<FRMFrame> Frames;
	ARMBuildableCurvedBeam::SamplePathFrames(mPathPoints, mPathUps, Frames, 100.f);
	mLength = Frames.Num() > 0 ? Frames.Last().Dist : 0.f;
	mHasEnd = mLength >= ARMBuildableCurvedBeam::MinLength && mLength <= ARMBuildableCurvedBeam::MaxLength + 100.f;
	RebuildPreview();
	UpdateHint();
}

void ARMCurvedBeamHologram::Place()
{
	if (IsFollowMode())
	{
		PlaceFollow();
		return;
	}
	const FVector Normal = mAimNormal;
	const float Scroll = static_cast<float>(GetScrollRotateValue() - mScrollAtStepStart);
	// The up an end has before scrolling: another beam's own (continuing it), the grid's axis nearest Want, or Want.
	auto BaseUp = [&](const FVector& Want)
	{
		const FVector W = (Want - Normal * FVector::DotProduct(Want, Normal)).GetSafeNormal();
		if (mAimUp.IsNearlyZero())
		{
			return W.IsNearlyZero() ? DefaultUp(Normal) : W;
		}
		const FVector U = (mAimUp - Normal * FVector::DotProduct(mAimUp, Normal)).GetSafeNormal();
		return mAimExactUp || W.IsNearlyZero() ? U : RMBeamSnap::NearestQuarter(U, Normal, W);
	};
	// The nudge (locked with H): along the surface by the end's own turn (X along its up, Y to its right), Z out of the
	// surface (up) or into it (down).
	auto Nudged = [&](const FVector& Up)
	{
		const FVector Right = FVector::CrossProduct(Up, Normal).GetSafeNormal();
		return mAimPoint + Up * mNudge.X + Right * mNudge.Y + Normal * mNudge.Z;
	};
	if (mStep == 0)
	{
		// The base: on the surface, the beam leaving straight out of it; scroll turns it about that line.
		const FVector Up = BaseUp(DefaultUp(Normal)).RotateAngleAxis(Scroll, Normal);
		SetActorLocationAndRotation(Nudged(Up), FRotationMatrix::MakeFromXZ(Normal, Up).Rotator());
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
		// The end: arriving straight into the surface. Its up before scrolling: the base's up carried along the curve
		// (no twist), or on a snap point the grid's axis nearest that (another beam's end: its own); scroll turns it,
		// and the beam twists the shortest way round to it. The carried up is taken at the aimed point (the nudge only
		// moves the end along its own axes).
		const FTransform& T = GetActorTransform();
		const FVector EndDir = T.InverseTransformVectorNoScale(-Normal);
		FVector C1, C2;
		const FVector AimLocal = T.InverseTransformPosition(mAimPoint);
		ARMBuildableCurvedBeam::ControlPoints(AimLocal, EndDir, C1, C2);
		TArray<FRMFrame> Untwisted;
		ARMBuildableCurvedBeam::SampleFrames(AimLocal, C1, C2, FVector::ZeroVector, Untwisted, 100.f);
		const FVector UpWorld = BaseUp(T.TransformVectorNoScale(Untwisted.Last().Up)).RotateAngleAxis(Scroll, Normal);
		mEnd = T.InverseTransformPosition(Nudged(UpWorld));
		ARMBuildableCurvedBeam::ControlPoints(mEnd, EndDir, mControl1, mControl2);
		ARMBuildableCurvedBeam::SampleFrames(mEnd, mControl1, mControl2, FVector::ZeroVector, Untwisted, 100.f);
		const FRMFrame& Last = Untwisted.Last();
		mEndUp = T.InverseTransformVectorNoScale(UpWorld);
		// The twist shown: from the carried up to the end's, the shortest way round (what SampleFrames builds).
		const FVector WantUp = (mEndUp - Last.Fwd * FVector::DotProduct(mEndUp, Last.Fwd)).GetSafeNormal();
		mTwistDegrees = FMath::RadiansToDegrees(FMath::Atan2(FVector::DotProduct(FVector::CrossProduct(Last.Up, WantUp), Last.Fwd),
			FVector::DotProduct(Last.Up, WantUp)));
		mLength = Last.Dist;
		mHasEnd = mLength >= ARMBuildableCurvedBeam::MinLength && mLength <= ARMBuildableCurvedBeam::MaxLength;
	}
	RebuildPreview();
	UpdateHint();
}

void ARMCurvedBeamHologram::SetHologramNudgeLocation()
{
	// Our own nudge (Place): the game's would move the whole beam in world space.
	if (IsHologramLocked())
	{
		Place();
	}
}

ENudgeFailReason ARMCurvedBeamHologram::NudgeHologram(const FVector& NudgeInput, const FHitResult& HitResult)
{
	if (!IsHologramLocked())
	{
		return ENudgeFailReason::NFR_Disallowed;
	}
	const FVector Step(FMath::Sign(NudgeInput.X), FMath::Sign(NudgeInput.Y), FMath::Sign(NudgeInput.Z));
	if (Step.IsNearlyZero())
	{
		return ENudgeFailReason::NFR_Disallowed;
	}
	mNudge += Step * GetNudgeDistance();
	Place();
	return ENudgeFailReason::NFR_Success;
}

void ARMCurvedBeamHologram::OnHologramLockStateChanged()
{
	Super::OnHologramLockStateChanged();
	// The nudge is kept: the game unlocks the hologram when the click builds it, and clearing the nudge then built the
	// beam where it was before the nudge. A new aim (unlocked) starts the nudge over (SetHologramLocationAndRotation).
	if (IsHologramLocked())
	{
		Place();
	}
}

void ARMCurvedBeamHologram::Scroll(int32 delta)
{
	Super::Scroll(delta);
	if (IsHologramLocked())
	{
		Place(); // the aim doesn't move it while locked: turn it here
	}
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
	if (IsFollowMode())
	{
		return mHasEnd; // one click
	}
	if (mStep == 0)
	{
		if (mHasEnd)
		{
			mStep = 1;
			mScrollAtStepStart = GetScrollRotateValue();
			// The base is set (with its nudge): unlock so the end follows the aim again.
			if (IsHologramLocked())
			{
				LockHologramPosition(false);
			}
			mNudge = FVector::ZeroVector;
		}
		return false;
	}
	return mHasEnd;
}

void ARMCurvedBeamHologram::CheckValidPlacement()
{
	if (IsFollowMode())
	{
		if (!mHasEnd)
		{
			AddConstructDisqualifier(URMCD_BeamNothingToFollow::StaticClass());
		}
		return;
	}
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
	const FText Snapped = mSnapped ? NSLOCTEXT("RoadMaker", "CurvedBeamSnapped", " (on a snap point)") : FText::GetEmpty();
	FText Hint;
	if (IsFollowMode())
	{
		RMScreenHint::Show(GetWorld(), mHasEnd
			? FText::Format(NSLOCTEXT("RoadMaker", "CurvedBeamFollowHint", "Curved Beam, Follow the Curve: {0} m along it (click to build; scroll rolls it; H, then the nudge keys: sideways, up / down)"),
				FText::AsNumber(FMath::RoundToInt(mLength / 100.f)))
			: NSLOCTEXT("RoadMaker", "CurvedBeamFollowAimHint", "Curved Beam, Follow the Curve: aim at a road (its top every 1 m across, its edges, the arch under it), a fence wall, an intersection curb or a tunnel"),
			!mHasEnd);
		return;
	}
	if (mStep == 0)
	{
		Hint = NSLOCTEXT("RoadMaker", "CurvedBeamBaseHint", "Curved Beam: click a surface for the base (scroll turns the base)");
	}
	else if (mLength > ARMBuildableCurvedBeam::MaxLength)
	{
		RMScreenHint::Show(GetWorld(), FText::Format(NSLOCTEXT("RoadMaker", "CurvedBeamTooLongHint", "Curved Beam: too long ({0} m, at most {1} m)"),
			FText::AsNumber(FMath::RoundToInt(mLength / 100.f)), FText::AsNumber(FMath::RoundToInt(ARMBuildableCurvedBeam::MaxLength / 100.f))), true);
		return;
	}
	else
	{
		Hint = FText::Format(NSLOCTEXT("RoadMaker", "CurvedBeamEndHint", "Curved Beam: click a surface for the end (scroll turns the end). {0} m long, twist {1} degrees"),
			FText::AsNumber(FMath::RoundToInt(mLength / 100.f)), FText::AsNumber(FMath::RoundToInt(mTwistDegrees)));
	}
	RMScreenHint::Show(GetWorld(), FText::Join(FText::GetEmpty(), Hint, Snapped));
}

void ARMCurvedBeamHologram::ConfigureActor(AFGBuildable* inBuildable) const
{
	Super::ConfigureActor(inBuildable);
	if (ARMBuildableCurvedBeam* Beam = Cast<ARMBuildableCurvedBeam>(inBuildable))
	{
		if (IsFollowMode() && mPathPoints.Num() >= 2)
		{
			Beam->SetPath(mPathPoints, mPathUps);
		}
		else
		{
			Beam->SetShape(mEnd, mControl1, mControl2, mEndUp);
		}
		Beam->SetCostMultiplier(GetBaseCostMultiplier());
	}
}

AActor* ARMCurvedBeamHologram::Construct(TArray<AActor*>& out_children, FNetConstructionID constructionID)
{
	AActor* Built = Super::Construct(out_children, constructionID);
	if (Built)
	{
		mStep = 0; // the next beam starts over
		mNudge = FVector::ZeroVector;
		if (IsHologramLocked())
		{
			LockHologramPosition(false);
		}
		mScrollAtStepStart = GetScrollRotateValue();
	}
	return Built;
}

void ARMCurvedBeamHologram::RebuildPreview()
{
	if (IsFollowMode())
	{
		uint32 Key = GetTypeHash(mPathPoints.Num());
		for (const FVector& P : mPathPoints)
		{
			Key = HashCombine(Key, GetTypeHash(P));
		}
		Key = HashCombine(Key, GetTypeHash(GetActorLocation()));
		if (Key == mShownPathKey)
		{
			return;
		}
		mShownPathKey = Key;
		mShownEnd = FVector(-1.f); // the two-click preview is made again when back in that mode
		mPreviewMesh->ClearAllMeshSections();
		if (mPathPoints.Num() >= 2)
		{
			TArray<FRMFrame> Frames;
			ARMBuildableCurvedBeam::SamplePathFrames(mPathPoints, mPathUps, Frames);
			FRMMesh Mesh;
			ARMBuildableCurvedBeam::BuildMesh(ARMBuildableCurvedBeam::GetGameBeamMesh(GetBeamClass()), Frames, Mesh);
			Mesh.ApplyToSection(mPreviewMesh, 0, false);
		}
		UpdateHologramLook();
		return;
	}
	mShownPathKey = 0;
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
