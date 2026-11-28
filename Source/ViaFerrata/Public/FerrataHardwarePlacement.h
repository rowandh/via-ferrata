#pragma once

#include "CoreMinimal.h"

class AFerrataScannedCliff;
namespace vf { class ClimbSimulation; }

struct FFerrataStaplePlacement
{
    FVector GripCenter = FVector::ZeroVector;
    double YawDegrees = 0.0;
    double GripWidthCm = 32.0;
    double LeftDepthCm = 0.0;
    double RightDepthCm = 0.0;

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
