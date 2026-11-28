#include "FerrataLanyard.h"
#include "FerrataEnvironment.h"
#include "Math/RotationMatrix.h"

namespace
{
constexpr double Gravity = 981.0;
constexpr double MaxSubstep = 1.0 / 120.0;
constexpr double AttachedRestLength = 77.0;
constexpr double PivotAboveEye = 10.0;

double SimulatedTime(float Elapsed)
{
    return FMath::IsFinite(Elapsed) ? FMath::Clamp(static_cast<double>(Elapsed), 0.0, 0.125) : 0.0;
}

FQuat FreeOrientation(const FVector& Harness, const FVector& Eye)
{
    const FVector Hanging = (Eye-Harness).GetSafeNormal(SMALL_NUMBER, -FVector::UpVector);
    return FRotationMatrix::MakeFromZX(Hanging, FVector::ForwardVector).ToQuat();
}

void SeatOnCable(const FFerrataCableSpan& Span, const FVector& Target, int32 Side,
                 double& Alpha, double& Distance)
{
    constexpr double StopperClearance = 12.0;
    constexpr double HookSpacing = 15.0;
    constexpr double SettlingReach = AttachedRestLength - 6.0;
    const double Slope = FMath::Abs((Span.End - Span.Start).GetSafeNormal().Z);
    const double SlideWeight = FMath::SmoothStep(0.04, 0.27, Slope);
    double Lengths[FFerrataCableSpan::Pieces + 1]{};
    double BestError = TNumericLimits<double>::Max();
    double ClosestDistance = 0;
    double LowestHeight = TNumericLimits<double>::Max();
    double LowestReachableDistance = 0;
    FVector Start = Span.Sample(0);
    for (int32 Piece = 0; Piece < FFerrataCableSpan::Pieces; ++Piece)
    {
        const FVector End = Span.Sample(static_cast<double>(Piece + 1) / FFerrataCableSpan::Pieces);
        const FVector Edge = End - Start;
        const double Length = Edge.Size();
        Lengths[Piece + 1] = Lengths[Piece] + Length;
        if (Length > SMALL_NUMBER)
        {
            const double Projection = FVector::DotProduct(Target - Start, Edge) / (Length * Length);
            const double Along = FMath::Clamp(Projection, 0.0, 1.0);
            const double Error = FVector::DistSquared(Target, Start + Edge * Along);
            if (Error < BestError)
            {
                BestError = Error;
                ClosestDistance = Lengths[Piece] + Length * Along;
            }
            if (SlideWeight > 0.0 && Error <= SettlingReach * SettlingReach)
            {
                // Intersect this cable piece with the available lanyard reach.
                // A slack hook can settle toward the lowest point in that interval.
                const double PerpSquared = FVector::DistSquared(Target, Start + Edge * Projection);
                const double Reach = FMath::Sqrt(FMath::Max(0.0, SettlingReach * SettlingReach - PerpSquared)) / Length;
                const double LowT = FMath::Clamp(Projection + (Edge.Z < 0.0 ? Reach : -Reach), 0.0, 1.0);
                const double Height = Start.Z + Edge.Z * LowT;
                if (Height < LowestHeight)
                {
                    LowestHeight = Height;
                    LowestReachableDistance = Lengths[Piece] + Length * LowT;
                }
            }
        }
        Start = End;
    }

    const double Length = Lengths[FFerrataCableSpan::Pieces];
    const double Margin = FMath::Min(StopperClearance, Length * 0.2);
    const double Gap = FMath::Min(HookSpacing, Length * 0.2);
    // The same harness center drives both hooks. They retain their order and
    // pile up at a stop without overlapping, including on a descending span.
    // As the lanyard straightens, ease out of the slack interval. Its edge
    // contracts very fast close to tangency, which would otherwise snap the hook.
    const double Slack = FMath::SmoothStep(0.0, 17.0, SettlingReach - FMath::Sqrt(BestError));
    const double Middle = FMath::Lerp(ClosestDistance, LowestReachableDistance, SlideWeight * Slack);
    Distance = FMath::Clamp(Middle - Gap * 0.5, Margin, Length - Margin - Gap) + (Side == 0 ? 0.0 : Gap);
    Alpha = 0.5;
    for (int32 Piece = 0; Piece < FFerrataCableSpan::Pieces; ++Piece)
    {
        const double PieceLength = Lengths[Piece + 1] - Lengths[Piece];
        if (Distance <= Lengths[Piece + 1] && PieceLength > SMALL_NUMBER)
        {
            Alpha = (Piece + (Distance - Lengths[Piece]) / PieceLength) / FFerrataCableSpan::Pieces;
            break;
        }
    }
}
}

