#include "Lights/RMLampReach.h"
#include "RoadMakerModule.h"
#include "Buildables/RMBuildableRoad.h"
#include "Buildables/RMBuildableIntersection.h"
#include "Buildables/RMBuildableFill.h"
#include "Buildables/RMBuildableBlueprintRoad.h"
#include "FGBackgroundThread.h"
#include "Components/SpotLightComponent.h"
#include "Containers/Ticker.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"

namespace
{
	TAutoConsoleVariable<int32> CVarLampReach(TEXT("RM.LampReach"), 1,
		TEXT("Street and flood lights stop at Road Maker roads (1) or shine through as the game sets them (0)."));

	struct FLampState
	{
		float GameRadius = 0.f; // what the game had set
		float OurRadius = 0.f;  // what we set instead
	};
	TMap<TWeakObjectPtr<USpotLightComponent>, FLampState> GLamps;
	int32 GLampLogs = 0;

	/** A slab of ours a light should stop at (not the hidden Blueprint Roads). */
	bool IsOurSlab(const AActor* Actor)
	{
		return Actor && !Actor->IsHidden() && !Actor->IsA<ARMBuildableBlueprintRoad>()
			&& (Actor->IsA<ARMBuildableRoad>() || Actor->IsA<ARMBuildableIntersection>() || Actor->IsA<ARMBuildableFill>());
	}

	/** The radius the light should have, given the game's: shorter when one of our slabs is in its way. */
	float WantedRadius(const UWorld* World, const USpotLightComponent* Light, float GameRadius)
	{
		const FVector Start = Light->GetComponentLocation();
		const FVector Dir = Light->GetForwardVector();
		FCollisionObjectQueryParams Objects;
		Objects.AddObjectTypesToQuery(ECC_WorldStatic);
		Objects.AddObjectTypesToQuery(ECC_WorldDynamic);
		TArray<FHitResult> Hits;
		World->LineTraceMultiByObjectType(Hits, Start, Start + Dir * GameRadius, Objects,
			FCollisionQueryParams(SCENE_QUERY_STAT(RMLampReach), false));
		float Slab = 0.f;
		float Below = GameRadius; // what the game most likely measured to: the first thing under the slab
		for (const FHitResult& Hit : Hits)
		{
			const AActor* Actor = Hit.GetActor();
			if (Slab <= 0.f)
			{
				if (Hit.Distance > 10.f && IsOurSlab(Actor))
				{
					Slab = Hit.Distance;
				}
			}
			else if (!Cast<ARMBuildableProcedural>(Actor) && Hit.Distance > Slab + 100.f)
			{
				Below = Hit.Distance;
				break;
			}
		}
		if (Slab <= 0.f)
		{
			return GameRadius;
		}
		// As the game would have set it with the slab as its floor: the same proportion of the distance.
		const float Radius = FMath::Clamp(GameRadius * Slab / FMath::Max(Below, 1.f), Slab * 1.15f, Slab * 2.f);
		if (Radius < GameRadius && !GLamps.Contains(const_cast<USpotLightComponent*>(Light)) && GLampLogs < 10)
		{
			++GLampLogs;
			UE_LOG(LogRoadMaker, Log, TEXT("Lamp reach: road at %.0f cm, next thing below at %.0f cm, the game's radius %.0f cm, now %.0f cm"),
				Slab, Below, GameRadius, Radius);
		}
		return FMath::Min(Radius, GameRadius);
	}

	void UpdateLamp(const UWorld* World, USpotLightComponent* Light)
	{
		if (!Light || !Light->IsRegistered())
		{
			return;
		}
		FLampState* State = GLamps.Find(Light);
		// Changed since we set it: the game moved the light or measured again, its radius counts.
		const float GameRadius = State && FMath::IsNearlyEqual(Light->AttenuationRadius, State->OurRadius, 1.f) ? State->GameRadius : Light->AttenuationRadius;
		const bool bOn = CVarLampReach.GetValueOnGameThread() != 0;
		if (bOn && !Light->IsVisible())
		{
			return;
		}
		const float Wanted = bOn ? WantedRadius(World, Light, GameRadius) : GameRadius;
		if (!FMath::IsNearlyEqual(Light->AttenuationRadius, Wanted, 1.f))
		{
			Light->SetAttenuationRadius(Wanted);
		}
		if (Wanted < GameRadius - 1.f)
		{
			FLampState& New = GLamps.FindOrAdd(Light);
			New.GameRadius = GameRadius;
			New.OurRadius = Wanted;
		}
		else if (State)
		{
			GLamps.Remove(Light);
		}
	}

	bool TickLamps(float)
	{
		if (!GEngine || IsRunningDedicatedServer())
		{
			return true;
		}
		for (auto It = GLamps.CreateIterator(); It; ++It)
		{
			if (!It.Key().IsValid())
			{
				It.RemoveCurrent();
			}
		}
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			UWorld* World = Context.World();
			if (Context.WorldType != EWorldType::Game || !World || World->bIsTearingDown || !World->HasBegunPlay())
			{
				continue;
			}
			// The game keeps a limited pool of light components, handed to the lamps near the player.
			for (TActorIterator<APoolRoot> It(World); It; ++It)
			{
				TSet<USpotLightComponent*> Lights;
				for (UActorComponent* Component : It->Components)
				{
					Lights.Add(Cast<USpotLightComponent>(Component));
				}
				TInlineComponentArray<USpotLightComponent*> Own(*It);
				for (USpotLightComponent* Light : Own)
				{
					Lights.Add(Light);
				}
				for (USpotLightComponent* Light : Lights)
				{
					UpdateLamp(World, Light);
				}
			}
		}
		return true;
	}
}

void RMLampReach::Install()
{
	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&TickLamps), 0.25f);
}
