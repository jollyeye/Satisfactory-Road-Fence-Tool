#include "Net/RMRemoteCallObject.h"
#include "Buildables/RMBuildableBarrier.h"
#include "Buildables/RMBuildableFence.h"
#include "Buildables/RMBuildableRoad.h"
#include "Buildables/RMBuildableIntersection.h"
#include "Buildables/RMBuildableFill.h"
#include "Buildables/RMBuildableMarking.h"
#include "FGCharacterPlayer.h"
#include "Customization/RMRoadLinePaint.h"
#include "Customization/RMRoadLineDescriptor.h"
#include "FGPlayerController.h"
#include "Net/UnrealNetwork.h"

void URMRemoteCallObject::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(URMRemoteCallObject, mDummy);
}

void URMRemoteCallObject::ServerApplyRoadLines_Implementation(AActor* Target, TSubclassOf<URMRoadLineDescriptor> Sides, TSubclassOf<URMRoadLineDescriptor> Lanes)
{
	RMRoadLinePaint::ApplyToTarget(Target, Sides, Lanes);
}

void URMRemoteCallObject::ServerPaintMarking_Implementation(TSubclassOf<URMRoadLineDescriptor> Option, ARMBuildableRoad* Road, int32 Variant, FVector Aim, FVector LookDir,
	const FString& Text)
{
	const URMRoadLineDescriptor* D = Option ? Option->GetDefaultObject<URMRoadLineDescriptor>() : nullptr;
	if (D && D->mIsMarking && Road && !Road->GetIsDismantled())
	{
		ARMBuildableMarking::SpawnOn(D->mMarkingClass, D->mMarkingRecipe, Road, static_cast<uint8>(FMath::Max(Variant, 0)), D->mMarkingSize, Aim, LookDir,
			nullptr, -1, Text);
	}
}

void URMRemoteCallObject::ServerSetFenceWallLook_Implementation(ARMBuildableFence* Wall, uint8 Look)
{
	if (Wall)
	{
		Wall->SetWallLook(Look, GetOwnerPlayerCharacter());
	}
}

void URMRemoteCallObject::ServerSetRoadLook_Implementation(ARMBuildableProcedural* Piece, uint8 Look)
{
	if (Piece && Look <= 2 && (Piece->IsA<ARMBuildableRoad>() || Piece->IsA<ARMBuildableIntersection>() || Piece->IsA<ARMBuildableFill>()
		|| Piece->IsA<ARMBuildableMarking>()))
	{
		Piece->SetLook(Look);
	}
}

void URMRemoteCallObject::RegisterFor(AFGPlayerController* PC)
{
	if (PC && PC->HasAuthority() && !PC->GetRemoteCallObjectOfClass(StaticClass()))
	{
		PC->RegisterRemoteCallObjectClass(StaticClass());
	}
}

URMRemoteCallObject* URMRemoteCallObject::Get(APlayerController* PC)
{
	AFGPlayerController* FGPC = Cast<AFGPlayerController>(PC);
	return FGPC ? Cast<URMRemoteCallObject>(FGPC->GetRemoteCallObjectOfClass(StaticClass())) : nullptr;
}

void URMRemoteCallObject::ServerSetBarrierMode_Implementation(ARMBuildableBarrier* Barrier, uint8 Mode)
{
	if (IsValid(Barrier) && Mode <= uint8(ERMBarrierMode::Closed))
	{
		Barrier->SetMode(ERMBarrierMode(Mode));
	}
}
