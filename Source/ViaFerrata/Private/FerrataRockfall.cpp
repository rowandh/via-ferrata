#include "FerrataRockfall.h"

#include "ProceduralMeshComponent.h"

namespace FerrataRockfall
{
namespace
{
    const FVector Gravity(0.0, 0.0, -980.0);
    constexpr double Duration = 3.35;
    constexpr double MaxStep = 1.0 / 120.0;

    FFragment MakeFragment(FRandomStream& Random, const FVector& Position, const FVector& Velocity,
        double Radius, double ReleaseAt, double ExpiresAt)
    {
        FFragment Item;
        Item.Position = Position;
        Item.Velocity = Velocity;
        Item.SpinAxis = Random.VRand();
        Item.Rotation = FQuat(Random.VRand(), Random.FRandRange(0.0, UE_DOUBLE_TWO_PI));
        Item.Spin = Random.FRandRange(2.4, 8.8);
        Item.Radius = Radius;
        Item.ReleaseAt = ReleaseAt;
        Item.ExpiresAt = ExpiresAt;
        return Item;
    }

    void ReleaseChips(FEvent& Event, const FFragment& Rock, const FImpact& Hit, const FVector& Incoming,
        double At)
    {
        const FVector Tangent = FVector::VectorPlaneProject(Incoming, Hit.Normal);
        FVector Side = FVector::CrossProduct(Incoming, Hit.Normal).GetSafeNormal();
        if (Side.IsNearlyZero()) Side = FVector::CrossProduct(Hit.Normal, FVector::ForwardVector).GetSafeNormal();
        if (Side.IsNearlyZero()) Side = FVector::RightVector;
        const bool bFloor = Hit.Normal.Z > 0.55;
        int32 Emitted = 0;
        for (int32 I = MainFragments; I < MaxFragments && Emitted < 3; ++I)
        {
            if (Event.Fragments[I].ExpiresAt > At) continue;
            const double Spread = (Emitted - 1) * Event.Random.FRandRange(26.0, 58.0);
            const double Radius = FMath::Clamp(Rock.Radius * Event.Random.FRandRange(0.20, 0.35), 0.85, 3.2);
            const FVector Start = Hit.Contact + Hit.Normal * (Radius + 1.4) + Side * (Emitted - 1) * 2.0;
            const FVector Velocity = Tangent * (bFloor ? 0.36 : 0.66) + Side * Spread
                + Hit.Normal * Event.Random.FRandRange(36.0, 88.0);
            Event.Fragments[I] = MakeFragment(Event.Random, Start, Velocity, Radius, At,
                FMath::Min(Duration, At + Event.Random.FRandRange(0.78, 1.20)));
            ++Emitted;
        }
        Event.ChipsReleased += Emitted;
    }

    void Advance(FEvent& Event, double From, double To, FSweep Sweep)
    {
        for (int32 Index = 0; Index < MaxFragments; ++Index)
        {
            FFragment& Item = Event.Fragments[Index];
            Item.bVisible = To >= Item.ReleaseAt && To < Item.ExpiresAt;
            if (!Item.bVisible || Item.bSettled) continue;
            const double Dt = To - FMath::Max(From, Item.ReleaseAt);
            if (Dt <= 0.0) continue;
            const FVector Next = Item.Position + Item.Velocity * Dt + Gravity * (0.5 * Dt * Dt);
            FImpact Hit;
            if (!Sweep(Item.Position, Next, Item.Radius, Hit))
            {
                Item.Position = Next;
                Item.Velocity += Gravity * Dt;
            }
            else
            {
                const double Fraction = FMath::Clamp(Hit.T, 0.0, 1.0);
                const FVector Incoming = Item.Velocity + Gravity * (Dt * Fraction);
                const double NormalSpeed = FVector::DotProduct(Incoming, Hit.Normal);
                const double ClosingSpeed = FMath::Max(0.0, -NormalSpeed);
                const FVector Tangent = FVector::VectorPlaneProject(Incoming, Hit.Normal);
                const bool bFloor = Hit.Normal.Z > 0.55;
                Item.Position = Hit.Center + Hit.Normal * 0.6;
                Item.Velocity = Tangent * (bFloor ? 0.58 : 0.86)
                    + Hit.Normal * FMath::Max(12.0, ClosingSpeed * (bFloor ? 0.24 : 0.31));
                Item.Spin *= bFloor ? 0.54 : 0.80;
                ++Event.Impacts;
                if (Index < MainFragments && Item.Contacts == 0 && Item.Radius >= 3.8
                    && (ClosingSpeed >= 94.0 || (!bFloor && Incoming.SizeSquared() >= FMath::Square(315.0))))
                    ReleaseChips(Event, Item, Hit, Incoming, To);
                ++Item.Contacts;
                Item.bSettled = bFloor && (Item.Velocity.SizeSquared() < FMath::Square(39.0) || Item.Contacts >= 4);
                if (Item.bSettled) Item.Velocity = FVector::ZeroVector;
            }
            Item.Rotation = (FQuat(Item.SpinAxis, Item.Spin * Dt) * Item.Rotation).GetNormalized();
        }
    }

