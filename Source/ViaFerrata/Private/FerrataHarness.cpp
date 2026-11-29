#include "FerrataHarness.h"
#include "Materials/MaterialInterface.h"

namespace
{
struct FProfileRing
{
    FVector Center;
    double HalfWidth;
    double HalfDepth;
};

struct FHarnessSurface
{
    TArray<FVector> Positions;
    TArray<int32> Triangles;
    TArray<FVector> Normals;
    TArray<FVector2D> UV;
    TArray<FLinearColor> Colors;
    TArray<FProcMeshTangent> Tangents;

    int32 AddVertex(const FVector& Position, const FVector& Normal, const FVector& Along,
        const FVector2D& Coordinates, const FLinearColor& Color)
    {
        const int32 Index = Positions.Add(Position);
        Normals.Add(Normal);
        UV.Add(Coordinates);
        Colors.Add(Color);
        Tangents.Emplace(Along, false);
        return Index;
    }

    void Apply(UProceduralMeshComponent& Mesh, int32 Section) const
    {
        Mesh.CreateMeshSection_LinearColor(Section, Positions, Triangles, Normals, UV, Colors, Tangents, false);
    }
};

void AddSweep(FHarnessSurface& Surface, const TArray<FProfileRing>& Rings, const FVector& Across,
    const FLinearColor& Color, bool bClosed = false, double Roundness = 0.56)
{
    constexpr int32 Sides = 16;
    constexpr int32 RingStride = Sides + 1;
    const int32 Base = Surface.Positions.Num();
    const int32 RingCount = Rings.Num();
    const int32 RingLimit = bClosed ? RingCount + 1 : RingCount;
    double Distance = 0.0;
    for (int32 Ring = 0; Ring < RingLimit; ++Ring)
    {
        const int32 Index = Ring % RingCount;
        const auto& Profile = Rings[Index];
        const FVector Previous = Rings[bClosed ? (Index + RingCount - 1) % RingCount : FMath::Max(0, Index - 1)].Center;
        const FVector Next = Rings[bClosed ? (Index + 1) % RingCount : FMath::Min(RingCount - 1, Index + 1)].Center;
        const FVector Along = (Next - Previous).GetSafeNormal();
        const FVector U = FVector::VectorPlaneProject(Across, Along).GetSafeNormal();
        const FVector V = FVector::CrossProduct(Along, U);
        if (Ring > 0) Distance += FVector::Distance(Rings[(Ring - 1) % RingCount].Center, Profile.Center);

        // A rounded rectangular cross-section gives webbing a flat face and soft edges.
        double AcrossDistance = 0;
        for (int32 Side = 0; Side <= Sides; ++Side)
        {
            const double Fraction = static_cast<double>(Side % Sides) / Sides;
            const double Angle = Fraction * UE_DOUBLE_TWO_PI;
            double Sin, Cos;
            FMath::SinCos(&Sin, &Cos, Angle);
            const auto Radius = [Roundness](double Component) {
                return FMath::Sign(Component) * FMath::Pow(FMath::Abs(Component), Roundness);
            };
            const FVector Vertex = Profile.Center + U * (Profile.HalfWidth * Radius(Cos))
                + V * (Profile.HalfDepth * Radius(Sin));
            if (Side > 0) AcrossDistance += FVector::Distance(Vertex, Surface.Positions.Last());
            Surface.AddVertex(Vertex, FVector::ZeroVector, Along, FVector2D(Distance, AcrossDistance), Color);

            if (Ring > 0 && Side > 0)
            {
                const int32 Here = Base + Ring * RingStride + Side;
                const int32 Before = Here - RingStride;
                Surface.Triangles.Append({Before - 1, Here - 1, Before, Before, Here - 1, Here});
            }
        }
    }

    for (int32 Ring = 0; Ring < RingLimit; ++Ring)
    {
        const int32 Index = Ring % RingCount;
        const int32 Previous = bClosed ? (Index + RingCount - 1) % RingCount : FMath::Max(0, Index - 1);
        const int32 Next = bClosed ? (Index + 1) % RingCount : FMath::Min(RingCount - 1, Index + 1);
        for (int32 Side = 0; Side <= Sides; ++Side)
        {
            const int32 Here = Base + Ring * RingStride + Side;
            const int32 OnRing = Base + Index * RingStride;
            const FVector Longitudinal = Surface.Positions[Base + Next * RingStride + Side]
                - Surface.Positions[Base + Previous * RingStride + Side];
            const FVector Circumferential = Surface.Positions[OnRing + (Side + 1) % Sides]
                - Surface.Positions[OnRing + (Side + Sides - 1) % Sides];
            // Use the tapered surface itself so rounded bag ends catch the light smoothly.
            Surface.Normals[Here] = FVector::CrossProduct(Circumferential, Longitudinal).GetSafeNormal();
            Surface.Tangents[Here] = FProcMeshTangent(Longitudinal.GetSafeNormal(), false);
        }
    }

    if (bClosed) return;
    for (int32 End : {0, RingCount - 1})
    {
        const FVector ToMiddle = (Rings[End == 0 ? 1 : End - 1].Center - Rings[End].Center).GetSafeNormal();
        const FVector CapNormal = -ToMiddle;
        const FVector CapTangent = FVector::VectorPlaneProject(Across, CapNormal).GetSafeNormal();
        const int32 Center = Surface.AddVertex(Rings[End].Center, CapNormal, CapTangent, FVector2D::ZeroVector, Color);
        const int32 Ring = Base + End * RingStride;
        const int32 CapRim = Surface.Positions.Num();
        for (int32 Side = 0; Side <= Sides; ++Side)
        {
            const FVector Point = Surface.Positions[Ring + Side];
            const FVector Relative = Point - Rings[End].Center;
            Surface.AddVertex(Point, CapNormal, CapTangent,
                FVector2D(FVector::DotProduct(Relative, CapTangent), FVector::DotProduct(Relative, FVector::CrossProduct(CapNormal, CapTangent))), Color);
            if (Side > 0)
            {
                const int32 A = CapRim + Side - 1;
                const int32 B = A + 1;
                if (End == 0) Surface.Triangles.Append({Center, A, B});
                else Surface.Triangles.Append({Center, B, A});
            }
        }
    }
}

void AddCord(FHarnessSurface& Surface, const TArray<FVector>& Path, const FVector& Across,
    double Radius, const FLinearColor& Color, bool bClosed = false)
{
    TArray<FProfileRing> Rings;
    Rings.Reserve(Path.Num());
    for (const FVector& Point : Path) Rings.Add({Point, Radius, Radius});
    AddSweep(Surface, Rings, Across, Color, bClosed, 1.0);
}

void AddBelt(FHarnessSurface& Fabric, FHarnessSurface& Buckle)
{
    constexpr int32 Segments = 64;
    constexpr double PadDepth = 15.2;
    constexpr double PadWidth = 19.0;
    constexpr double Padding = 0.58;
    constexpr double WebDepth = PadDepth + Padding;
    constexpr double WebWidth = PadWidth + Padding;
    constexpr double BeltCenterX = -15.0 - UFerrataHarness::OutletForwardCm;
    TArray<FProfileRing> Pad, OutsideWeb;
    for (int32 I = 0; I < Segments; ++I)
    {
        const double Turn = UE_DOUBLE_TWO_PI * I / Segments;
        double Sin, Cos;
        FMath::SinCos(&Sin, &Cos, Turn);
        const double Front = FMath::Max(0.0, Cos);
        const double Height = 1.5 + 0.95 * Front;
        const double HalfHeight = FMath::Lerp(3.15, 2.42, Front * Front);
        Pad.Add({FVector(BeltCenterX + PadDepth * Cos, PadWidth * Sin, Height), HalfHeight, Padding});
        OutsideWeb.Add({FVector(BeltCenterX + WebDepth * Cos, WebWidth * Sin, Height), HalfHeight * 0.66, 0.17});
    }
    AddSweep(Fabric, Pad, FVector::UpVector, FLinearColor(0.021, 0.027, 0.032, 1), true);
    AddSweep(Fabric, OutsideWeb, FVector::UpVector, FLinearColor(0.045, 0.052, 0.056, 1), true);

    const auto Adjuster = [](double Y, double Z) {
        return FVector(BeltCenterX + WebDepth * FMath::Sqrt(1 - FMath::Square(Y / WebWidth)) + 0.26, Y, Z);
    };
    AddCord(Buckle, {Adjuster(8.1, 1.0), Adjuster(8.48, 0.67), Adjuster(11.5, 0.67),
        Adjuster(11.89, 1.0), Adjuster(11.89, 3.49), Adjuster(11.5, 3.82), Adjuster(8.48, 3.82),
        Adjuster(8.1, 3.49)}, FVector::ForwardVector, 0.19, FLinearColor::White, true);
    AddCord(Buckle, {Adjuster(9.92, 0.76), Adjuster(9.92, 2.22), Adjuster(9.92, 3.74)},
        FVector::ForwardVector, 0.17, FLinearColor::White);
}

void AddAbsorber(FHarnessSurface& Fabric, FHarnessSurface& Buckle, double HalfPinSpacing)
{
    const FLinearColor Pouch(0.215, 0.315, 0.018, 1);
    const FLinearColor Trim(0.058, 0.069, 0.025, 1);
    const FLinearColor Webbing(0.034, 0.044, 0.048, 1);

    // A textile tie-in wraps the belay loop, before the pouch and the swivel.
    AddSweep(Fabric, {
        {FVector(-8.77, 0, 3.73), 0.90, 0.15}, {FVector(-7.80, 0, 4.00), 1.04, 0.19},
        {FVector(-6.33, 0, 3.24), 1.02, 0.18}, {FVector(-6.26, 0, 1.73), 1.03, 0.18},
        {FVector(-7.48, 0, 1.66), 1.02, 0.18}, {FVector(-8.74, 0, 2.24), 0.91, 0.17}},
        FVector::RightVector, Pouch, true);
    AddSweep(Fabric, {
        {FVector(-7.48, 0, 2.50), 1.16, 0.74}, {FVector(-6.82, 0, 2.26), 2.23, 1.20},
        {FVector(-5.69, 0, 1.80), 2.66, 1.46}, {FVector(-3.85, 0, 1.06), 2.72, 1.43},
        {FVector(-2.49, 0, 0.51), 2.28, 1.15}, {FVector(-1.58, 0, 0.32), 1.26, 0.65}},
        FVector::RightVector, Pouch);
    AddCord(Fabric, {FVector(-7.10, -0.80, 3.32), FVector(-6.02, -0.86, 3.29),
        FVector(-4.34, -0.90, 2.66), FVector(-2.81, -0.87, 1.78)}, FVector::RightVector, 0.12, Trim);
    AddCord(Buckle, {FVector(-5.65, -0.87, 3.28), FVector(-5.14, -1.01, 3.22),
        FVector(-4.81, -0.96, 3.10)}, FVector::RightVector, 0.14, FLinearColor::White);

    // A narrow rest loop and a three-piece central swivel sit ahead of the bag.
    AddSweep(Fabric, {{FVector(-4.96, 1.69, 0.60), 0.39, 0.13}, {FVector(-3.73, 1.95, -0.31), 0.39, 0.13},
        {FVector(-3.68, 1.86, -2.09), 0.40, 0.13}, {FVector(-4.60, 1.70, -2.59), 0.42, 0.13},
        {FVector(-5.53, 1.57, -1.21), 0.39, 0.13}}, FVector::RightVector, Webbing, true);
    AddSweep(Fabric, {{FVector(-0.38, 0, -0.80), 0.94, 0.94}, {FVector(-0.38, 0, -0.66), 1.22, 1.20},
        {FVector(-0.38, 0, 0.64), 1.22, 1.20}, {FVector(-0.38, 0, 0.76), 1.02, 1.02}},
        FVector::RightVector, Pouch, false, 1.0);
    AddCord(Buckle, {FVector(-1.54, 0, 0.30), FVector(-0.90, 0, 0.30)}, FVector::UpVector, 0.44, FLinearColor::White);

    for (const double Sign : {-1.0, 1.0})
    {
        const FVector Pin(0, Sign * HalfPinSpacing, 0);
        const FVector Eye(-0.30, Sign * 1.30, 0);
        const FVector Outer(-0.18, Sign * (HalfPinSpacing - 0.70), 0.01);
        AddCord(Buckle, {FVector(-0.39, Sign * 0.84, 0), Eye, Outer}, FVector::UpVector, 0.42, FLinearColor::White);
        AddSweep(Fabric, {
            {Eye, 0.53, 0.31}, {Outer, 0.69, 0.32}, {Pin, 0.68, 0.28}}, FVector::ForwardVector, Webbing);
    }
}
}

