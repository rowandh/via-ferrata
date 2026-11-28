#pragma once

#include "CoreMinimal.h"
#include "FerrataHardwarePlacement.h"

class UProceduralMeshComponent;

namespace FerrataPandillo
{
    FFerrataFittedCourse MakeCourse();
    FTransform SectionToGeography();
    bool SampleFaceX(double Y, double Z, float& X);
    void BuildFace(UProceduralMeshComponent& Mesh);
}
