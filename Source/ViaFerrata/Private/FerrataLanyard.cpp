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
// Even during rethreading the pivot is at most 5.25 cm from the clip center.
constexpr double PostClearance = 5.25 + FerrataCarabiner::BodyHalfHeight + FerrataCarabiner::SleeveRadius
    + FFerrataCableSpan::PostRadiusCm;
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

    double PostStop(const FVector& Mount, int32 Endpoint, int32 Direction) const
    {
        const FVector& Root = Points[Endpoint];
        // Find the furthest section intercepted by the anchor's clearance
        // capsule, even when the wire curves back toward a sloping post.
        for (int32 Offset = Pieces - 1; Offset >= 0; --Offset)
        {
            const int32 A = Endpoint + Offset * Direction;
            const int32 B = A + Direction;
            const double Length = FMath::Abs(Distances[B] - Distances[A]);
            if (Length <= SMALL_NUMBER) continue;
            FVector OnPath, OnPost;
            FMath::SegmentDistToSegmentSafe(Points[A], Points[B], Root, Mount, OnPath, OnPost);
            if (FVector::DistSquared(OnPath, OnPost) > PostClearance * PostClearance) continue;
            if (FMath::PointDistToSegmentSquared(Points[B], Root, Mount) <= PostClearance * PostClearance)
                return Distances[B];
            double Inside = FVector::Distance(OnPath, Points[A]) / Length;
            double Outside = 1.0;
            for (int32 Iteration = 0; Iteration < 10; ++Iteration)
            {
                const double Mid = (Inside + Outside) * 0.5;
                if (FMath::PointDistToSegmentSquared(FMath::Lerp(Points[A], Points[B], Mid), Root, Mount)
                    <= PostClearance * PostClearance)
                    Inside = Mid;
                else Outside = Mid;
            }
            return FMath::Lerp(Distances[A], Distances[B], Outside);
        }
        return Distances[Endpoint];
    }
};

struct FCableMember { FVector Start, End; double Radius; };

template<class Visitor>
void VisitCableMembers(const FFerrataCableSpan& Span, const Visitor& Visit)
{
    FVector Start = Span.Start;
    for (int32 Piece = 1; Piece <= FFerrataCableSpan::Pieces; ++Piece)
    {
        const FVector End = Span.Sample(static_cast<double>(Piece) / FFerrataCableSpan::Pieces);
        Visit(FCableMember{Start, End, Span.RadiusCm});
        Start = End;
    }
    if (Span.StartMount.IsSet()) Visit(FCableMember{Span.Start, Span.StartMount.GetValue(), Span.PostRadiusCm});
    if (Span.EndMount.IsSet()) Visit(FCableMember{Span.End, Span.EndMount.GetValue(), Span.PostRadiusCm});
}

bool SeparateRopeLink(FVector& A, FVector& B, const FCableMember& Metal, const FVector& FallbackNormal,
                      double UnstitchedFraction, bool bFirst, bool bLast, const FVector* ClipFace = nullptr)
{
    const double Clearance = Metal.Radius + FFerrataLanyard::RopeRadiusCm + 0.02;
    const FVector Edge = B - A;
    const double LengthSquared = Edge.SizeSquared();
    if (LengthSquared <= SMALL_NUMBER) return false;
    const FVector End = A + Edge * UnstitchedFraction;
    // A bounding sphere rejects the majority of wire and carabiner segments.
    if (FMath::PointDistToSegmentSquared((Metal.Start + Metal.End) * 0.5, A, End)
        > FMath::Square(0.5 * FVector::Distance(Metal.Start, Metal.End) + Clearance))
        return false;

    FVector OnRope, OnMetal;
    FMath::SegmentDistToSegmentSafe(A, End, Metal.Start, Metal.End, OnRope, OnMetal);
    const FVector Separation = OnRope - OnMetal;
    if (Separation.SizeSquared() >= Clearance * Clearance) return false;
    const double Along = FMath::Clamp(FVector::DotProduct(OnRope - A, Edge) / LengthSquared, 0.0, 1.0);
    const double WeightA = bFirst ? 0.0 : 1.0 - Along;
    const double WeightB = bLast ? 0.0 : Along;
    const double Weight = (1.0 - Along) * WeightA + Along * WeightB;
    if (Weight <= SMALL_NUMBER) return false;

    FVector Correction;
    if (ClipFace)
    {
        // A rope in the plane of the basket wraps around a face of the metal.
        const double IntoFace = FVector::DotProduct(Separation, *ClipFace);
        const FVector Direction = IntoFace < -0.05 ? -*ClipFace : *ClipFace;
        const double Across = FVector::DotProduct(Separation, Direction);
        const double Move = FMath::Sqrt(FMath::Max(0.0, Clearance * Clearance - (Separation.SizeSquared() - Across * Across))) - Across;
        Correction = Direction * Move;
    }
    else
    {
        const double Length = Separation.Size();
        Correction = Separation.GetSafeNormal(SMALL_NUMBER, FallbackNormal) * (Clearance - Length);
    }
    A += Correction * (WeightA / Weight);
    B += Correction * (WeightB / Weight);
    return true;
}

