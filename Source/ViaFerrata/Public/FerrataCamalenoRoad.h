#pragma once

#include "CoreMinimal.h"

class UProceduralMeshComponent;
struct FProcMeshSection;

namespace FerrataCamalenoRoad
{
    // Drapes the traced pavement and paint over the normal Camaleño terrain section.
    int32 Build(UProceduralMeshComponent& Mesh, const FProcMeshSection& Terrain, int32 Width, int32 Height);
}
