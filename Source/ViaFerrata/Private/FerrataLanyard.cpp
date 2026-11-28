#include "FerrataLanyard.h"
#include "FerrataCarabiner.h"
#include "FerrataEnvironment.h"
#include "Math/RotationMatrix.h"

namespace
{
constexpr double Gravity = 981.0;
constexpr double MaxSubstep = 1.0 / 120.0;
constexpr double AttachedRestLength = 54.0;
constexpr double PivotAboveEye = 10.0;
const FVector DownwardAcceleration = -FVector::UpVector * Gravity;

double SimulatedTime(float Elapsed)
{
    return FMath::IsFinite(Elapsed) ? FMath::Clamp(static_cast<double>(Elapsed), 0.0, 0.125) : 0.0;
}

FQuat FreeOrientation(const FVector& Harness, const FVector& Eye, const FVector& Forward)
{
    const FVector Hanging = (Eye - Harness).GetSafeNormal(SMALL_NUMBER, -FVector::UpVector);
    return FRotationMatrix::MakeFromZX(Hanging, Forward).ToQuat();
}

struct FCableContactPath
{
    static constexpr int32 Pieces = FFerrataCableSpan::Pieces;
    FVector Points[Pieces + 1];
    double Distances[Pieces + 1]{};

    explicit FCableContactPath(const FFerrataCableSpan& Span)
    {
        Points[0] = Span.Start;
        for (int32 Piece = 1; Piece <= Pieces; ++Piece)
        {
            Points[Piece] = Span.Sample(static_cast<double>(Piece) / Pieces);
            Distances[Piece] = Distances[Piece - 1] + FVector::Distance(Points[Piece], Points[Piece - 1]);
        }
    }

    double Length() const { return Distances[Pieces]; }

    double ToAlpha(double Distance) const
    {
        for (int32 Piece = 0; Piece < Pieces; ++Piece)
        {
            const double Length = Distances[Piece + 1] - Distances[Piece];
            if (Distance <= Distances[Piece + 1] && Length > SMALL_NUMBER)
                return (Piece + (Distance - Distances[Piece]) / Length) / Pieces;
        }
        return 1.0;
    }

    double ToDistance(double Alpha) const
    {
        const double PiecePosition = FMath::Clamp(Alpha, 0.0, 1.0) * Pieces;
        const int32 Piece = FMath::Min(FMath::FloorToInt32(PiecePosition), Pieces - 1);
        return FMath::Lerp(Distances[Piece], Distances[Piece + 1], PiecePosition - Piece);
    }

    double ClosestDistance(const FVector& Target) const
    {
        double Distance = 0.0;
        double BestError = TNumericLimits<double>::Max();
        for (int32 Piece = 0; Piece < Pieces; ++Piece)
        {
            const FVector Edge = Points[Piece + 1] - Points[Piece];
            if (Edge.IsNearlyZero()) continue;
            const double Fraction = FMath::Clamp(FVector::DotProduct(Target - Points[Piece], Edge) / Edge.SizeSquared(),
                0.0, 1.0);
            const double Error = FVector::DistSquared(Target, Points[Piece] + Edge * Fraction);
            if (Error < BestError)
            {
                BestError = Error;
                Distance = FMath::Lerp(Distances[Piece], Distances[Piece + 1], Fraction);
            }
        }
        return Distance;
    }
};

FVector TetherPull(const FVector& ToPin, const FVector& RelativeVelocity, double RestLength,
                   double Stiffness, double Damping)
{
    const double Extension = ToPin.Size() - RestLength;
    if (Extension <= 0.0) return FVector::ZeroVector;
    const FVector Direction = ToPin.GetSafeNormal();
    const double ExtensionSpeed = FVector::DotProduct(RelativeVelocity, Direction);
    return Direction * FMath::Clamp(Stiffness * Extension + Damping * ExtensionSpeed, 0.0, 18000.0);
}

FQuat SwingStep(FVector& AngularVelocity, const FVector& Lever, const FVector& Acceleration,
                double EffectiveRadius, double Damping, double Dt)
{
    const FVector Torque = FVector::CrossProduct(Lever, Acceleration) / EffectiveRadius;
    AngularVelocity = ((AngularVelocity + Torque * Dt) * FMath::Exp(-Damping * Dt)).GetClampedToMaxSize(6.5);
    const double Speed = AngularVelocity.Size();
    return Speed > SMALL_NUMBER ? FQuat(AngularVelocity / Speed, Speed * Dt) : FQuat::Identity;
}

void FreeContact(FVector& Offset, FVector& RelativeVelocity, const FVector& Axis,
                 double Min, double Max, double CorrectionLimit)
{
    const double Position = FVector::DotProduct(Offset, Axis);
    if (Position < Min || Position > Max)
    {
        const double Correction = FMath::Clamp(Position, Min, Max) - Position;
        // If the hand releases the clip outside its hanging envelope, resolve
        // that initial offset over time. Ordinary impacts remove normal speed.
        Offset += Axis * FMath::Clamp(Correction, -CorrectionLimit, CorrectionLimit);
        const double NormalSpeed = FVector::DotProduct(RelativeVelocity, Axis);
        if (NormalSpeed * Correction < 0.0)
            RelativeVelocity -= Axis * NormalSpeed;
    }
}
}

