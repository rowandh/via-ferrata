#pragma once

#include "CoreMinimal.h"
#include "FerrataHardwarePlacement.h"

class UProceduralMeshComponent;

namespace FerrataValdeon
{
    FFerrataFittedCourse MakeCourse();
    FTransform SectionToGeography();
    bool SampleFace(const FVector& Position, const FVector& Forward, double& Distance);
    void BuildRock(UProceduralMeshComponent& Mesh);
}
