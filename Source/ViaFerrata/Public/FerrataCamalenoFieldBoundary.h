#pragma once

#include "CoreMinimal.h"
#include "Templates/Function.h"

class UProceduralMeshComponent;

namespace FerrataCamalenoFieldBoundary
{
    using FGroundHeight = TFunctionRef<bool(double, double, double&)>;

    // Section centimetres. Samples the rendered terrain beneath the scenery.
    int32 Build(UProceduralMeshComponent& Mesh, FGroundHeight GroundHeight);
}
