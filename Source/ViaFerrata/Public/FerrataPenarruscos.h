#pragma once

#include "CoreMinimal.h"
#include "FerrataHardwarePlacement.h"
#include "Templates/Function.h"

class UProceduralMeshComponent;

namespace FerrataPenarruscos
{
    using FGroundHeight = TFunctionRef<bool(double, double, double&)>;

    FFerrataFittedCourse MakeCourse();
    FTransform SectionToGeography();
    bool SampleFace(const FVector& Position, const FVector& Forward, double& Distance);
    bool BuildRock(UProceduralMeshComponent& Mesh, FGroundHeight TerrainHeight);
}