void FFerrataLanyard::Reset()
{
    ActiveSpan = nullptr;
    Hook = FTransform::Identity;
    bHookInitialized = bFreeInitialized = bRopeInitialized = false;
    CableAlpha = CableDistance = -1;
    CablePivot = LocalCablePoint = FVector::ZeroVector;
    SwingLift = FVector::UpVector;
    RopeLength = RopeTargetLength = 0;
}

void FFerrataLanyard::ReleaseHook(const FTransform& RenderedHook, const FVector& Harness)
{
    Hook = RenderedHook;
    FreeEye = RenderedHook.TransformPosition(HookEye());
    FreeVelocity = FVector::ZeroVector;
    // Give the elastic arm time to retract when it is released under tension.
    FreeReach = FMath::Max(FreeLengthCm, FVector::Distance(FreeEye, Harness));
    bFreeInitialized = true;
    ActiveSpan = nullptr;
    CableAlpha = CableDistance = -1;
}

FTransform FFerrataLanyard::StepHook(float DeltaSeconds, const FVector& Harness, const FVector& HarnessCenter, int32 Side,
                                    const FFerrataCableSpan* Span, bool bFalling)
{
    const double Time = SimulatedTime(DeltaSeconds);
    const int32 Steps = FMath::Max(1, FMath::CeilToInt32(Time / MaxSubstep));
    const double Dt = Time / Steps;
    const double SideSign = Side == 0 ? -1.0 : 1.0;
    const FVector PivotOffset = FVector::UpVector * PivotAboveEye;
    if (!bHookInitialized)
    {
        LastHarness = Harness;
        LastCenter = HarnessCenter;
        FollowCenter = HarnessCenter + PivotOffset;
        FollowVelocity = FVector::ZeroVector;
    }
    if (!Span && ActiveSpan)
        ReleaseHook(Hook, LastHarness);
    if (!Span && !bFreeInitialized)
    {
        const FVector RestRay = FVector(15, SideSign * 12, -40).GetSafeNormal();
        FreeEye = Harness + RestRay * FreeLengthCm;
        FreeVelocity = FVector::ZeroVector;
        FreeReach = FreeLengthCm;
        Hook.SetRotation(FreeOrientation(Harness, FreeEye));
        bFreeInitialized = true;
    }

    for (int32 Step = 1; Step <= Steps; ++Step)
    {
        const double Fraction = static_cast<double>(Step) / Steps;
        // Both hooks follow the same damped center, then take separate seats in
        // progression order. A descending run still starts at its first stop.
        const FVector DrivenCenter = FMath::Lerp(LastCenter, HarnessCenter, Fraction) + PivotOffset;
        FollowVelocity += ((DrivenCenter - FollowCenter) * 210.0 - FollowVelocity * 19.0) * Dt;
        FollowCenter += FollowVelocity * Dt;
        if (Span || Dt <= 0)
            continue;

        const FVector Pin = FMath::Lerp(LastHarness, Harness, Fraction);
        const FVector Before = FreeEye;
        const FVector Guide = Pin + FVector(17, SideSign * 12, 0);
        const FVector Acceleration((Guide.X-FreeEye.X) * 55.0, (Guide.Y-FreeEye.Y) * 50.0, -Gravity);
        FreeVelocity = (FreeVelocity + Acceleration * Dt) * FMath::Exp(-6.2 * Dt);
        FreeEye += FreeVelocity * Dt;
        FreeReach = FMath::Max(FreeLengthCm, FreeReach - 36.0 * Dt);
        FVector Relative = FreeEye - Pin;
        // The harness sits forward of the torso. Keep the metal outside it and
        // limit swing toward the rock to the fitted hold's free-air envelope.
        const double Correction = 170.0 * Dt;
        Relative.X += FMath::Clamp(FMath::Clamp(Relative.X, 4.0, 24.0) - Relative.X, -Correction, Correction);
        const double SideDistance = SideSign * Relative.Y;
        Relative.Y += SideSign * FMath::Clamp(FMath::Clamp(SideDistance, 2.0, 38.0) - SideDistance, -Correction, Correction);
        FreeEye = Pin + Relative.GetClampedToMaxSize(FreeReach);
        FreeVelocity = (FreeEye - Before) / Dt;
    }

    if (Span)
    {
        SeatOnCable(*Span, FollowCenter, Side, CableAlpha, CableDistance);
        CablePivot = Span->Sample(CableAlpha);
        const FVector CableAxis = Span->Tangent(CableAlpha).GetSafeNormal(SMALL_NUMBER, FVector::UpVector);
        const double SwingBlend = bHookInitialized ? 1.0 - FMath::Exp(-11.0 * Time) : 1.0;
        const FVector EyeEstimate = CablePivot - SwingLift * PivotAboveEye;
        const double Load = FMath::SmoothStep(AttachedRestLength - 4.0, AttachedRestLength + 16.0,
            FVector::Distance(Harness, EyeEstimate));
        const FVector Support = (CablePivot - Harness).GetSafeNormal();
        const double Pull = bFalling ? 0.32 + 2.0 * Load : 0.86 * Load;
        // Gravity turns the hook downward until a loaded lanyard pulls its eye
        // toward the harness. Keep the rotation damped through impact and recovery.
        const FVector Lift = (FVector::UpVector + FVector::ForwardVector * 0.12 + Support * Pull).GetSafeNormal();
        SwingLift = FMath::Lerp(SwingLift, Lift, SwingBlend).GetSafeNormal(SMALL_NUMBER, FVector::UpVector);
        // Keep the oval hanging against gravity on crosswise cable. On steep
        // cable it must tilt far enough for the wire to pass through the oval.
        const double MinimumTilt = FMath::DegreesToRadians(27.0 + (bFalling ? 15.0 : 7.0) * Load);
        const double MaxAlong = FMath::Cos(MinimumTilt);
        const double Along = FMath::Clamp(FVector::DotProduct(SwingLift, CableAxis), -MaxAlong, MaxAlong);
        const double Across = FMath::Sqrt(1.0 - Along * Along);
        const FVector ProjectedLift = FVector::VectorPlaneProject(SwingLift, CableAxis);
        const FVector PreviousUp = Hook.GetRotation().RotateVector(FVector::UpVector);
        const FVector PreviousRadial = FVector::VectorPlaneProject(PreviousUp, CableAxis).GetSafeNormal();
        FVector Radial = ProjectedLift.GetSafeNormal();
        if (Radial.IsNearlyZero())
            Radial = PreviousRadial;
        if (Radial.IsNearlyZero())
        {
            const FVector Fallback = FMath::Abs(CableAxis.X) < 0.9 ? FVector::ForwardVector : FVector::UpVector;
            Radial = FVector::VectorPlaneProject(Fallback, CableAxis).GetSafeNormal();
        }
        if (ActiveSpan == Span && !PreviousRadial.IsNearlyZero())
        {
            // On steep wire a small change in load can reverse a tiny radial
            // projection. Pivot the metal around the cable without flipping it.
            const FVector Sideways = FVector::CrossProduct(CableAxis, PreviousRadial);
            const double Twist = FMath::Atan2(FVector::DotProduct(Sideways, Radial),
                FVector::DotProduct(PreviousRadial, Radial));
            const double Torque = FMath::SmoothStep(0.02, 0.18, ProjectedLift.Size());
            const double Turn = FMath::Clamp(Twist * SwingBlend * Torque, -5.5 * Time, 5.5 * Time);
            Radial = PreviousRadial * FMath::Cos(Turn) + Sideways * FMath::Sin(Turn);
        }
        const FVector Up = CableAxis * Along + Radial * Across;
        FVector Normal = (CableAxis - Up * Along).GetSafeNormal();
        // The wire is an unoriented line. Pick the near side of the same plane
        // so shallow reversals don't flip the gate around zero slope.
        const FVector PreviousNormal = Hook.GetRotation().RotateVector(FVector::ForwardVector);
        if (FVector::DotProduct(Normal, PreviousNormal) < 0)
            Normal = -Normal;
        const FQuat Rotation = FRotationMatrix::MakeFromZX(Up, Normal).ToQuat();
        // Seat the cable against the inside of the top arc. The oblique cable's
        // distance to the arc is (6 - SeatZ) * sin(tilt), not its local Z gap.
        constexpr double SumOfRadiiAndClearance = 0.55 + FFerrataCableSpan::OuterRadiusCm + 0.06;
        LocalCablePoint = FVector(0, 0, 6.0 - SumOfRadiiAndClearance / Across);
        Hook = FTransform(Rotation, CablePivot - Rotation.RotateVector(LocalCablePoint));
        bFreeInitialized = false;
    }
    else
    {
        CableAlpha = CableDistance = -1;
        const FQuat Desired = FreeOrientation(Harness, FreeEye);
        const FQuat Rotation = FQuat::Slerp(Hook.GetRotation(), Desired, 1.0 - FMath::Exp(-9.5 * Time)).GetNormalized();
        // In free hang the attachment eye ends up above the carabiner's body.
        Hook = FTransform(Rotation, FreeEye - Rotation.RotateVector(HookEye()));
    }
    LastHarness = Harness;
    LastCenter = HarnessCenter;
    ActiveSpan = Span;
    bHookInitialized = true;
    return Hook;
}

