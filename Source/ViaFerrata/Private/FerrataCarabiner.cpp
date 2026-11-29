#include "FerrataCarabiner.h"
#include <array>

namespace
{
constexpr double NoseDegrees = 38.0;
constexpr double HingeDegrees = 328.0;
constexpr double SeatClearance = 0.012;
constexpr double SideClearance = 0.035;
constexpr double AlignEnd = 0.16;
constexpr double StraightStart = 0.55;
constexpr double MinCrossingAlignment = 0.93;

// The crown over the cable and the gripping spine retain their original stations.
// The upper shoulder flares away from the cable seat before tapering to the grip.
constexpr int32 FirstShoulderPoint = 11;
const FVector UpperShoulder[] = {
    FVector(0, -1.71, 5.22), FVector(0, -2.14, 4.96), FVector(0, -2.56, 4.63),
    FVector(0, -2.91, 4.22), FVector(0, -3.19, 3.73), FVector(0, -3.36, 3.14),
    FVector(0, -3.40, 2.47), FVector(0, -3.34, 1.60), FVector(0, -3.21, 0.65),
    FVector(0, -3.10, -0.28)
};

// Guide the wire below the nose before drawing it through the opening.
const FVector CrossingGuide[] = {FVector(0, 0, 4.65), FVector(0, 0.75, 4.05), FVector(0, 1.0, 3.75),
    FVector(0, 1.45, 2.85), FVector(0, 1.85, 2.5), FVector(0, 2.18, 2.0)};
constexpr int32 GuidePointCount = UE_ARRAY_COUNT(CrossingGuide);
const FVector Exterior(0, 4.8, 2.0);

const std::array<double, GuidePointCount>& GuideDistances()
{
    static const auto Distances = [] {
        std::array<double, GuidePointCount> Result{};
        for (int32 I = 1; I < GuidePointCount; ++I)
            Result[I] = Result[I - 1] + FVector::Distance(CrossingGuide[I - 1], CrossingGuide[I]);
        return Result;
    }();
    return Distances;
}

FVector CrossingPoint(double Progress)
{
    if (Progress >= StraightStart)
    {
        const double Time = FMath::Clamp((Progress - StraightStart) /
            (FFerrataClipPassage::CloseOutsideProgress - StraightStart), 0.0, 1.0);
        // Slow the draw as the wire enters the mouth. A straight path through
        // the gap also keeps interpolated poses below the nose.
        const double Blend = FMath::SmoothStep(0.0, 1.0, Time * Time);
        return FMath::Lerp(CrossingGuide[GuidePointCount - 1], Exterior, Blend);
    }
    const auto& Distances = GuideDistances();
    const double Along = Distances.back() * FMath::SmoothStep(FFerrataClipPassage::GateOpenProgress,
        StraightStart, Progress);
    for (int32 I = 1; I < GuidePointCount; ++I)
    {
        if (Along <= Distances[I])
        {
            const double Alpha = (Along - Distances[I - 1]) / (Distances[I] - Distances[I - 1]);
            return FMath::Lerp(CrossingGuide[I - 1], CrossingGuide[I], Alpha);
        }
    }
    return CrossingGuide[GuidePointCount - 1];
}

double SignedGateSide(const FVector& LocalWire, double Alignment)
{
    const FVector Tip = FerrataCarabiner::BodyPoint(0);
    const FVector Hinge = FerrataCarabiner::BodyPoint(FerrataCarabiner::BodyPointCount - 1);
    const double DeltaY = Tip.Y - Hinge.Y;
    const double DeltaZ = (Tip.Z - Hinge.Z) * Alignment;
    const double Width = FMath::Sqrt(DeltaY * DeltaY + DeltaZ * DeltaZ);
    // In the plane perpendicular to the wire, the closed gate separates the
    // interior (negative) from the exterior (positive).
    return ((LocalWire.Y - Hinge.Y) * DeltaZ
          - (LocalWire.Z - Hinge.Z) * Alignment * DeltaY) / Width;
}

double SpringClosure(double T)
{
    // A critically damped hinge loses most of its angle early in the release.
    // The latch stops it at exactly zero at the end of the closing interval.
    constexpr double Decay = 5.0;
    const double X = FMath::Clamp(T, 0.0, 1.0) * Decay;
    const double AtLatch = (1.0 + Decay) * FMath::Exp(-Decay);
    return (1.0 - (1.0 + X) * FMath::Exp(-X)) / (1.0 - AtLatch);
}
}

