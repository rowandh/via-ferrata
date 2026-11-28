#pragma once

#include "CoreMinimal.h"
#include <array>

struct FFerrataCableSpan;

// Presentation only. Attachment and fall outcomes are owned by ClimbSimulation.
class FFerrataLanyard
{
public:
    static constexpr int32 RopePointCount = 13;
    static constexpr double FreeLengthCm = 45.0;
    static FVector HookEye();

    void Reset();
    FTransform StepHook(float DeltaSeconds, const FVector& Harness, const FVector& HarnessCenter, int32 Side,
                        const FFerrataCableSpan* Span, bool bFalling, const FFerrataLanyard* Adjacent = nullptr);
    void AdoptCableSeat(const FTransform& Seated, const FFerrataCableSpan* Span, double Alpha, const FVector& Harness);
    void ReleaseHook(const FTransform& RenderedHook, const FVector& Harness,
                     const FVector& EyeVelocity = FVector::ZeroVector,
                     const FFerrataCableSpan* PreviousSpan = nullptr, const FFerrataCableSpan* NextSpan = nullptr);
    void StepRope(float DeltaSeconds, const FVector& Harness, const FTransform& RenderedHook,
                  bool bLoaded, TArray<FVector>& Points);

    double GetCableAlpha() const { return CableAlpha; }
    double GetCableDistance() const { return CableDistance; }
    FVector GetCablePivot() const { return CablePivot; }
    FVector GetLocalCablePoint() const { return LocalCablePoint; }
    double GetRopeLength() const { return RopeLength; }
    double GetRopeTargetLength() const { return RopeTargetLength; }

private:
    void SetSeatedPose(const FFerrataCableSpan& Span, double Load, double Time, bool bFalling, bool bKeepOrientation);
    void StepFree(double Dt, const FVector& Pin, const FVector& PinVelocity, double SideSign);
    void ResolveReleasedWireContact(const FTransform& Before);

    const FFerrataCableSpan* ActiveSpan = nullptr;
    std::array<const FFerrataCableSpan*, 3> ReleasedSpans{};
    FTransform Hook = FTransform::Identity;
    FVector LastHarness = FVector::ZeroVector;
    FVector BodyForward = FVector::ForwardVector;
    FVector AngularVelocity = FVector::ZeroVector;
    FVector AttachedEyeVelocity = FVector::ZeroVector;
    double CableAlpha = -1;
    double CableDistance = -1;
    double CableSpeed = 0;
    FVector CablePivot = FVector::ZeroVector;
    FVector LocalCablePoint = FVector::ZeroVector;
    FVector SwingLift = FVector::UpVector;
    bool bHookInitialized = false;

    FVector FreeEye = FVector::ZeroVector;
    FVector FreeVelocity = FVector::ZeroVector;
    double FreeReach = FreeLengthCm;
    double FreeAge = 0.0;
    bool bFreeInitialized = false;

    FVector RopePoints[RopePointCount];
    FVector RopeVelocity[RopePointCount];
    FVector LastRopeHarness = FVector::ZeroVector;
    FVector LastRopeEye = FVector::ZeroVector;
    double RopeLength = 0;
    double RopeTargetLength = 0;
    bool bRopeInitialized = false;
};