bool ResolveRopeContact(FVector* Points, const FTransform& Clip, double GateAngle, const FCableMember* Members,
                        int32 MemberCount, const FVector& Outward)
{
    constexpr int32 Last = FFerrataLanyard::RopePointCount - 1;
    const FVector Normal = Clip.GetUnitAxis(EAxis::X);
    const FVector Facing = Normal * FMath::Sign(FVector::DotProduct(Points[0] - Clip.GetLocation(), Normal));
    const auto Gate = FerrataCarabiner::GetGate(GateAngle);
    FCableMember ClipMembers[FerrataCarabiner::BodyPointCount + 1];
    ClipMembers[0] = {Clip.TransformPosition(Gate.Hinge), Clip.TransformPosition(Gate.Tip), FerrataCarabiner::GateRadius};
    ClipMembers[1] = {Clip.TransformPosition(Gate.SleeveStart), Clip.TransformPosition(Gate.SleeveEnd), FerrataCarabiner::SleeveRadius};
    FVector Previous = Clip.TransformPosition(FerrataCarabiner::BodyPoint(0));
    for (int32 I = 1; I < FerrataCarabiner::BodyPointCount; ++I)
    {
        const FVector Current = Clip.TransformPosition(FerrataCarabiner::BodyPoint(I));
        ClipMembers[I + 1] = {Previous, Current, FerrataCarabiner::BodyRadius};
        Previous = Current;
    }

    bool bContact = false;
    for (int32 Pass = 0; Pass < 8; ++Pass)
    {
        double SeamRemaining = FFerrataLanyard::EyeSeamCm;
        bool bAdjusted = false;
        for (int32 I = Last - 1; I >= 0; --I)
        {
            FVector& A = Points[I];
            FVector& B = Points[I + 1];
            const bool bFirst = I == 0;
            const bool bLast = I + 1 == Last;
            for (int32 Member = 0; Member < MemberCount; ++Member)
                bAdjusted |= SeparateRopeLink(A, B, Members[Member], Outward, 1.0, bFirst, bLast);
            const double LinkLength = FVector::Distance(A, B);
            if (LinkLength > SeamRemaining && LinkLength > SMALL_NUMBER
                && FMath::PointDistToSegmentSquared(Clip.GetLocation(), A, B) < FMath::Square(7.5))
            {
                const double Fraction = 1.0 - SeamRemaining / LinkLength;
                for (const FCableMember& Member : ClipMembers)
                    bAdjusted |= SeparateRopeLink(A, B, Member, Facing, Fraction, bFirst, bLast, &Facing);
            }
            SeamRemaining = FMath::Max(0.0, SeamRemaining - FVector::Distance(A, B));
        }
        if (!bAdjusted) break;
        bContact = true;
    }
    return bContact;
}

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

