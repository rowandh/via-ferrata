#pragma once

#include "FerrataCamalenoDressing.h"

class AActor;
class USceneComponent;
class UStaticMesh;

namespace FerrataCamalenoCanopy
{
    int32 Build(AActor& Owner, USceneComponent& Root, UStaticMesh& Tree,
        FerrataCamalenoDressing::FHeightQuery TerrainHeight);
}