UFerrataHarness::UFerrataHarness(const FObjectInitializer& ObjectInitializer) : Super(ObjectInitializer)
{
    SetCollisionEnabled(ECollisionEnabled::NoCollision);
    SetVisibility(false);
}

void UFerrataHarness::BeginPlay()
{
    Super::BeginPlay();
    UMaterialInterface* Fabric = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Materials/M_HarnessFabric.M_HarnessFabric"));
    if (!Fabric) Fabric = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Materials/M_Glove.M_Glove"));
    SetMaterial(0, Fabric);
    SetMaterial(1, LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Materials/M_Steel.M_Steel")));
}

void UFerrataHarness::UpdatePose(const FVector& LeftPin, const FVector& RightPin, bool bClimberVisible)
{
    const FVector TowardRight = RightPin - LeftPin;
    const double Span = TowardRight.Size();
    const bool bShow = bClimberVisible && Span > UE_KINDA_SMALL_NUMBER;
    SetVisibility(bShow);
    if (!bShow) return;

    const double HalfSpacing = Span * 0.5;
    if (!FMath::IsNearlyEqual(HalfSpacing, BuiltHalfPinSpacing, 0.00001))
    {
        BuildGeometry(HalfSpacing);
        BuiltHalfPinSpacing = HalfSpacing;
    }
    SetWorldLocationAndRotation((LeftPin + RightPin) * 0.5,
        FRotationMatrix::MakeFromYZ(TowardRight, FVector::UpVector).ToQuat());
}

void UFerrataHarness::BuildGeometry(double HalfPinSpacing)
{
    FHarnessSurface Fabric, Buckle;
    AddBelt(Fabric, Buckle);
    AddAbsorber(Fabric, Buckle, HalfPinSpacing);
    Fabric.Apply(*this, 0);
    Buckle.Apply(*this, 1);
}
