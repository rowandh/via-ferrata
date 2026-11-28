#pragma once

#include "CoreMinimal.h"

class UProceduralMeshComponent;

namespace FerrataValdeonTerrain
{
    void Conform(TArray<FVector>& Vertices);
    void BuildCares(UProceduralMeshComponent& River);
}