FVector FerrataCarabiner::BodyPoint(int32 Index)
{
    static const auto Outline = []
    {
        std::array<FVector, BodyPointCount> Points;
        for (int32 I = 0; I < BodyPointCount; ++I)
        {
            const double Angle = FMath::DegreesToRadians(FMath::Lerp(NoseDegrees, HingeDegrees,
                static_cast<double>(I) / (BodyPointCount - 1)));
            Points[I] = FVector(0, FMath::Cos(Angle) * BodyHalfWidth, FMath::Sin(Angle) * BodyHalfHeight);
        }
        for (int32 I = 0; I < UE_ARRAY_COUNT(UpperShoulder); ++I)
            Points[FirstShoulderPoint + I] = UpperShoulder[I];
        return Points;
    }();
    return Outline[Index];
}

FerrataCarabiner::FGate FerrataCarabiner::GetGate(double OpenDegrees)
{
    const FVector Hinge = BodyPoint(BodyPointCount - 1);
    const FVector Tip = Hinge + (BodyPoint(0) - Hinge).RotateAngleAxis(OpenDegrees, FVector::ForwardVector);
    return {Hinge, Tip, FMath::Lerp(Hinge, Tip, 0.35), FMath::Lerp(Hinge, Tip, 0.70)};
}

FVector FerrataCarabiner::SeatPoint(double WireNormalAlignment, double WireRadiusCm)
{
    const double Alignment = FMath::Max(WireNormalAlignment, 0.1);
    const double ContactRadius = WireRadiusCm + BodyRadius + SeatClearance;
    double BearingHeight = BodyHalfHeight * Alignment;
    // In the wire's cross-section the outline projects to (Y, Z * Alignment).
    // Find the lowest point of the expanded crown tubes directly above Y = 0.
    // A wire seated there bears on the actual faceted outline under gravity.
    for (int32 I = 1; I < BodyPointCount; ++I)
    {
        const FVector A = BodyPoint(I - 1);
        const FVector B = BodyPoint(I);
        if (FMath::Max(A.Z, B.Z) <= 0.0 || FMath::Min(A.Y, B.Y) > ContactRadius
            || FMath::Max(A.Y, B.Y) < -ContactRadius)
            continue;
        const double Across = B.Y - A.Y;
        const double Rise = (B.Z - A.Z) * Alignment;
        double Station = Rise < 0.0 ? 1.0 : 0.0;
        if (FMath::Abs(Across) > SMALL_NUMBER)
        {
            const double Enter = (-ContactRadius - A.Y) / Across;
            const double Exit = (ContactRadius - A.Y) / Across;
            const double LimitY = -ContactRadius * Rise * FMath::Sign(Across)
                / FMath::Sqrt(Across * Across + Rise * Rise);
            Station = FMath::Clamp((LimitY - A.Y) / Across, FMath::Max(0.0, FMath::Min(Enter, Exit)),
                FMath::Min(1.0, FMath::Max(Enter, Exit)));
        }
        const double Y = A.Y + Across * Station;
        const double RadiusAtCenter = FMath::Sqrt(FMath::Max(0.0, ContactRadius * ContactRadius - Y * Y));
        BearingHeight = FMath::Min(BearingHeight, A.Z * Alignment + Rise * Station - RadiusAtCenter);
    }
    return FVector(0, 0, BearingHeight / Alignment);
}

double FerrataCarabiner::MeasureWireGap(const FFerrataClipPassagePose& Pose,
    const FVector& WireStart, const FVector& WireEnd, double WireRadiusCm, FVector* ContactNormal, FVector* ClipSurface)
{
    const FVector Start = Pose.Clip.InverseTransformPosition(WireStart);
    const FVector End = Pose.Clip.InverseTransformPosition(WireEnd);
    double Minimum = TNumericLimits<double>::Max();
    FVector Normal = FVector::ZeroVector;
    FVector Surface = FVector::ZeroVector;
    const auto Measure = [&](const FVector& A, const FVector& B, double Radius) {
        FVector OnWire, OnClip;
        FMath::SegmentDistToSegmentSafe(Start, End, A, B, OnWire, OnClip);
        const FVector Separation = OnClip - OnWire;
        const double Gap = Separation.Size() - WireRadiusCm - Radius;
        if (Gap < Minimum)
        {
            Minimum = Gap;
            if (ContactNormal || ClipSurface) Normal = Separation.GetSafeNormal();
            if (ClipSurface) Surface = OnClip - Normal * Radius;
        }
    };
    const FGate Gate = GetGate(Pose.GateAngleDegrees);
    Measure(Gate.Hinge, Gate.Tip, GateRadius);
    Measure(Gate.SleeveStart, Gate.SleeveEnd, SleeveRadius);
    FVector Previous = BodyPoint(0);
    for (int32 I = 1; I < BodyPointCount; ++I)
    {
        const FVector Current = BodyPoint(I);
        Measure(Previous, Current, BodyRadius);
        Previous = Current;
    }
    if (ContactNormal) *ContactNormal = Pose.Clip.TransformVectorNoScale(Normal);
    if (ClipSurface) *ClipSurface = Pose.Clip.TransformPosition(Surface);
    return Minimum;
}