FVector FFerrataLanyard::HookEye()
{
    return FerrataCarabiner::RopeEye();
}

void FFerrataLanyard::Reset()
{
    ActiveSpan = nullptr;
    ReleasedSpans = {};
    Hook = FTransform::Identity;
    BodyForward = FVector::ForwardVector;
    bHookInitialized = bFreeInitialized = bRopeInitialized = false;
    CableAlpha = CableDistance = -1;
    CableSpeed = 0.0;
    CablePivot = LocalCablePoint = FVector::ZeroVector;
    AngularVelocity = AttachedEyeVelocity = FVector::ZeroVector;
    SwingLift = FVector::UpVector;
    RopeLength = RopeTargetLength = 0;
}

void FFerrataLanyard::AdoptCableSeat(const FTransform& Seated, const FFerrataCableSpan* Span, double Alpha,
                                   const FVector& Harness)
{
    if (!Span) return;
    Hook = Seated;
    ActiveSpan = Span;
    ReleasedSpans = {};
    CableAlpha = FMath::Clamp(Alpha, 0.0, 1.0);
    CableDistance = FCableContactPath(*Span).ToDistance(CableAlpha);
    CableSpeed = 0.0;
    CablePivot = Span->Sample(CableAlpha);
    LocalCablePoint = Seated.InverseTransformPosition(CablePivot);
    LastHarness = Harness;
    AngularVelocity = AttachedEyeVelocity = FVector::ZeroVector;
    SwingLift = Seated.GetUnitAxis(EAxis::Z);
    bHookInitialized = true;
    bFreeInitialized = false;
}

void FFerrataLanyard::ReleaseHook(const FTransform& RenderedHook, const FVector& Harness, const FVector& EyeVelocity,
                                 const FFerrataCableSpan* PreviousSpan, const FFerrataCableSpan* NextSpan)
{
    Hook = RenderedHook;
    FreeEye = RenderedHook.TransformPosition(HookEye());
    FreeVelocity = EyeVelocity.GetClampedToMaxSize(650.0);
    // Give the elastic arm time to retract when it is released under tension.
    FreeReach = FMath::Max(FreeLengthCm, FVector::Distance(FreeEye, Harness));
    FreeAge = 0.0;
    LastHarness = Harness;
    bHookInitialized = true;
    bFreeInitialized = true;
    if (ActiveSpan) ReleasedSpans = {ActiveSpan, PreviousSpan, NextSpan};
    ActiveSpan = nullptr;
    CableAlpha = CableDistance = -1;
    CableSpeed = 0.0;
}

