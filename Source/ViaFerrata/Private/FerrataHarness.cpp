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
    TArray<FProfileRing> Pad, OutsideWeb;
    for (int32 I = 0; I < Segments; ++I)
    {
        const double Turn = UE_DOUBLE_TWO_PI * I / Segments;
        double Sin, Cos;
        FMath::SinCos(&Sin, &Cos, Turn);
        const double Front = FMath::Max(0.0, Cos);
        const double Height = 1.5 + 0.95 * Front;
        const double HalfHeight = FMath::Lerp(3.15, 2.42, Front * Front);
        Pad.Add({FVector(-15.0 + PadDepth * Cos, PadWidth * Sin, Height), HalfHeight, Padding});
        OutsideWeb.Add({FVector(-15.0 + WebDepth * Cos, WebWidth * Sin, Height), HalfHeight * 0.66, 0.17});
    }
    AddSweep(Fabric, Pad, FVector::UpVector, FLinearColor(0.021, 0.027, 0.032, 1), true);
    AddSweep(Fabric, OutsideWeb, FVector::UpVector, FLinearColor(0.045, 0.052, 0.056, 1), true);

    const auto Adjuster = [](double Y, double Z) {
        return FVector(-15.0 + WebDepth * FMath::Sqrt(1 - FMath::Square(Y / WebWidth)) + 0.26, Y, Z);
    };
    AddCord(Buckle, {Adjuster(8.1, 1.0), Adjuster(8.48, 0.67), Adjuster(11.5, 0.67),
        Adjuster(11.89, 1.0), Adjuster(11.89, 3.49), Adjuster(11.5, 3.82), Adjuster(8.48, 3.82),
        Adjuster(8.1, 3.49)}, FVector::ForwardVector, 0.19, FLinearColor::White, true);
    AddCord(Buckle, {Adjuster(9.92, 0.76), Adjuster(9.92, 2.22), Adjuster(9.92, 3.74)},
        FVector::ForwardVector, 0.17, FLinearColor::White);
}

void AddAbsorber(FHarnessSurface& Fabric, FHarnessSurface& Buckle, double HalfPinSpacing)
{
    const FLinearColor Pouch(0.038, 0.061, 0.068, 1);
    const FLinearColor Trim(0.018, 0.026, 0.032, 1);
    const FLinearColor Webbing(0.30, 0.12, 0.045, 1);

    // The attachment loop disappears behind the pouch and wraps the front of the waist belt.
    AddSweep(Fabric, {
        {FVector(0.36, 0, 3.9), 1.42, 0.17}, {FVector(2.31, 0, 3.75), 1.42, 0.20},
        {FVector(2.92, 0, 2.75), 1.36, 0.21}, {FVector(2.84, 0, 1.43), 1.26, 0.21},
        {FVector(2.26, 0, -0.08), 1.21, 0.21}, {FVector(1.68, 0, -0.74), 1.18, 0.18},
        {FVector(0.68, 0, -0.91), 1.18, 0.18}, {FVector(0.10, 0, -0.31), 1.24, 0.18},
        {FVector(0.08, 0, 2.49), 1.42, 0.17}, {FVector(-0.14, 0, 3.64), 1.42, 0.17}},
        FVector::RightVector, Webbing, true);
    AddSweep(Fabric, {
        {FVector(3.60, -5.72, 3.05), 1.18, 0.80}, {FVector(3.73, -5.36, 3.05), 2.25, 1.36},
        {FVector(3.65, -4.18, 3.05), 3.31, 1.75}, {FVector(3.38, -2.50, 3.05), 3.57, 1.91},
        {FVector(3.21, 1.39, 3.05), 3.74, 1.73}, {FVector(3.18, 4.67, 3.05), 3.51, 1.34},
        {FVector(3.11, 5.44, 3.05), 2.82, 0.91}, {FVector(3.10, 5.72, 3.05), 1.81, 0.53}},
        FVector::UpVector, Pouch);
    // The zip and top seam break up the broad panels without changing the outline.
    AddCord(Fabric, {FVector(4.91, -3.85, 3.96), FVector(5.30, -2.49, 3.96),
        FVector(5.02, 1.33, 3.96), FVector(4.59, 4.41, 3.96), FVector(4.20, 5.12, 3.96)},
        FVector::UpVector, 0.13, Trim);
    AddCord(Buckle, {FVector(5.14, -2.62, 3.86), FVector(5.36, -3.11, 3.97),
        FVector(5.22, -3.43, 3.98)}, FVector::UpVector, 0.10, FLinearColor::White);

    // Draw both sewn outlets to the centers of the two simulated lanyard ends.
    for (const double Sign : {-1.0, 1.0})
    {
        const FVector Pin(0, Sign * HalfPinSpacing, 0);
        const FVector Before(1.64, Sign * (HalfPinSpacing - 1.21), 0.12);
        const FVector Along = (Pin - Before).GetSafeNormal();
        AddSweep(Fabric, {
            {FVector(3.69, Sign * 1.05, 0.23), 0.82, 0.22},
            {FVector(4.26, Sign * (HalfPinSpacing * 0.37), 0.74), 0.84, 0.23},
            {FVector(3.91, Sign * (HalfPinSpacing * 0.59), 0.57), 0.83, 0.25},
            {Before, 0.75, 0.24}, {Pin, 0.76, 0.29}}, FVector::ForwardVector, Webbing);
        // The soft binding encloses the end ring even as the lanyard angle changes.
        AddSweep(Fabric, {
            {Pin - Along * 0.84, 0.56, 0.50}, {Pin - Along * 0.46, 0.83, 0.79},
            {Pin, 0.90, 0.86}, {Pin + Along * 0.48, 0.79, 0.76},
            {Pin + Along * 0.73, 0.55, 0.52}}, FVector::UpVector, Trim, false, 0.92);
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