bool FFerrataClipPassage::Initialize(const FTransform& Seated, const FVector& WirePoint, const FVector& WireTangent, double WireRadiusCm)
{
    bInitialized = false;
    ExitProgress = 1;
    if (Seated.ContainsNaN() || WirePoint.ContainsNaN() || WireTangent.ContainsNaN()
        || !FMath::IsFinite(WireRadiusCm) || WireRadiusCm <= 0
        || !Seated.GetScale3D().Equals(FVector::OneVector, 1.e-5))
        return false;

    FVector LocalAxis = Seated.InverseTransformVectorNoScale(WireTangent).GetSafeNormal();
    if (LocalAxis.X < 0)
        LocalAxis = -LocalAxis;
    if (LocalAxis.X < 0.30 || FMath::Abs(LocalAxis.Y) > 1.e-3)
        return false;
    const FVector LocalSeat = Seated.InverseTransformPosition(WirePoint);
    InitialSeatOffset = LocalSeat - FerrataCarabiner::SeatPoint(LocalAxis.X, WireRadiusCm);
    if (InitialSeatOffset.Size() > 0.025)
        return false;

    ClosedPose = Seated;
    Pivot = WirePoint;
    OriginalWireAngle = FMath::Atan2(LocalAxis.Z, LocalAxis.X);
    const double ThreadAngle = FMath::Acos(MinCrossingAlignment);
    const double AlignedWireAngle = FMath::Clamp(OriginalWireAngle, -ThreadAngle, ThreadAngle);
    TurnToCrossing = AlignedWireAngle - OriginalWireAngle;

    // The entire wire clears the original gate line during the straight draw.
    const double Alignment = FMath::Cos(AlignedWireAngle);
    const double SideBefore = SignedGateSide(CrossingGuide[GuidePointCount - 1], Alignment);
    const double SideAfter = SignedGateSide(Exterior, Alignment);
    const double Blend = (WireRadiusCm + SideClearance - SideBefore) / (SideAfter - SideBefore);
    if (Blend < 0 || Blend > 1) return false;
    // Recover the time that reaches this physical position on the eased draw.
    const double Time = FMath::Sqrt(0.5 - FMath::Sin(FMath::Asin(1.0 - 2.0 * Blend) / 3.0));
    ExitProgress = FMath::Lerp(StraightStart, CloseOutsideProgress, Time);
    RadiusCm = WireRadiusCm;
    bInitialized = true;
    return true;
}

FFerrataClipPassagePose FFerrataClipPassage::Sample(double Progress, bool bAttaching) const
{
    if (!bInitialized || !FMath::IsFinite(Progress))
        return {};
    const double T = FMath::Clamp(Progress, 0.0, 1.0);
    if (T == 0)
        return {ClosedPose, 0, false, true};

    const double Align = FMath::SmoothStep(0.0, AlignEnd, T);
    const double Turn = TurnToCrossing * Align;
    const FQuat Rotation = (ClosedPose.GetRotation() * FQuat(FVector::RightVector, Turn)).GetNormalized();
    const FVector Seat = FerrataCarabiner::SeatPoint(FMath::Cos(OriginalWireAngle + Turn), RadiusCm)
                       + InitialSeatOffset * (1.0 - Align);
    const double Approach = FMath::SmoothStep(AlignEnd, CloseInsideProgress, T);
    const FVector LocalWire = T < GateOpenProgress ? FMath::Lerp(Seat, CrossingGuide[0], Approach) : CrossingPoint(T);
    const double Opening = bAttaching ? 1.0 - SpringClosure((GateOpenProgress - T) / (GateOpenProgress - CloseInsideProgress))
                                     : FMath::SmoothStep(CloseInsideProgress, GateOpenProgress, T);
    const double Closure = bAttaching ? FMath::SmoothStep(CloseOutsideProgress, 1.0, T)
                                     : SpringClosure((T - CloseOutsideProgress) / (1.0 - CloseOutsideProgress));
    return {FTransform(Rotation, Pivot - Rotation.RotateVector(LocalWire)),
        FerrataCarabiner::ThreadingGateDegrees * (Opening - Closure), T >= ExitProgress, T <= CloseInsideProgress};
}