void FFerrataLanyard::SetSeatedPose(const FFerrataCableSpan& Span, double Load, double Time, bool bFalling,
                                  bool bKeepOrientation)
{
    CablePivot = Span.Sample(CableAlpha);
    const FVector Axis = Span.Tangent(CableAlpha).GetSafeNormal(SMALL_NUMBER, FVector::UpVector);
    // The cable must pass through the basket even when gravity hangs the clip
    // against a near-vertical span. Constrain tilt at that contact.
    const double MinTilt = FMath::DegreesToRadians(27.0 + (bFalling ? 15.0 : 7.0) * Load);
    const double MaxAlong = FMath::Cos(MinTilt);
    const double Along = FMath::Clamp(FVector::DotProduct(SwingLift, Axis), -MaxAlong, MaxAlong);
    const double Across = FMath::Sqrt(1.0 - Along * Along);
    const FVector ProjectedLift = FVector::VectorPlaneProject(SwingLift, Axis);
    const FVector PreviousRadial = FVector::VectorPlaneProject(Hook.GetUnitAxis(EAxis::Z), Axis).GetSafeNormal();
    FVector Radial = ProjectedLift.GetSafeNormal();
    if (Radial.IsNearlyZero()) Radial = PreviousRadial;
    if (Radial.IsNearlyZero())
    {
        const FVector Fallback = FMath::Abs(FVector::DotProduct(Axis, BodyForward)) < 0.9
            ? BodyForward : FVector::UpVector;
        Radial = FVector::VectorPlaneProject(Fallback, Axis).GetSafeNormal();
    }
    if (bKeepOrientation && !PreviousRadial.IsNearlyZero())
    {
        // Projecting nearly parallel vectors can reverse their azimuth. Cap
        // contact rotation about the wire so the gate cannot flip instantly.
        const FVector Sideways = FVector::CrossProduct(Axis, PreviousRadial);
        const double Twist = FMath::Atan2(FVector::DotProduct(Sideways, Radial), FVector::DotProduct(PreviousRadial, Radial));
        const double Turn = FMath::Clamp(Twist, -5.5 * Time, 5.5 * Time);
        Radial = PreviousRadial * FMath::Cos(Turn) + Sideways * FMath::Sin(Turn);
    }
    const FVector Up = Axis * Along + Radial * Across;
    FVector Normal = (Axis - Up * Along).GetSafeNormal();
    const FVector NormalReference = bHookInitialized ? Hook.GetUnitAxis(EAxis::X) : BodyForward;
    if (FVector::DotProduct(Normal, NormalReference) < 0)
        Normal = -Normal;
    const FQuat Rotation = FRotationMatrix::MakeFromZX(Up, Normal).ToQuat();
    LocalCablePoint = FerrataCarabiner::SeatPoint(Across, Span.RadiusCm);
    Hook = FTransform(Rotation, CablePivot - Rotation.RotateVector(LocalCablePoint));
}

void FFerrataLanyard::StepFree(double Dt, const FVector& Pin, const FVector& PinVelocity, double SideSign)
{
    const FTransform Before = Hook;
    const FVector PreviousVelocity = FreeVelocity;
    FreeReach = FMath::Max(FreeLengthCm, FreeReach - 52.0 * Dt);
    const FVector Pull = TetherPull(Pin - FreeEye, PinVelocity - FreeVelocity, FreeReach - 3.5, 280.0, 15.0);
    FreeVelocity = (FreeVelocity + (DownwardAcceleration + Pull) * Dt) * FMath::Exp(-1.7 * Dt);
    FreeEye += FreeVelocity * Dt;

    // The harness lies in front of the body. Keep the hook within its local
    // free-air envelope, with contact impulses at the torso and wall limits.
    FreeAge = FMath::Min(FreeAge + Dt, 0.18);
    const double Correction = 190.0 * Dt * FMath::SmoothStep(0.0, 0.18, FreeAge);
    const FVector Outside = FVector::CrossProduct(FVector::UpVector, BodyForward) * SideSign;
    FVector FromPin = FreeEye - Pin;
    FVector RelativeVelocity = FreeVelocity - PinVelocity;
    FreeContact(FromPin, RelativeVelocity, BodyForward, -2.0, 9.0, Correction);
    FreeContact(FromPin, RelativeVelocity, Outside, 1.5, FreeReach, Correction);
    FreeEye = Pin + FromPin;
    FreeVelocity = PinVelocity + RelativeVelocity;
    const double Chord = FromPin.Size();
    if (Chord > FreeReach)
    {
        const FVector Direction = FromPin / Chord;
        FreeEye = Pin + Direction * FreeReach;
        const double OutwardSpeed = FVector::DotProduct(FreeVelocity - PinVelocity, Direction);
        FreeVelocity -= Direction * FMath::Max(0.0, OutwardSpeed);
    }

    // The eye is the hinge for the clip body. Its acceleration during a
    // catch or a hip shift changes the torque on the hanging mass.
    const FVector EffectiveGravity = DownwardAcceleration
        - ((FreeVelocity - PreviousVelocity) / Dt).GetClampedToMaxSize(2500.0);
    const FVector Bias = BodyForward * 9.0 + Outside * 30.0;
    const FQuat Swing = SwingStep(AngularVelocity, Hook.GetUnitAxis(EAxis::Z), EffectiveGravity + Bias, 5.8, 8.0, Dt);
    const FQuat Rotation = (Swing * Hook.GetRotation()).GetNormalized();
    Hook = FTransform(Rotation, FreeEye - Rotation.RotateVector(HookEye()));
    if (ReleasedSpans[0]) ResolveReleasedWireContact(Before);
}