void FFerrataLanyard::StepRope(float DeltaSeconds, const FVector& Harness, const FTransform& RenderedHook,
                              bool bLoaded, TArray<FVector>& Points)
{
    const FVector Eye = RenderedHook.TransformPosition(HookEye());
    const double Time = SimulatedTime(DeltaSeconds);
    const double Chord = FVector::Distance(Harness, Eye);
    // An elastic lanyard hangs in a loop when slack, and pays out as the attached
    // clip takes load. Favor the real endpoints over an impossible fixed length.
    const double Nominal = ActiveSpan ? AttachedRestLength : FreeLengthCm;
    const double Slack = bLoaded ? 0.45 : FMath::Clamp(Nominal - Chord, 1.2, 15.0);
    const double Target = Chord + Slack;
    if (!bRopeInitialized)
    {
        LastRopeHarness = Harness;
        LastRopeEye = Eye;
        RopeTargetLength = Target;
        const FVector Axis = (Eye - Harness).GetSafeNormal(SMALL_NUMBER, FVector::ForwardVector);
        const FVector Bow = FVector::VectorPlaneProject(-FVector::UpVector, Axis).GetSafeNormal(SMALL_NUMBER, -FVector::ForwardVector);
        const double Depth = FMath::Sqrt(FMath::Max(0.0, Target * Target - Chord * Chord)) * 0.30;
        for (int32 I = 0; I < RopePointCount; ++I)
        {
            const double T = static_cast<double>(I) / (RopePointCount - 1);
            RopePoints[I] = FMath::Lerp(Harness, Eye, T) + Bow * (4.0 * T * (1.0 - T) * Depth);
            RopeVelocity[I] = FVector::ZeroVector;
        }
        bRopeInitialized = true;
    }
    const int32 Steps = FMath::Max(1, FMath::CeilToInt32(Time / MaxSubstep));
    const double Dt = Time / Steps;
    for (int32 Step = 1; Step <= Steps; ++Step)
    {
        constexpr int32 Last = RopePointCount - 1;
        const double T = static_cast<double>(Step) / Steps;
        const FVector Pin = FMath::Lerp(LastRopeHarness, Harness, T);
        const FVector End = FMath::Lerp(LastRopeEye, Eye, T);
        const double SpanLength = FVector::Distance(Pin, End);
        RopeTargetLength = FMath::Clamp(FMath::Lerp(RopeTargetLength, Target, 1.0 - FMath::Exp(-20.0 * Dt)),
                                         SpanLength + 0.10, SpanLength + (bLoaded ? 1.0 : 18.0));
        const double Link = RopeTargetLength / Last;
        const double MaxX = FMath::Max(Pin.X, End.X) + 1.0;
        FVector Before[RopePointCount];
        RopePoints[0] = Pin;
        RopePoints[Last] = End;
        for (int32 I = 1; I < Last; ++I)
        {
            Before[I] = RopePoints[I];
            RopeVelocity[I] = (RopeVelocity[I] - FVector::UpVector * (Gravity * Dt)) * FMath::Exp(-8.0 * Dt);
            RopePoints[I] += RopeVelocity[I] * Dt;
        }
        // Alternate pass direction so neither end of the rope gets priority.
        for (int32 Pass = 0; Pass < 12; ++Pass)
        {
            for (int32 J = 0; J < Last; ++J)
            {
                const int32 I = Pass % 2 == 0 ? J : Last - 1 - J;
                const FVector Edge = RopePoints[I + 1] - RopePoints[I];
                const double Distance = Edge.Size();
                if (Distance <= SMALL_NUMBER)
                    continue;
                const FVector Repair = Edge * ((Distance - Link) / Distance);
                if (I > 0) RopePoints[I] += Repair * (I + 1 == Last ? 1.0 : 0.5);
                if (I + 1 < Last) RopePoints[I + 1] -= Repair * (I == 0 ? 1.0 : 0.5);
            }
            for (int32 I = 1; I < Last; ++I)
                RopePoints[I].X = FMath::Min(RopePoints[I].X, MaxX);
        }
        FVector Edges[Last];
        double ArcLength = 0;
        for (int32 I = 0; I < Last; ++I)
        {
            Edges[I] = RopePoints[I + 1] - RopePoints[I];
            ArcLength += Edges[I].Size();
        }
        const double ArcLimit = RopeTargetLength + 0.10;
        if (ArcLength > ArcLimit)
        {
            // A hard camera stop can stretch the whole chain before link repairs
            // converge. Contract it toward the pinned chord, preserving both eyes.
            const FVector ChordLink = (End - Pin) / Last;
            double Keep = (ArcLimit - SpanLength) / (ArcLength - SpanLength);
            double High = 1.0;
            for (int32 Iteration = 0; Iteration < 8; ++Iteration)
            {
                const double Trial = (Keep + High) * 0.5;
                double TrialLength = 0;
                for (const FVector& Edge : Edges)
                    TrialLength += FMath::Lerp(ChordLink, Edge, Trial).Size();
                if (TrialLength <= ArcLimit) Keep = Trial;
                else High = Trial;
            }
            for (int32 I = 1; I < Last; ++I)
                RopePoints[I] = FMath::Lerp(Pin + ChordLink * I, RopePoints[I], Keep);
        }
        if (Dt > 0)
            for (int32 I = 1; I < Last; ++I)
                RopeVelocity[I] = ((RopePoints[I] - Before[I]) / Dt).GetClampedToMaxSize(900.0);
    }
    LastRopeHarness = Harness;
    LastRopeEye = Eye;
    Points.SetNumUninitialized(RopePointCount);
    RopeLength = 0;
    for (int32 I = 0; I < RopePointCount; ++I)
    {
        Points[I] = RopePoints[I];
        if (I > 0) RopeLength += FVector::Distance(Points[I], Points[I - 1]);
    }
}