    struct FFractureMesh
    {
        TArray<FVector> Points, Normals;
        TArray<int32> Indices;
        TArray<FVector2D> UVs;
        TArray<FLinearColor> Colors;
        TArray<FProcMeshTangent> Tangents;
        FVector2D TextureOffset;

        void Face(const FVector& A, const FVector& B, const FVector& C, float Pale)
        {
            const FVector Normal = FVector::CrossProduct(C - A, B - A).GetSafeNormal();
            FVector Grain, Cross;
            Normal.FindBestAxisVectors(Grain, Cross);
            const int32 Base = Points.Num();
            for (const FVector& P : {A, B, C})
            {
                Points.Add(P);
                Normals.Add(Normal);
                UVs.Add(TextureOffset + FVector2D(FVector::DotProduct(P, Grain), FVector::DotProduct(P, Cross)) * 0.34);
                Colors.Emplace(Pale, Pale * 0.98f, Pale * 0.92f, 1.0f);
                Tangents.Emplace(Grain, true);
            }
            Indices.Append({Base, Base + 1, Base + 2});
        }
    };
}

void Begin(FEvent& Event, const FVector& Reference, const FVector& IntoWall, int32 Seed, FSampleFace SampleFace)
{
    Event = FEvent{};
    if (Reference.ContainsNaN() || IntoWall.ContainsNaN()) return;
    Event.Random.Initialize(Seed);
    Event.bActive = true;
    FRandomStream& Random = Event.Random;
    FVector Forward = IntoWall.GetSafeNormal2D();
    if (Forward.IsNearlyZero()) Forward = FVector::ForwardVector;
    const FVector Across = FVector::CrossProduct(FVector::UpVector, Forward);
    for (int32 I = 0; I < MainFragments; ++I)
    {
        const bool bEarly = I < 3;
        const double Height = bEarly ? 142.0 + I * 31.0 + Random.FRandRange(-10.0, 14.0)
            : 375.0 + Random.FRandRange(-43.0, 48.0);
        const double Lateral = Random.FRandRange(-12.0, 12.0);
        FVector Position = Reference + FVector(0, 0, Height) + Across * Lateral;
        const double Radius = bEarly ? Random.FRandRange(2.6, 4.4) : Random.FRandRange(4.2, 8.0);
        double Distance = 0.0;
        if (SampleFace(Position, Forward, Distance) && FMath::IsFinite(Distance) && FMath::Abs(Distance) < 260.0)
        {
            // The release is just beyond the chosen stratum, with room for the complete rotating fragment.
            Position += Forward * (Distance - Radius - Random.FRandRange(6.0, 13.0));
            ++Event.FittedOrigins;
        }
        else Position -= Forward * (Radius + Random.FRandRange(12.0, 25.0));

        const double NormalSpeed = I == 3 || I == 6 ? 15.0 : Random.FRandRange(-24.0, -4.0);
        const FVector Velocity = Forward * NormalSpeed + Across * Random.FRandRange(-10.0, 10.0)
            - FVector(0, 0, Random.FRandRange(41.0, 78.0));
        const double Delay = bEarly ? I * 0.046 : 0.058 + (I - 3) * 0.024 + Random.FRandRange(0.0, 0.055);
        Event.Fragments[I] = MakeFragment(Random, Position, Velocity, Radius, Delay, Duration);
        Event.Fragments[I].bVisible = Delay <= 0.0;
    }
}

void Update(FEvent& Event, double Delta, FSweep Sweep)
{
    if (!Event.bActive || !FMath::IsFinite(Delta) || Delta <= 0.0) return;
    const double End = FMath::Min(Event.Age + Delta, Duration);
    for (double Next = FMath::Min(Event.Age + MaxStep, End); Event.Age < End;
        Next = FMath::Min(Event.Age + MaxStep, End))
    {
        Advance(Event, Event.Age, Next, Sweep);
        Event.Age = Next;
    }
    Event.bActive = Event.Age < Duration;
}

void BuildFragmentMesh(UProceduralMeshComponent& Mesh, int32 Variant)
{
    FRandomStream Random(17409 + Variant * 71);
    constexpr int32 Sides = 8;
    constexpr int32 Rings = 3;
    FVector Ring[Rings][Sides];
    const double AspectY = Random.FRandRange(0.54, 0.88);
    const double AspectZ = Random.FRandRange(0.47, 0.77);
    constexpr double RingRadius[] = {0.73, 1.0, 0.70};
    constexpr double RingHeight[] = {-0.71, -0.06, 0.66};
    double Outline[Sides];
    for (double& Corner : Outline) Corner = Random.FRandRange(0.79, 1.13);
    double Bound = 0.0;
    for (int32 Layer = 0; Layer < Rings; ++Layer)
        for (int32 Side = 0; Side < Sides; ++Side)
        {
            const double A = (Side + Random.FRandRange(-0.16, 0.16)) * UE_DOUBLE_TWO_PI / Sides;
            const double Width = RingRadius[Layer] * Outline[Side];
            const FVector P(Width * FMath::Cos(A) + (Layer - 1) * 0.14,
                AspectY * (Width * FMath::Sin(A) - (Layer - 1) * 0.09),
                AspectZ * (RingHeight[Layer] + 0.19 * FMath::Sin(A * 2.0 + Layer)));
            Ring[Layer][Side] = P;
            Bound = FMath::Max(Bound, P.Size());
        }
    for (auto& Layer : Ring)
        for (FVector& P : Layer) P /= Bound;

    FFractureMesh Fracture;
    Fracture.TextureOffset = FVector2D(Random.FRand(), Random.FRand());
    const FVector Sole(-0.12, 0.08, -0.81 * AspectZ / Bound);
    const FVector Crown(0.20, -0.08, 0.80 * AspectZ / Bound);
    for (int32 Side = 0; Side < Sides; ++Side)
    {
        const int32 Next = (Side + 1) % Sides;
        Fracture.Face(Sole, Ring[0][Side], Ring[0][Next], 0.85f);
        for (int32 Layer = 1; Layer < Rings; ++Layer)
        {
            const float Pale = Random.FRandRange(0.81f, 0.98f);
            Fracture.Face(Ring[Layer - 1][Side], Ring[Layer][Side], Ring[Layer][Next], Pale);
            Fracture.Face(Ring[Layer - 1][Side], Ring[Layer][Next], Ring[Layer - 1][Next], Pale);
        }
        Fracture.Face(Crown, Ring[2][Next], Ring[2][Side], 0.99f);
    }
    Mesh.SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Mesh.CreateMeshSection_LinearColor(0, Fracture.Points, Fracture.Indices, Fracture.Normals, Fracture.UVs,
                                      Fracture.Colors, Fracture.Tangents, false);
}
}
