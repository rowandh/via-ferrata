#pragma once

#include "CoreMinimal.h"
#include "FerrataHardwarePlacement.h"

class UProceduralMeshComponent;

namespace FerrataSorrosal
{
    FFerrataFittedCourse MakeCourse();
    FTransform SectionToGeography();
    bool SampleFaceX(double Y, double Z, float& X);
    void BuildFace(UProceduralMeshComponent& Mesh);
    void BuildStructures(UProceduralMeshComponent& Rock, UProceduralMeshComponent& Steel,
        UProceduralMeshComponent& Bridge);
}
