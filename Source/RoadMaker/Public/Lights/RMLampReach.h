// Street, ceiling and flood lights stop at Road Maker roads (issue #38). The game sets how far such a light reaches from
// the nearest foundation or ground under it (its pool's "adjust height"); our roads do not seem to count there, so the light
// reached the ground under a raised road. Purely visual, on each player's own game.
#pragma once

#include "CoreMinimal.h"

namespace RMLampReach
{
	void Install();
}