void FFerrataLanyard::SetSeatedPose(const FFerrataCableSpan& Span, double Load, double Time, double FaceSign,
                                  bool bFalling, bool bKeepOrientation)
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
    const FVector NormalReference = bHookInitialized ? Hook.GetUnitAxis(EAxis::X) * FaceSign : BodyForward;
    if (FVector::DotProduct(Normal, NormalReference) < 0)
        Normal = -Normal;
    const FQuat Rotation = FRotationMatrix::MakeFromZX(Up, Normal * FaceSign).ToQuat();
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
    FCableMember Nearby[3 * (FFerrataCableSpan::Pieces + 2)];
    int32 Count = 0;
    for (const FFerrataCableSpan* Wire : ReleasedSpans)
    {
        if (!Wire) continue;
        VisitCableMembers(*Wire, [&](const FCableMember& Member) {
            const double ApproachRadius = FerrataCarabiner::BodyHalfHeight + FerrataCarabiner::SleeveRadius + Member.Radius + 0.15;
            FVector OnSweep, OnWire;
            FMath::SegmentDistToSegmentSafe(Before.GetLocation(), Hook.GetLocation(), Member.Start, Member.End, OnSweep, OnWire);
            if (FVector::DistSquared(OnSweep, OnWire) < ApproachRadius * ApproachRadius)
                Nearby[Count++] = Member;
        });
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
        FVector ContactPoint = ImpactEye;
        double Gap = TNumericLimits<double>::Max();
        const FFerrataClipPassagePose ClosedClip{Hook, 0.0, true, false};
        for (int32 I = 0; I < Count; ++I)
        {
            FVector Direction;
            FVector Surface;
            const double Distance = FerrataCarabiner::MeasureWireGap(ClosedClip, Nearby[I].Start, Nearby[I].End,
                Nearby[I].Radius, &Direction, &Surface);
            if (Distance < Gap)
            {
                Gap = Distance;
                Normal = Direction;
                WireAxis = (Nearby[I].End - Nearby[I].Start).GetSafeNormal();
                ContactPoint = Surface;
            }
        }
        // The contact impulse changes both translation and spin about the eye.
        // A glancing blow on the nose can roll the clip off the steel.
        constexpr double InverseInertia = 1.0 / (5.8 * 5.8);
        const FVector Moment = FVector::CrossProduct(ContactPoint - ImpactEye, Normal);
        const double NormalSpeed = FVector::DotProduct(FreeVelocity, Normal) + FVector::DotProduct(AngularVelocity, Moment);
        const double Impulse = -1.10 * FMath::Min(NormalSpeed, 0.0) / (1.0 + InverseInertia * Moment.SizeSquared());
        FreeVelocity += Normal * Impulse;
        AngularVelocity = (AngularVelocity + Moment * (Impulse * InverseInertia)) * 0.80;
        // Keep moving down or around the cable after the impact. Holding the
        // whole pose at first contact would make the ring stick to the wire.
        const FVector Unblocked = Remaining - Normal * FMath::Min(0.0, FVector::DotProduct(Remaining, Normal));
        const FVector Around = FVector::CrossProduct(WireAxis, Normal);
        const double Outside = FVector::DotProduct(Around, -BodyForward);
        const FVector Bias = FMath::Sign(Outside) * 0.08 * Around + 0.035 * Normal;
        // At a corner, a second steel member can block the combined slide.
        // Try the sideways escape and normal separation on their own as well.
        for (const FVector& Movement : {Unblocked + Bias, Bias, Normal * 0.12})
        {
            for (double Fraction : {1.0, 0.5, 0.25})
            {
                const FTransform Slide(Hook.GetRotation(), Center + Movement * Fraction);
                if (Obstructed(Slide)) continue;
                Hook = Slide;
                FreeEye = Hook.TransformPosition(HookEye());
                return;
            }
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
    // The right hand takes the opposite face of the basket. Turn its metal
    // about the long axis so the wire bearing and lanyard eye stay in place.
    const double FaceSign = -SideSign;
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
            const FQuat Rotation = FreeOrientation(Harness, FreeEye, BodyForward * FaceSign);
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
    const double SafeStart = Span->StartMount.IsSet() ? Path.PostStop(Span->StartMount.GetValue(), 0, 1) : Margin;
    const double SafeEnd = Span->EndMount.IsSet() ? Path.PostStop(Span->EndMount.GetValue(), FCableContactPath::Pieces, -1)
        : Path.Length() - Margin;
    const double Midpoint = (SafeStart + SafeEnd) * 0.5;
    const double Start = FMath::Min(SafeStart, Midpoint);
    const double End = FMath::Max(SafeEnd, Midpoint);
    // Keep the clips apart whenever the seats fit between the two anchor stops.
    const double Gap = FMath::Min(15.0, End - Start);
    double Min = Start + (Side == 0 ? 0.0 : Gap);
    double Max = End - (Side == 0 ? Gap : 0.0);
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
        SetSeatedPose(*Span, 0.0, 0.0, FaceSign, bFalling, false);
    }
    const FVector InitialEye = Hook.TransformPosition(HookEye());
    for (int32 Step = 1; Step <= Steps; ++Step)
    {
        const FVector Axis = Span->Tangent(CableAlpha).GetSafeNormal(SMALL_NUMBER, FVector::UpVector);
        const FVector Pin = FMath::Lerp(LastHarness, Harness, static_cast<double>(Step) / Steps);
        const FVector ToPin = Pin - Hook.TransformPosition(HookEye());
        // The line must reach the same length in the force and rope solvers
        // before it pulls a weighted clip back uphill.
        const FVector Pull = TetherPull(ToPin, PinVelocity - Axis * CableSpeed, AttachedRestLength, 155.0, 9.0);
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
        const double Load = FMath::SmoothStep(AttachedRestLength, AttachedRestLength + 20.0, ToPin.Size());
        SetSeatedPose(*Span, Load, Dt, FaceSign, bFalling, true);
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
                              bool bLoaded, TArray<FVector>& Points, double GateAngleDegrees,
                              const FFerrataCableSpan* CarrySpan)
{
    const FVector Eye = RenderedHook.TransformPosition(HookEye());
    const double Time = SimulatedTime(DeltaSeconds);
    const double Chord = FVector::Distance(Harness, Eye);
    // An elastic lanyard hangs in a loop when slack, and pays out as the attached
    // clip takes load. Favor the real endpoints over an impossible fixed length.
    const double Nominal = ActiveSpan ? AttachedRestLength : FreeLengthCm;
    const double Slack = bLoaded ? 0.20 : FMath::Clamp(Nominal - Chord, 0.10, 15.0);
    const double Target = Chord + Slack;
    if (!bRopeInitialized)
    {
        LastRopeHarness = Harness;
        LastRopeEye = Eye;
        LastRopeOrientation = RenderedHook.GetRotation();
        LastRopeGate = GateAngleDegrees;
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
    const FFerrataCableSpan* Spans[] = {ActiveSpan, CarrySpan, ReleasedSpans[0], ReleasedSpans[1], ReleasedSpans[2]};
    FCableMember Members[UE_ARRAY_COUNT(Spans) * (FFerrataCableSpan::Pieces + 2)];
    int32 MemberCount = 0;
    for (int32 I = 0; I < UE_ARRAY_COUNT(Spans); ++I)
    {
        const FFerrataCableSpan* Span = Spans[I];
        if (!Span) continue;
        bool bVisited = false;
        for (int32 J = 0; J < I; ++J) bVisited |= Span == Spans[J];
        if (bVisited) continue;
        VisitCableMembers(*Span, [&](const FCableMember& Member) {
            FVector OnRope, OnCable;
            FMath::SegmentDistToSegmentSafe(Harness, Eye, Member.Start, Member.End, OnRope, OnCable);
            if (FVector::DistSquared(OnRope, OnCable) <= FMath::Square(45.0)) Members[MemberCount++] = Member;
        });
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
        const FQuat Rotation = FQuat::Slerp(LastRopeOrientation, RenderedHook.GetRotation(), T).GetNormalized();
        const FTransform Clip(Rotation, End - Rotation.RotateVector(HookEye()));
        const double Gate = FMath::Lerp(LastRopeGate, GateAngleDegrees, T);
        if (ResolveRopeContact(RopePoints, Clip, Gate, Members, MemberCount, -BodyForward))
        {
            // A loaded wrap takes more lanyard to reach the same two pins.
            double WrappedLength = 0.0;
            for (int32 I = 0; I < Last; ++I) WrappedLength += FVector::Distance(RopePoints[I], RopePoints[I + 1]);
            RopeTargetLength = FMath::Max(RopeTargetLength, WrappedLength - 0.10);
        }
        if (Dt > 0)
            for (int32 I = 1; I < Last; ++I)
                RopeVelocity[I] = ((RopePoints[I] - Before[I]) / Dt).GetClampedToMaxSize(900.0);
    }
    LastRopeHarness = Harness;
    LastRopeEye = Eye;
    LastRopeOrientation = RenderedHook.GetRotation();
    LastRopeGate = GateAngleDegrees;
    Points.SetNumUninitialized(RopePointCount);
    RopeLength = 0;
    for (int32 I = 0; I < RopePointCount; ++I)
    {
        Points[I] = RopePoints[I];
        if (I > 0) RopeLength += FVector::Distance(Points[I], Points[I - 1]);
    }
}
