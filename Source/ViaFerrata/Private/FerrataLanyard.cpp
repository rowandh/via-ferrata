#include "FerrataLanyard.h"
#include "FerrataCarabiner.h"
#include "FerrataEnvironment.h"
#include "Math/RotationMatrix.h"

namespace
{
constexpr double Gravity = 981.0;
constexpr double MaxSubstep = 1.0 / 120.0;
constexpr double PivotAboveEye = 10.0;
constexpr double ContactGap = 0.02;
constexpr double ClipRadius = FerrataCarabiner::BodyHalfHeight + FerrataCarabiner::SleeveRadius;
// Even during rethreading the pivot is at most 5.25 cm from the clip center.
constexpr double PostClearance = 5.25 + ClipRadius + FFerrataCableSpan::PostRadiusCm;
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

using FCableMember = FFerrataRopeObstacle;
using FClipMembers = std::array<FCableMember, FerrataCarabiner::BodyPointCount + 1>;

FClipMembers MakeClipMembers(const FTransform& Clip, double GateAngle)
{
    const auto Gate = FerrataCarabiner::GetGate(GateAngle);
    FClipMembers Members;
    Members[0] = {Clip.TransformPosition(Gate.Hinge), Clip.TransformPosition(Gate.Tip), FerrataCarabiner::GateRadius};
    Members[1] = {Clip.TransformPosition(Gate.SleeveStart), Clip.TransformPosition(Gate.SleeveEnd), FerrataCarabiner::SleeveRadius};
    FVector Previous = Clip.TransformPosition(FerrataCarabiner::BodyPoint(0));
    for (int32 I = 1; I < FerrataCarabiner::BodyPointCount; ++I)
    {
        const FVector Current = Clip.TransformPosition(FerrataCarabiner::BodyPoint(I));
        Members[I + 1] = {Previous, Current, FerrataCarabiner::BodyRadius};
        Previous = Current;
    }
    return Members;
}

bool TouchesMetal(const FTransform& Clip, const FVector& Root, const FVector& Mount, double Radius)
{
    if (FMath::PointDistToSegmentSquared(Clip.GetLocation(), Root, Mount) > FMath::Square(ClipRadius + Radius + ContactGap))
        return false;
    return FerrataCarabiner::MeasureWireGap({Clip}, Root, Mount, Radius) < ContactGap;
}

bool TouchesWire(const FTransform& Clip, const FFerrataCableSpan& Span)
{
    FVector Start = Span.Start;
    for (int32 Piece = 1; Piece <= FFerrataCableSpan::Pieces; ++Piece)
    {
        const FVector End = Span.Sample(static_cast<double>(Piece) / FFerrataCableSpan::Pieces);
        if (TouchesMetal(Clip, Start, End, Span.RadiusCm)) return true;
        Start = End;
    }
    return false;
}

bool TouchesClip(const FTransform& Clip, const FVector& OtherCenter, const FClipMembers& OtherMembers)
{
    if (FVector::DistSquared(Clip.GetLocation(), OtherCenter) > FMath::Square(2.0 * ClipRadius + ContactGap)) return false;
    const FClipMembers Members = MakeClipMembers(Clip, 0.0);
    for (const FCableMember& A : Members)
    {
        const FBox Bounds(A.Start.ComponentMin(A.End), A.Start.ComponentMax(A.End));
        for (const FCableMember& B : OtherMembers)
        {
            const double Clearance = A.Radius + B.Radius + ContactGap;
            const FBox OtherBounds(B.Start.ComponentMin(B.End), B.Start.ComponentMax(B.End));
            if (!Bounds.ExpandBy(Clearance).Intersect(OtherBounds)) continue;
            FVector OnA, OnB;
            FMath::SegmentDistToSegmentSafe(A.Start, A.End, B.Start, B.End, OnA, OnB);
            if (FVector::DistSquared(OnA, OnB) < FMath::Square(Clearance)) return true;
        }
    }
    return false;
}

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

bool SeparateRopeLink(FVector& A, FVector& B, const FFerrataRopeObstacle& Capsule, const FVector& FallbackNormal,
                      double UnstitchedFraction, bool bFirst, bool bLast, const FVector* ClipFace = nullptr,
                      double MaxNodeMove = 0.0)
{
    const double Clearance = Capsule.Radius + FFerrataLanyard::RopeRadiusCm + ContactGap;
    const FVector Edge = B - A;
    const double LengthSquared = Edge.SizeSquared();
    if (LengthSquared <= SMALL_NUMBER) return false;
    const FVector End = A + Edge * UnstitchedFraction;
    if (FMath::PointDistToSegmentSquared((Capsule.Start + Capsule.End) * 0.5, A, End)
        > FMath::Square(0.5 * FVector::Distance(Capsule.Start, Capsule.End) + Clearance))
        return false;

    FVector OnRope, OnCapsule;
    FMath::SegmentDistToSegmentSafe(A, End, Capsule.Start, Capsule.End, OnRope, OnCapsule);
    const FVector Separation = OnRope - OnCapsule;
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
    FVector Scaled = Correction / Weight;
    if (MaxNodeMove > 0.0) Scaled = Scaled.GetClampedToMaxSize(MaxNodeMove / FMath::Max(WeightA, WeightB));
    A += Scaled * WeightA;
    B += Scaled * WeightB;
    return true;
}

bool ResolveRopeContact(FVector* Points, const FTransform& Clip, const FClipMembers& ClipMembers,
                        TConstArrayView<FCableMember> Members, const FVector& Outward, int32 Passes,
                        TConstArrayView<FFerrataRopeObstacle> Obstacles = {})
{
    constexpr int32 Last = FFerrataLanyard::RopePointCount - 1;
    const FVector Normal = Clip.GetUnitAxis(EAxis::X);
    const FVector Facing = Normal * FMath::Sign(FVector::DotProduct(Points[0] - Clip.GetLocation(), Normal));
    bool bContact = false;
    for (int32 Pass = 0; Pass < Passes; ++Pass)
    {
        double SeamRemaining = FFerrataLanyard::EyeSeamCm;
        bool bAdjusted = false;
        for (int32 I = Last - 1; I >= 0; --I)
        {
            FVector& A = Points[I];
            FVector& B = Points[I + 1];
            const bool bFirst = I == 0;
            const bool bLast = I + 1 == Last;
            for (const FFerrataRopeObstacle& Obstacle : Obstacles)
                bAdjusted |= SeparateRopeLink(A, B, Obstacle, Outward, 1.0, bFirst, bLast, nullptr, 0.6);
            for (const FCableMember& Member : Members)
                bAdjusted |= SeparateRopeLink(A, B, Member, Outward, 1.0, bFirst, bLast);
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

bool ResolveRopeSelfContact(FVector* Points, const FVector& Outward)
{
    constexpr int32 Last = FFerrataLanyard::RopePointCount - 1;
    constexpr double Clearance = 2.0 * FFerrataLanyard::RopeRadiusCm + ContactGap;
    bool bTouched = false;
    for (int32 I = 0; I < Last - 2; ++I)
    {
        FVector& A = Points[I];
        FVector& B = Points[I + 1];
        // Direct neighbors share a joint and bend together.
        for (int32 J = I + 2; J < Last; ++J)
        {
            FVector& C = Points[J];
            FVector& D = Points[J + 1];
            const FBox FirstBounds(A.ComponentMin(B), A.ComponentMax(B));
            if (!FirstBounds.ExpandBy(Clearance).Intersect(FBox(C.ComponentMin(D), C.ComponentMax(D)))) continue;
            const FVector First = B - A;
            const FVector Second = D - C;
            const double FirstSquared = First.SizeSquared();
            const double SecondSquared = Second.SizeSquared();
            if (FirstSquared <= SMALL_NUMBER || SecondSquared <= SMALL_NUMBER) continue;
            FVector OnFirst, OnSecond;
            FMath::SegmentDistToSegmentSafe(A, B, C, D, OnFirst, OnSecond);
            const FVector Separation = OnFirst - OnSecond;
            if (Separation.SizeSquared() >= FMath::Square(Clearance)) continue;

            const double T = FMath::Clamp(FVector::DotProduct(OnFirst - A, First) / FirstSquared, 0.0, 1.0);
            const double U = FMath::Clamp(FVector::DotProduct(OnSecond - C, Second) / SecondSquared, 0.0, 1.0);
            const double WeightA = I == 0 ? 0.0 : 1.0 - T;
            const double WeightD = J + 1 == Last ? 0.0 : U;
            const double Weight = WeightA * (1.0 - T) + T * T + FMath::Square(1.0 - U) + WeightD * U;
            if (Weight <= SMALL_NUMBER) continue;
            const FVector Correction = Separation.GetSafeNormal(SMALL_NUMBER, Outward)
                * FMath::Min((Clearance - Separation.Size()) / Weight, 0.6);
            A += Correction * WeightA;
            B += Correction * T;
            C -= Correction * (1.0 - U);
            D -= Correction * WeightD;
            bTouched = true;
        }
    }
    return bTouched;
}

void RepairRopeLinks(FVector* Points, double LinkLength, const FVector& Forward, double MaxForward, int32 Pass,
                     double Relaxation = 1.0)
{
    constexpr int32 Last = FFerrataLanyard::RopePointCount - 1;
    // Alternate pass direction so neither end of the rope gets priority.
    for (int32 J = 0; J < Last; ++J)
    {
        const int32 I = Pass % 2 == 0 ? J : Last - 1 - J;
        const FVector Edge = Points[I + 1] - Points[I];
        const double Distance = Edge.Size();
        if (Distance <= SMALL_NUMBER) continue;
        const FVector Repair = Edge * (Relaxation * (Distance - LinkLength) / Distance);
        if (I > 0) Points[I] += Repair * (I + 1 == Last ? 1.0 : 0.5);
        if (I + 1 < Last) Points[I + 1] -= Repair * (I == 0 ? 1.0 : 0.5);
    }
    for (int32 I = 1; I < Last; ++I)
    {
        const double Excess = FVector::DotProduct(Points[I] - Points[0], Forward) - MaxForward;
        Points[I] -= Forward * FMath::Max(0.0, Excess);
    }
}

void ShortenRopeArc(FVector* Points, double Limit)
{
    constexpr int32 Last = FFerrataLanyard::RopePointCount - 1;
    FVector Directions[Last];
    double Arc = 0.0;
    for (int32 I = 0; I < Last; ++I)
    {
        const FVector Edge = Points[I + 1] - Points[I];
        const double Length = Edge.Size();
        Arc += Length;
        Directions[I] = Length > SMALL_NUMBER ? Edge / Length : FVector::ZeroVector;
    }
    if (Arc <= Limit) return;

    // Shorten local bends before falling back to a chord-wide contraction.
    // This lets straight upstream links feed slack into the wrap.
    double GradientSquared = 0.0;
    for (int32 I = 1; I < Last; ++I)
        GradientSquared += (Directions[I - 1] - Directions[I]).SizeSquared();
    if (GradientSquared <= SMALL_NUMBER) return;
    const double Scale = FMath::Min((Arc - Limit) / GradientSquared, 0.30);
    for (int32 I = 1; I < Last; ++I)
        Points[I] -= (Directions[I - 1] - Directions[I]) * Scale;
}

void LimitRopeArc(FVector* Points, double ArcLimit)
{
    constexpr int32 Last = FFerrataLanyard::RopePointCount - 1;
    FVector Edges[Last];
    double Arc = 0;
    for (int32 I = 0; I < Last; ++I)
    {
        Edges[I] = Points[I + 1] - Points[I];
        Arc += Edges[I].Size();
    }
    if (Arc <= ArcLimit) return;

    // A fast endpoint can stretch the chain before link repairs converge.
    // Contract toward the chord, preserving both pins.
    const FVector ChordLink = (Points[Last] - Points[0]) / Last;
    const double Chord = ChordLink.Size() * Last;
    double Keep = FMath::Clamp((ArcLimit - Chord) / (Arc - Chord), 0.0, 1.0);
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
        Points[I] = FMath::Lerp(Points[0] + ChordLink * I, Points[I], Keep);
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
    LastRopeObstacles.Reset();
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
    double Along = FMath::Clamp(FVector::DotProduct(SwingLift, Axis), -MaxAlong, MaxAlong);
    if (bKeepOrientation)
    {
        const double PreviousAlong = FVector::DotProduct(Hook.GetUnitAxis(EAxis::Z), Axis);
        Along = FMath::Clamp(PreviousAlong + FMath::Clamp(Along - PreviousAlong, -5.5 * Time, 5.5 * Time), -0.94, 0.94);
    }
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
                                    const FFerrataCableSpan* Span, bool bFalling, const FFerrataLanyard* Adjacent,
                                    const FFerrataCableSpan* PreviousSpan, const FFerrataCableSpan* NextSpan,
                                    TOptional<double> HandStation)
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
    const bool bClosedAdjacent = Adjacent && Adjacent->ActiveSpan;
    const bool bSameSpan = bClosedAdjacent && Adjacent->ActiveSpan == Span;
    if (ActiveSpan != Span)
    {
        // Leave room to work the gate when choosing a new seat. In motion
        // the closed clip travels until its actual metal outline meets a stop.
        const double Margin = FMath::Min(12.0, Path.Length() * 0.2);
        const double SafeStart = Span->StartMount.IsSet() ? Path.PostStop(Span->StartMount.GetValue(), 0, 1) : Margin;
        const double SafeEnd = Span->EndMount.IsSet() ? Path.PostStop(Span->EndMount.GetValue(), FCableContactPath::Pieces, -1)
            : Path.Length() - Margin;
        const double Midpoint = (SafeStart + SafeEnd) * 0.5;
        double Min = FMath::Min(SafeStart, Midpoint);
        double Max = FMath::Max(SafeEnd, Midpoint);
        const double Gap = FMath::Min(15.0, Max - Min);
        if (bSameSpan)
        {
            // A clip already at a stop can leave room only on one side.
            const double Before = Adjacent->CableDistance - Gap;
            const double After = Adjacent->CableDistance + Gap;
            if (Before >= Min && (Side == 0 || After > Max)) Max = FMath::Min(Max, Before);
            else Min = FMath::Clamp(After, Min, Max);
        }
        const double Nearest = Path.ClosestDistance(HarnessCenter + FVector::UpVector * PivotAboveEye);
        CableDistance = FMath::Clamp(Nearest + SideSign * Gap * 0.5, Min, Max);
        CableAlpha = Path.ToAlpha(CableDistance);
        CableSpeed = 0.0;
        AngularVelocity = AttachedEyeVelocity = FVector::ZeroVector;
        SwingLift = (FVector::UpVector + BodyForward * 0.18).GetSafeNormal();
        SetSeatedPose(*Span, 0.0, 0.0, FaceSign, bFalling, false);
    }
    const FVector InitialEye = Hook.TransformPosition(HookEye());
    const FClipMembers OtherMembers = bClosedAdjacent ? MakeClipMembers(Adjacent->Hook, 0.0) : FClipMembers{};
    const bool bGuided = HandStation.IsSet() && FMath::IsFinite(HandStation.GetValue());
    for (int32 Step = 1; Step <= Steps && Dt > SMALL_NUMBER; ++Step)
    {
        const FVector Axis = Span->Tangent(CableAlpha).GetSafeNormal(SMALL_NUMBER, FVector::UpVector);
        const FVector Pin = FMath::Lerp(LastHarness, Harness, static_cast<double>(Step) / Steps);
        const FVector ToPin = Pin - Hook.TransformPosition(HookEye());
        // The line must reach the same length in the force and rope solvers
        // before it pulls a weighted clip back uphill.
        const FVector Pull = TetherPull(ToPin, PinVelocity - Axis * CableSpeed, FreeLengthCm, 155.0, 9.0);
        const FVector Force = DownwardAcceleration + Pull;
        const double Along = FVector::DotProduct(Force, Axis);
        const double Normal = (Force - Axis * Along).Size();
        // Move the signed speed toward zero by the opposing contact impulse.
        // Static friction holds a slack clip on a shallow span until pulled.
        const double Drag = Normal * (FMath::Abs(CableSpeed) < 1.0 ? 0.22 : 0.15) * Dt;
        const double Driven = CableSpeed + Along * Dt;
        const double Magnitude = FMath::Clamp(FMath::Abs(Driven) - Drag, 0.0, 420.0);
        CableSpeed = FMath::Sign(Driven) * Magnitude * FMath::Exp(-4.8 * Dt);
        if (bGuided)
        {
            // The grasp can draw the closed basket along the cable before the gate opens.
            constexpr double HandSpeed = 160.0;
            CableSpeed = FMath::Clamp((HandStation.GetValue() - CableDistance) / Dt, -HandSpeed, HandSpeed);
        }
        const double Predicted = CableDistance + CableSpeed * Dt;
        const double PreviousDistance = CableDistance;
        double Destination = FMath::Clamp(Predicted, 0.0, Path.Length());
        if (bSameSpan)
        {
            // Closed baskets cannot overtake one another on the same wire.
            Destination = PreviousDistance <= Adjacent->CableDistance ? FMath::Min(Destination, Adjacent->CableDistance)
                : FMath::Max(Destination, Adjacent->CableDistance);
        }
        if (Destination != Predicted) CableSpeed = 0.0;
        const double Load = FMath::SmoothStep(FreeLengthCm, FreeLengthCm + 20.0, ToPin.Size());
        const FVector PriorLift = SwingLift;
        const FQuat Swing = SwingStep(AngularVelocity, -SwingLift,
            DownwardAcceleration + 0.64 * Pull, 7.7, 13.0, Dt);
        const FVector Lift = Swing.RotateVector(SwingLift).GetSafeNormal(SMALL_NUMBER, FVector::UpVector);
        const FTransform PriorHook = Hook;
        const FVector PriorPivot = CablePivot;
        const FVector PriorSeat = LocalCablePoint;
        const double PriorAlpha = CableAlpha;
        const auto Move = [&](double Fraction, bool bTurn = true) {
            Hook = PriorHook;
            CableDistance = FMath::Lerp(PreviousDistance, Destination, Fraction);
            SwingLift = bTurn ? FMath::Lerp(PriorLift, Lift, Fraction).GetSafeNormal(SMALL_NUMBER, PriorLift) : PriorLift;
            if (Fraction > 0.0)
            {
                CableAlpha = Path.ToAlpha(CableDistance);
                SetSeatedPose(*Span, Load, bTurn ? Dt * Fraction : 0.0, FaceSign, bFalling, true);
            }
            else
            {
                CableAlpha = PriorAlpha;
                CablePivot = PriorPivot;
                LocalCablePoint = PriorSeat;
            }
        };
        const double Travel = FMath::Abs(Destination - PreviousDistance);
        const auto NearPost = [&](const FVector& Root, const TOptional<FVector>& Mount) {
            return Mount.IsSet() && FMath::PointDistToSegmentSquared(PriorPivot, Root, Mount.GetValue())
                <= FMath::Square(PostClearance + Travel + ContactGap);
        };
        const bool bNearStart = NearPost(Span->Start, Span->StartMount);
        const bool bNearEnd = NearPost(Span->End, Span->EndMount);
        const bool bNearOther = bClosedAdjacent && FVector::DistSquared(PriorPivot, Adjacent->Hook.GetLocation())
            <= FMath::Square(5.25 + 2.0 * ClipRadius + Travel + ContactGap);
        const double NearEndpoint = PostClearance + Travel + ContactGap;
        const bool bNearPrevious = PreviousSpan && FVector::DistSquared(PriorPivot, Span->Start) <= FMath::Square(NearEndpoint);
        const bool bNearNext = NextSpan && FVector::DistSquared(PriorPivot, Span->End) <= FMath::Square(NearEndpoint);
        if (!(bNearStart || bNearEnd || bNearOther || bNearPrevious || bNearNext))
        {
            Move(1.0);
            continue;
        }
        const auto TouchesStop = [&]() {
            return (bNearStart && TouchesMetal(Hook, Span->Start, Span->StartMount.GetValue(), Span->PostRadiusCm))
                || (bNearEnd && TouchesMetal(Hook, Span->End, Span->EndMount.GetValue(), Span->PostRadiusCm))
                || (bNearPrevious && TouchesWire(Hook, *PreviousSpan))
                || (bNearNext && TouchesWire(Hook, *NextSpan))
                || (bNearOther && TouchesClip(Hook, Adjacent->Hook.GetLocation(), OtherMembers));
        };
        const int32 Samples = FMath::Max(1, FMath::CeilToInt32(Travel / 0.65));
        const auto Sweep = [&](bool bTurn) {
            for (int32 Sample = 1; Sample <= Samples; ++Sample)
            {
                double End = static_cast<double>(Sample) / Samples;
                Move(End, bTurn);
                if (!TouchesStop()) continue;
                double Start = static_cast<double>(Sample - 1) / Samples;
                for (int32 Iteration = 0; Iteration < 6; ++Iteration)
                {
                    const double Mid = (Start + End) * 0.5;
                    Move(Mid, bTurn);
                    if (TouchesStop()) End = Mid;
                    else Start = Mid;
                }
                Move(Start, bTurn);
                return Start;
            }
            return 1.0;
        };
        const double Advance = Sweep(true);
        if (Advance < 1.0)
        {
            // A rotation into the stop should not prevent a sliding clip
            // from leaving the contact under the pull of its tether.
            const bool bLeavingStop = ((bNearStart || bNearPrevious) && Destination > PreviousDistance)
                || ((bNearEnd || bNearNext) && Destination < PreviousDistance)
                || (bNearOther && FVector::DotProduct(Axis * (Destination - PreviousDistance),
                    PriorHook.GetLocation() - Adjacent->Hook.GetLocation()) > 0.0);
            double Slide = Advance;
            if (bLeavingStop)
            {
                Slide = Sweep(false);
                if (Slide <= Advance) Move(Advance);
            }
            if (Slide < 1.0) CableSpeed = 0.0;
            AngularVelocity *= 0.5;
        }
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
                              const FFerrataCableSpan* CarrySpan, TConstArrayView<FFerrataRopeObstacle> Obstacles)
{
    const FVector Eye = RenderedHook.TransformPosition(HookEye());
    const double Time = SimulatedTime(DeltaSeconds);
    const double Chord = FVector::Distance(Harness, Eye);
    // An elastic lanyard hangs in a loop when slack, and pays out as the attached
    // clip takes load. The loaded line follows the full distance to the catch.
    const auto TargetLength = [bLoaded](double SpanLength) {
        return bLoaded ? SpanLength + 0.20 : FMath::Max(FreeLengthCm, SpanLength + 0.10);
    };
    if (!bRopeInitialized)
    {
        LastRopeHarness = Harness;
        LastRopeEye = Eye;
        LastRopeOrientation = RenderedHook.GetRotation();
        LastRopeGate = GateAngleDegrees;
        RopeTargetLength = TargetLength(Chord);
        const FVector Axis = (Eye - Harness).GetSafeNormal(SMALL_NUMBER, BodyForward);
        const FVector Bow = FVector::VectorPlaneProject(-FVector::UpVector, Axis).GetSafeNormal(SMALL_NUMBER, -BodyForward);
        const double Depth = FMath::Sqrt(FMath::Max(0.0, FMath::Square(RopeTargetLength) - Chord * Chord)) * 0.30;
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
    int32 Steps = FMath::Max(1, FMath::CeilToInt32(Time / MaxSubstep));
    const bool bMovingObstacles = Time > SMALL_NUMBER && LastRopeObstacles.Num() == Obstacles.Num() && !Obstacles.IsEmpty();
    if (bMovingObstacles)
    {
        double Sweep = 0.0;
        for (int32 I = 0; I < Obstacles.Num(); ++I)
            Sweep = FMath::Max3(Sweep, FVector::DistSquared(LastRopeObstacles[I].Start, Obstacles[I].Start),
                FVector::DistSquared(LastRopeObstacles[I].End, Obstacles[I].End));
        // Sample moving contact surfaces before they cross a rope diameter.
        Steps = FMath::Max(Steps, FMath::CeilToInt32(FMath::Min(24.0, FMath::Sqrt(Sweep) / 0.8)));
    }
    const double Dt = Time / Steps;
    const TConstArrayView<FCableMember> CableMembers(Members, MemberCount);
    TArray<FFerrataRopeObstacle, TInlineAllocator<32>> NearbyObstacles;
    for (int32 Step = 1; Step <= Steps; ++Step)
    {
        constexpr int32 Last = RopePointCount - 1;
        const double T = static_cast<double>(Step) / Steps;
        const FVector Pin = FMath::Lerp(LastRopeHarness, Harness, T);
        const FVector End = FMath::Lerp(LastRopeEye, Eye, T);
        const double SpanLength = FVector::Distance(Pin, End);
        RopeTargetLength = FMath::Max(SpanLength + 0.10,
            FMath::Lerp(RopeTargetLength, TargetLength(SpanLength), 1.0 - FMath::Exp(-20.0 * Dt)));
        if (bLoaded) RopeTargetLength = FMath::Min(RopeTargetLength, SpanLength + 1.0);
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
        const FQuat Rotation = FQuat::Slerp(LastRopeOrientation, RenderedHook.GetRotation(), T).GetNormalized();
        const FTransform Clip(Rotation, End - Rotation.RotateVector(HookEye()));
        const double Gate = FMath::Lerp(LastRopeGate, GateAngleDegrees, T);
        const FClipMembers ClipMembers = MakeClipMembers(Clip, Gate);
        NearbyObstacles.Reset();
        if (!Obstacles.IsEmpty())
        {
            FBox RopeBounds(ForceInit);
            for (const FVector& Point : RopePoints) RopeBounds += Point;
            RopeBounds = RopeBounds.ExpandBy(Link + RopeRadiusCm);
            for (int32 I = 0; I < Obstacles.Num(); ++I)
            {
                FFerrataRopeObstacle Member = Obstacles[I];
                if (bMovingObstacles)
                {
                    const FFerrataRopeObstacle& Prior = LastRopeObstacles[I];
                    Member.Start = FMath::Lerp(Prior.Start, Member.Start, T);
                    Member.End = FMath::Lerp(Prior.End, Member.End, T);
                    Member.Radius = FMath::Lerp(Prior.Radius, Member.Radius, T);
                }
                const FBox Bounds(Member.Start.ComponentMin(Member.End), Member.Start.ComponentMax(Member.End));
                if (Bounds.ExpandBy(Member.Radius).Intersect(RopeBounds)) NearbyObstacles.Add(Member);
            }
        }
        const double ArcLimit = RopeTargetLength + 0.10;
        const bool bCanFold = RopeTargetLength - SpanLength > 2.0 * RopeRadiusCm;
        bool bFolded = false;
        if (NearbyObstacles.IsEmpty())
        {
            for (int32 Pass = 0; Pass < 12; ++Pass)
                RepairRopeLinks(RopePoints, Link, BodyForward, MaxForward, Pass);
            LimitRopeArc(RopePoints, ArcLimit);
            bFolded = bCanFold && ResolveRopeSelfContact(RopePoints, -BodyForward);
        }
        if (!NearbyObstacles.IsEmpty() || bFolded)
        {
            for (int32 Pass = 0; Pass < 30; ++Pass)
            {
                // Let nodes slide around contact surfaces while the arm keeps its length.
                RepairRopeLinks(RopePoints, Link, BodyForward, MaxForward, Pass, 0.40);
                ShortenRopeArc(RopePoints, ArcLimit);
                const bool bSelfTouched = bCanFold && ResolveRopeSelfContact(RopePoints, -BodyForward);
                const bool bTouched = ResolveRopeContact(RopePoints, Clip, ClipMembers, CableMembers, -BodyForward, 1,
                    NearbyObstacles);
                if (Pass >= 11 && !bTouched && !bSelfTouched) break;
            }
            LimitRopeArc(RopePoints, ArcLimit);
        }
        else if (ResolveRopeContact(RopePoints, Clip, ClipMembers, CableMembers, -BodyForward, 8))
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
    LastRopeObstacles.Reset(Obstacles.Num());
    if (!Obstacles.IsEmpty()) LastRopeObstacles.Append(Obstacles.GetData(), Obstacles.Num());
    Points.SetNumUninitialized(RopePointCount);
    RopeLength = 0;
    for (int32 I = 0; I < RopePointCount; ++I)
    {
        Points[I] = RopePoints[I];
        if (I > 0) RopeLength += FVector::Distance(Points[I], Points[I - 1]);
    }
}