void FFerrataLanyard::ResolveReleasedWireContact(const FTransform& Before)
{
    constexpr int32 Pieces = FFerrataCableSpan::Pieces;
    struct FWirePiece { FVector Start, End; double Radius; };
    FWirePiece Nearby[3 * Pieces];
    int32 Count = 0;
    for (const FFerrataCableSpan* Wire : ReleasedSpans)
    {
        if (!Wire) continue;
        FVector Start = Wire->Start;
        const double ApproachRadius = FerrataCarabiner::BodyHalfHeight + FerrataCarabiner::SleeveRadius + Wire->RadiusCm + 0.15;
        for (int32 Piece = 0; Piece < Pieces; ++Piece)
        {
            const FVector End = Wire->Sample(static_cast<double>(Piece + 1) / Pieces);
            FVector OnSweep, OnWire;
            FMath::SegmentDistToSegmentSafe(Before.GetLocation(), Hook.GetLocation(), Start, End, OnSweep, OnWire);
            if (FVector::DistSquared(OnSweep, OnWire) < ApproachRadius * ApproachRadius)
                Nearby[Count++] = {Start, End, Wire->RadiusCm};
            Start = End;
        }
    }
    if (Count == 0) return;

    const FVector PreviousEye = Before.TransformPosition(HookEye());
    const FQuat PreviousRotation = Before.GetRotation();
    const FQuat Rotation = Hook.GetRotation();
    const auto PoseAt = [&](double T) {
        const FQuat Orientation = FQuat::Slerp(PreviousRotation, Rotation, T).GetNormalized();
        return FTransform(Orientation, FMath::Lerp(PreviousEye, FreeEye, T) - Orientation.RotateVector(HookEye()));
    };
    const auto Obstructed = [&](const FTransform& Pose) {
        const FFerrataClipPassagePose ClosedClip{Pose, 0.0, true, false};
        for (int32 I = 0; I < Count; ++I)
            if (FerrataCarabiner::MeasureWireGap(ClosedClip, Nearby[I].Start, Nearby[I].End, Nearby[I].Radius) < 0.015)
                return true;
        return false;
    };
    // A release can move several centimetres per step. Sweep the closed metal
    // body and sleeve in increments smaller than their combined wire clearance.
    const double Travel = FVector::Distance(PreviousEye, FreeEye)
        + (2.0 * FerrataCarabiner::BodyHalfHeight + FerrataCarabiner::BodyRadius) * PreviousRotation.AngularDistance(Rotation);
    const int32 Samples = FMath::Clamp(FMath::CeilToInt32(Travel / 0.45), 1, 32);
    for (int32 Sample = 1; Sample <= Samples; ++Sample)
    {
        double High = static_cast<double>(Sample) / Samples;
        if (!Obstructed(PoseAt(High))) continue;
        double Low = static_cast<double>(Sample - 1) / Samples;
        for (int32 Iteration = 0; Iteration < 5; ++Iteration)
        {
            const double Mid = (High + Low) * 0.5;
            if (Obstructed(PoseAt(Mid))) High = Mid;
            else Low = Mid;
        }
        Hook = PoseAt(Low);
        const FVector ImpactEye = Hook.TransformPosition(HookEye());
        const FVector Remaining = FreeEye - ImpactEye;
        const FVector Center = Hook.GetLocation();
        FVector Normal = FVector::ZeroVector;
        FVector WireAxis = FVector::UpVector;
        double Gap = TNumericLimits<double>::Max();
        const FFerrataClipPassagePose ClosedClip{Hook, 0.0, true, false};
        for (int32 I = 0; I < Count; ++I)
        {
            FVector Direction;
            const double Distance = FerrataCarabiner::MeasureWireGap(ClosedClip, Nearby[I].Start, Nearby[I].End,
                Nearby[I].Radius, &Direction);
            if (Distance < Gap)
            {
                Gap = Distance;
                Normal = Direction;
                WireAxis = (Nearby[I].End - Nearby[I].Start).GetSafeNormal();
            }
        }
        const double ImpactSpeed = FMath::Min(FVector::DotProduct(FreeVelocity, Normal), 0.0);
        FreeVelocity -= 1.10 * ImpactSpeed * Normal;
        AngularVelocity *= 0.4;
        // Keep moving down or around the cable after the impact. Holding the
        // whole pose at first contact would make the ring stick to the wire.
        const FVector Unblocked = Remaining - Normal * FMath::Min(0.0, FVector::DotProduct(Remaining, Normal));
        const FVector Around = FVector::CrossProduct(WireAxis, Normal);
        const double Outside = FVector::DotProduct(Around, -BodyForward);
        const FVector Bias = FMath::Sign(Outside) * 0.08 * Around + 0.035 * Normal;
        for (double Fraction : {1.0, 0.5, 0.25})
        {
            const FTransform Slide(Hook.GetRotation(), Center + (Unblocked + Bias) * Fraction);
            if (Obstructed(Slide)) continue;
            Hook = Slide;
            break;
        }
        FreeEye = Hook.TransformPosition(HookEye());
        return;
    }
}

