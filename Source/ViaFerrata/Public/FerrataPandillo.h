#pragma once

#include "CoreMinimal.h"
#include "Containers/StaticArray.h"
#include "ClimbSimulation.h"
#include "FerrataHardwarePlacement.h"

class UProceduralMeshComponent;

namespace FerrataPandillo
{
    struct FCourse
    {
        vf::CourseProfile Profile;
        FFerrataHardwarePlacement Hardware;
        TArray<FVector> Stances;
        TArray<TStaticArray<FVector, 2>> RockContacts;
    };

    FCourse MakeCourse();
    FTransform SectionToGeography();
    bool SampleFaceX(double Y, double Z, float& X);
    void BuildFace(UProceduralMeshComponent& Mesh);
}
