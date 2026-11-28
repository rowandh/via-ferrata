#pragma once

#include "Math/Vector.h"

class AActor;
class UMaterialInterface;
class USceneComponent;

namespace FerrataSocuevaChapel
{
    double ConformTerrainHeight(double EastCm, double SouthCm, double TerrainZ);
    bool Build(AActor& Owner, USceneComponent& Parent, UMaterialInterface& PaleLimestone);

    FVector LookoutPosition();
    FVector LookoutTarget();
}
