#pragma once

#include "CoreMinimal.h"
#include "ClimbSimulation.h"
#include "Containers/StaticArray.h"

class AFerrataScannedCliff;

struct FFerrataStaplePlacement
{
    FVector GripCenter = FVector::ZeroVector;
    double YawDegrees = 0.0;
    double GripWidthCm = 32.0;
    double LeftDepthCm = 0.0;
    double RightDepthCm = 0.0;
    bool bDrawStaple = true;

    FQuat GripRotation() const { return FQuat(FVector::UpVector, FMath::DegreesToRadians(YawDegrees)); }
};

struct FFerrataAnchorPlacement
{
    FVector CablePoint = FVector::ZeroVector;
    FVector RockMount = FVector::ZeroVector;
};

struct FFerrataHardwarePlacement
{
    TMap<int32, FFerrataStaplePlacement> Staples;
    TMap<int32, FFerrataAnchorPlacement> Anchors;

    bool LoadCamaleno(const vf::ClimbSimulation& Climb, const AFerrataScannedCliff& Cliff);
};

struct FFerrataFittedCourse
{
    vf::CourseProfile Profile;
    FFerrataHardwarePlacement Hardware;
    TArray<FVector> Stances;
    TArray<TStaticArray<FVector, 2>> RockContacts;
};
