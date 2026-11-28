#pragma once

#include "CoreMinimal.h"

namespace FerrataCarabiner
{
    inline constexpr int32 BodyPointCount = 39;
    inline constexpr double BodyHalfWidth = 3.1;
    inline constexpr double BodyHalfHeight = 6.0;
    inline constexpr double BodyRadius = 0.55;
    inline constexpr double GateRadius = 0.42;
    inline constexpr double SleeveRadius = 0.75;
    inline constexpr double ThreadingGateDegrees = 21.0;

    struct FGate
    {
        FVector Hinge;
        FVector Tip;
        FVector SleeveStart;
        FVector SleeveEnd;
    };

    FVector BodyPoint(int32 Index);
    FGate GetGate(double OpenDegrees);
    inline FVector RopeEye() { return FVector(0, 0, -BodyHalfHeight); }
    inline FVector SpinePoint() { return FVector(0, -BodyHalfWidth, 0); }
    FVector SeatPoint(double WireNormalAlignment, double WireRadiusCm);
}

struct FFerrataClipPassagePose
{
    FTransform Clip = FTransform::Identity;
    double GateAngleDegrees = 0;
    bool bWireClear = false;
    bool bClosedOnWire = false;
};

// Progress runs from the live closed seat to a closed clip outside the wire.
// The same guide runs in reverse for attachment.
class FFerrataClipPassage
{
public:
    static constexpr double CloseInsideProgress = 0.24;
    static constexpr double GateOpenProgress = 0.37;
    static constexpr double CloseOutsideProgress = 0.93;

    bool Initialize(const FTransform& Seated, const FVector& WirePoint, const FVector& WireTangent, double WireRadiusCm);
    FFerrataClipPassagePose Sample(double Progress, bool bAttaching = false) const;
    double GetExitProgress() const { return ExitProgress; }

private:
    FTransform ClosedPose = FTransform::Identity;
    FVector Pivot = FVector::ZeroVector;
    FVector InitialSeatOffset = FVector::ZeroVector;
    double OriginalWireAngle = 0;
    double TurnToCrossing = 0;
    double ExitProgress = 1;
    double RadiusCm = 0;
    bool bInitialized = false;
};

namespace FerrataCarabiner
{
    // Positive separation between the wire and the body, gate or lock sleeve.
    double MeasureWireGap(const FFerrataClipPassagePose& Pose, const FVector& WireStart, const FVector& WireEnd,
                          double WireRadiusCm, FVector* ContactNormal = nullptr, FVector* ClipSurface = nullptr);
}
