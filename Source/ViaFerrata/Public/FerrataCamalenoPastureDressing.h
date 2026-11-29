#pragma once

#include "CoreMinimal.h"
#include "Templates/Function.h"

class AActor;
class USceneComponent;
class UStaticMesh;

namespace FerrataCamalenoPastureDressing
{
    using FGroundHeight = TFunctionRef<bool(double, double, double&)>;

    int32 Build(AActor& Owner, USceneComponent& Root, UStaticMesh& Tree, FGroundHeight TerrainHeight);
}
