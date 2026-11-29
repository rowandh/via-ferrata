#pragma once

#include "CoreMinimal.h"
#include "Templates/Function.h"

class UProceduralMeshComponent;

namespace FerrataCamalenoCliffToe
{
    using FHeightQuery = TFunctionRef<bool(double, double, double&)>;
    using FCliffQuery = TFunctionRef<bool(double, double, float&)>;

    // Builds local visible shoulders in section centimetres. The ground and cliff keep their original collision.
    int32 Build(UProceduralMeshComponent& Mesh, FHeightQuery TerrainHeight, FHeightQuery StartingGroundHeight,
        FCliffQuery CliffFront);
}
