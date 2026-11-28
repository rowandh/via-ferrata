#pragma once

#include "CoreMinimal.h"

struct FFerrataCableSpan;

// Presentation only. Attachment and fall outcomes are owned by ClimbSimulation.
class FFerrataLanyard
{
public:
    static constexpr int32 RopePointCount = 13;
    static constexpr double FreeLengthCm = 45.0;
    static FVector HookEye() { return FVector(0, 0, -6); }

    void Reset();
    FTransform StepHook(float DeltaSeconds, const FVector& Harness, const FVector& HarnessCenter, int32 Side,
                        const FFerrataCableSpan* Span, bool bFalling);
    void ReleaseHook(const FTransform& RenderedHook, const FVector& Harness);
    void StepRope(float DeltaSeconds, const FVector& Harness, const FTransform& RenderedHook,
                  bool bLoaded, TArray<FVector>& Points);

    double GetCableAlpha() const { return CableAlpha; }
    double GetCableDistance() const { return CableDistance; }
    FVector GetCablePivot() const { return CablePivot; }
    FVector GetLocalCablePoint() const { return LocalCablePoint; }
    double GetRopeLength() const { return RopeLength; }
    double GetRopeTargetLength() const { return RopeTargetLength; }

private:
    const FFerrataCableSpan* ActiveSpan = nullptr;
    FTransform Hook = FTransform::Identity;
    FVector LastHarness = FVector::ZeroVector;
    FVector LastCenter = FVector::ZeroVector;
    FVector FollowCenter = FVector::ZeroVector;
    FVector FollowVelocity = FVector::ZeroVector;
    double CableAlpha = -1;
    double CableDistance = -1;
    FVector CablePivot = FVector::ZeroVector;
    FVector LocalCablePoint = FVector::ZeroVector;
    FVector SwingLift = FVector::UpVector;
    bool bHookInitialized = false;

    FVector FreeEye = FVector::ZeroVector;
    FVector FreeVelocity = FVector::ZeroVector;
    double FreeReach = FreeLengthCm;
    bool bFreeInitialized = false;

    FVector RopePoints[RopePointCount];
    FVector RopeVelocity[RopePointCount];
    FVector LastRopeHarness = FVector::ZeroVector;
    FVector LastRopeEye = FVector::ZeroVector;
    double RopeLength = 0;
    double RopeTargetLength = 0;
    bool bRopeInitialized = false;
};