FTransform FFerrataLanyard::StepHook(float DeltaSeconds, const FVector& Harness, const FVector& HarnessCenter, int32 Side,
                                    const FFerrataCableSpan* Span, bool bFalling, const FFerrataLanyard* Adjacent)
{
    const double Time = SimulatedTime(DeltaSeconds);
    const int32 Steps = FMath::Max(1, FMath::CeilToInt32(Time / MaxSubstep));
    const double Dt = Time / Steps;
    const double SideSign = Side == 0 ? -1.0 : 1.0;
    // The pins are on either side of the harness and rotate with the torso.
    const FVector HipRight = (Harness - HarnessCenter) * SideSign;
    BodyForward = FVector::CrossProduct(HipRight, FVector::UpVector).GetSafeNormal(SMALL_NUMBER, BodyForward);
    if (!bHookInitialized) LastHarness = Harness;
    const FVector PinVelocity = Time > SMALL_NUMBER
        ? ((Harness - LastHarness) / Time).GetClampedToMaxSize(650.0) : FVector::ZeroVector;
    if (!Span)
    {
        if (ActiveSpan) ReleaseHook(Hook, LastHarness, AttachedEyeVelocity);
        if (!bFreeInitialized)
        {
            const FVector Outside = FVector::CrossProduct(FVector::UpVector, BodyForward) * SideSign;
            const FVector RestRay = (BodyForward * 4.0 + Outside * 6.0 - FVector::UpVector * 40.0).GetSafeNormal();
            FreeEye = Harness + RestRay * FreeLengthCm;
            FreeVelocity = FVector::ZeroVector;
            FreeReach = FreeLengthCm;
            FreeAge = 0.18;
            AngularVelocity = FVector::ZeroVector;
            const FQuat Rotation = FreeOrientation(Harness, FreeEye, BodyForward);
            Hook = FTransform(Rotation, FreeEye - Rotation.RotateVector(HookEye()));
            bFreeInitialized = true;
        }
        for (int32 Step = 1; Step <= Steps && Dt > SMALL_NUMBER; ++Step)
            StepFree(Dt, FMath::Lerp(LastHarness, Harness, static_cast<double>(Step) / Steps), PinVelocity, SideSign);
        LastHarness = Harness;
        bHookInitialized = true;
        return Hook;
    }

    const FCableContactPath Path(*Span);
    const double Margin = FMath::Min(12.0, Path.Length() * 0.2);
    // Keep the clips apart whenever the seats fit between the two anchor stops.
    const double Gap = FMath::Min(15.0, Path.Length() - 2.0 * Margin);
    double Min = Margin + (Side == 0 ? 0.0 : Gap);
    double Max = Path.Length() - Margin - (Side == 0 ? Gap : 0.0);
    if (Adjacent && Adjacent->ActiveSpan == Span)
    {
        // The left clip occupies the earlier seat in progression order. The
        // other clip is a unilateral stop, just like the cable anchors.
        if (Side == 0) Max = FMath::Clamp(Adjacent->CableDistance - Gap, Min, Max);
        else Min = FMath::Clamp(Adjacent->CableDistance + Gap, Min, Max);
    }
    if (ActiveSpan != Span)
    {
        const double Nearest = Path.ClosestDistance(HarnessCenter + FVector::UpVector * PivotAboveEye);
        CableDistance = FMath::Clamp(Nearest + SideSign * Gap * 0.5, Min, Max);
        CableAlpha = Path.ToAlpha(CableDistance);
        CableSpeed = 0.0;
        AngularVelocity = AttachedEyeVelocity = FVector::ZeroVector;
        SwingLift = (FVector::UpVector + BodyForward * 0.18).GetSafeNormal();
        SetSeatedPose(*Span, 0.0, 0.0, bFalling, false);
    }
    const FVector InitialEye = Hook.TransformPosition(HookEye());
    constexpr double RestLength = AttachedRestLength - 6.0;
    for (int32 Step = 1; Step <= Steps; ++Step)
    {
        const FVector Axis = Span->Tangent(CableAlpha).GetSafeNormal(SMALL_NUMBER, FVector::UpVector);
        const FVector Pin = FMath::Lerp(LastHarness, Harness, static_cast<double>(Step) / Steps);
        const FVector ToPin = Pin - Hook.TransformPosition(HookEye());
        const FVector Pull = TetherPull(ToPin, PinVelocity - Axis * CableSpeed, RestLength, 155.0, 9.0);
        const FVector Force = DownwardAcceleration + Pull;
        const double Along = FVector::DotProduct(Force, Axis);
        const double Normal = (Force - Axis * Along).Size();
        // Move the signed speed toward zero by the opposing contact impulse.
        // Static friction holds a slack clip on a shallow span until pulled.
        const double Drag = Normal * (FMath::Abs(CableSpeed) < 1.0 ? 0.22 : 0.15) * Dt;
        const double Driven = CableSpeed + Along * Dt;
        const double Magnitude = FMath::Clamp(FMath::Abs(Driven) - Drag, 0.0, 420.0);
        CableSpeed = FMath::Sign(Driven) * Magnitude * FMath::Exp(-4.8 * Dt);
        const double Predicted = CableDistance + CableSpeed * Dt;
        const double PreviousDistance = CableDistance;
        CableDistance = FMath::Clamp(Predicted, Min, Max);
        if (CableDistance != Predicted) CableSpeed = 0.0;
        CableAlpha = Path.ToAlpha(CableDistance);
        if (Dt <= SMALL_NUMBER && CableDistance == PreviousDistance) break;

        // The small sideways reaction against the cable keeps the unloaded
        // basket facing consistently when gravity is parallel to that span.
        const FVector Reaction = -BodyForward * 125.0;
        const FQuat Swing = SwingStep(AngularVelocity, -SwingLift,
            DownwardAcceleration + Reaction + 0.64 * Pull, 7.7, 13.0, Dt);
        SwingLift = Swing.RotateVector(SwingLift).GetSafeNormal(SMALL_NUMBER, FVector::UpVector);
        const double Load = FMath::SmoothStep(RestLength, RestLength + 20.0, ToPin.Size());
        SetSeatedPose(*Span, Load, Dt, bFalling, true);
    }
    if (Time > SMALL_NUMBER) AttachedEyeVelocity = (Hook.TransformPosition(HookEye()) - InitialEye) / Time;
    LastHarness = Harness;
    ActiveSpan = Span;
    ReleasedSpans = {};
    bHookInitialized = true;
    bFreeInitialized = false;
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
        const FVector Axis = (Eye - Harness).GetSafeNormal(SMALL_NUMBER, BodyForward);
        const FVector Bow = FVector::VectorPlaneProject(-FVector::UpVector, Axis).GetSafeNormal(SMALL_NUMBER, -BodyForward);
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
        const double MaxForward = FMath::Max(0.0, FVector::DotProduct(End - Pin, BodyForward)) + 1.0;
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
            {
                const double Excess = FVector::DotProduct(RopePoints[I] - Pin, BodyForward) - MaxForward;
                RopePoints[I] -= BodyForward * FMath::Max(0.0, Excess);
            }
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
