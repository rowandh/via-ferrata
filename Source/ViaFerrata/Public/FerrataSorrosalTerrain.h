#pragma once

#include "CoreMinimal.h"

namespace FerrataSorrosalTerrain
{
    // Preserve the geographic grid and UVs. Fit the floor beneath the authored
    // gorge, walking structures and water before building normals and collision.
    void Conform(TArray<FVector>& Vertices);
}
