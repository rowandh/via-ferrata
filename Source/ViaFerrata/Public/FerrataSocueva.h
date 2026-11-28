#pragma once

#include "CoreMinimal.h"
#include "FerrataHardwarePlacement.h"

class UProceduralMeshComponent;

namespace FerrataSocueva
{
    FFerrataFittedCourse MakeCourse();
    FTransform SectionToGeography();
    bool SampleFace(const FVector& Position, const FVector& Forward, double& Distance);
    void BuildRock(UProceduralMeshComponent& Mesh);
}
