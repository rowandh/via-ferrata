#include "FerrataCamalenoFieldBoundary.h"

#include "Math/RandomStream.h"
#include "ProceduralMeshComponent.h"

namespace FerrataCamalenoFieldBoundary
{
namespace
{
    struct FStation
    {
        double East, South, Crest, HalfWidth;
    };

    // Plan trace from the georeferenced PNOA 2023 near orthophoto.
    // The standing limestone and its heights interpret the broken boundary visible in the raster.
    constexpr FStation Boundary[] = {
        {-10310, -9000, 26, 26}, {-10190, -8880, 39, 27}, {-9800, -8665, 40, 30},
        { -9460, -8515, 47, 32}, { -9120, -8380, 33, 28}, {-8780, -8225, 31, 24},
        { -8350, -8020, 43, 27}, { -8000, -7855, 24, 24}, {-7900, -8080, 38, 26},
        { -7800, -8340, 43, 26}, { -7740, -8575, 34, 23}, {-7630, -8735, 16, 18},
    };

    struct FBoundaryMesh
    {
        TArray<FVector> Points, Normals;
        TArray<int32> Faces;
        TArray<FVector2D> UV;
        TArray<FLinearColor> Colors;
        TArray<FProcMeshTangent> Tangents;

        void Triangle(const FVector& A, const FVector& B, const FVector& C, const FLinearColor& Color)
        {
            const FVector Normal = FVector::CrossProduct(C - A, B - A).GetSafeNormal();
            if (Normal.IsNearlyZero()) return;
            FVector Tangent, Other;
            Normal.FindBestAxisVectors(Tangent, Other);
            const int32 First = Points.Num();
            for (const FVector& P : {A, B, C})
            {
                Points.Add(P);
                Normals.Add(Normal);
                UV.Emplace(P.X / 85.0, P.Y / 85.0);
                Colors.Add(Color);
                Tangents.Emplace(Tangent, false);
            }
            Faces.Append({First, First + 1, First + 2});
        }
    };

    void FitStone(FBoundaryMesh& Mesh, FGroundHeight GroundHeight, FRandomStream& Random,
        const FVector2D& Center, const FVector2D& Line, double HalfLength, double HalfWidth, double Height)
    {
        double Bed = 0.0;
        if (!GroundHeight(Center.X, Center.Y, Bed) || !FMath::IsFinite(Bed)) return;
        const double Twist = Random.FRandRange(-.19f, .19f);
        const FVector2D Along(Line.X * FMath::Cos(Twist) - Line.Y * FMath::Sin(Twist),
            Line.Y * FMath::Cos(Twist) + Line.X * FMath::Sin(Twist));
        const FVector2D Across(-Along.Y, Along.X);
        const double Perimeter[][2] = {
            {-1, -.50}, {-.64, -1}, {.52, -1}, {1, -.54},
            {1, .61}, {.55, 1}, {-.48, 1}, {-1, .38}
        };
        constexpr int32 Corners = UE_ARRAY_COUNT(Perimeter);
        constexpr double Profile[] = {.86, 1.0, .68};
        FVector Points[UE_ARRAY_COUNT(Profile)][Corners];
        for (int32 I = 0; I < Corners; ++I)
        {
            const double X = Perimeter[I][0] * HalfLength * Random.FRandRange(.85f, 1.10f);
            const double Y = Perimeter[I][1] * HalfWidth * Random.FRandRange(.82f, 1.10f);
            const double Fracture = Height * Random.FRandRange(-.10f, .09f);
            for (int32 Layer = 0; Layer < UE_ARRAY_COUNT(Profile); ++Layer)
            {
                const double Radius = Profile[Layer];
                const FVector2D XY = Center + Along * (X * Radius + Layer * 1.8)
                    + Across * (Y * Radius - Layer * 1.5);
                double Ground = 0.0;
                if (!GroundHeight(XY.X, XY.Y, Ground) || !FMath::IsFinite(Ground)) return;
                const double Foot = Bed + (Ground - Bed) * .70;
                const double Level[] = {
                    Ground - 10.0, FMath::Max(Ground + 2.0, Foot + Height * .32 + Fracture * .42),
                    FMath::Max(Ground + 4.0, Foot + Height + Fracture)
                };
                Points[Layer][I] = FVector(XY.X, XY.Y, Level[Layer]);
            }
        }

        const float Patina = Random.FRandRange(.37f, .65f);
        const FLinearColor FootColor(Patina, Random.FRandRange(.28f, .40f), .48f, 1.f);
        const FLinearColor FaceColor(Patina, Random.FRandRange(.35f, .52f), .31f, 1.f);
        const FLinearColor CrownColor(Patina, Random.FRandRange(.43f, .57f), .27f, 1.f);
        for (int32 I = 0; I < Corners; ++I)
        {
            const int32 Next = (I + 1) % Corners;
            for (int32 Layer = 0; Layer < 2; ++Layer)
            {
                const FLinearColor& Color = Layer == 0 ? FootColor : FaceColor;
                Mesh.Triangle(Points[Layer][I], Points[Layer + 1][I], Points[Layer + 1][Next], Color);
                Mesh.Triangle(Points[Layer][I], Points[Layer + 1][Next], Points[Layer][Next], Color);
            }
        }
        for (int32 I = 1; I < Corners - 1; ++I)
            Mesh.Triangle(Points[2][0], Points[2][I + 1], Points[2][I], CrownColor);
    }
}

int32 Build(UProceduralMeshComponent& Mesh, FGroundHeight GroundHeight)
{
    FBoundaryMesh Stone;
    FRandomStream Random(263571);
    for (int32 Index = 1; Index < UE_ARRAY_COUNT(Boundary); ++Index)
    {
        const FStation A = Boundary[Index - 1], B = Boundary[Index];
        const FVector2D Start(A.East, A.South), Delta(B.East - A.East, B.South - A.South);
        const double Length = FMath::Sqrt(Delta.SizeSquared());
        const FVector2D Along = Delta * (1.0 / Length), Across(-Along.Y, Along.X);
        for (double Offset = 0.0; Offset < Length;)
        {
            const double Usable = FMath::Min(Length - Offset, static_cast<double>(Random.FRandRange(49.f, 110.f)));
            const double T = (Offset + .5 * Usable) / Length;
            Offset += Usable;
            if (Usable < 24.0 || Random.FRand() < .12f) continue;
            const double Width = FMath::Lerp(A.HalfWidth, B.HalfWidth, T);
            const double Height = FMath::Lerp(A.Crest, B.Crest, T) * Random.FRandRange(.57f, 1.24f);
            const FVector2D Center = Start + Delta * T + Across * Random.FRandRange(-12.f, 12.f);
            FitStone(Stone, GroundHeight, Random, Center, Along, Usable * Random.FRandRange(.39f, .51f), Width, Height);
            if (Random.FRand() < .37f)
            {
                const double Side = Random.FRand() < .5f ? -1.0 : 1.0;
                const FVector2D Fallen = Center + Across * (Side * Width * Random.FRandRange(1.4f, 2.2f));
                FitStone(Stone, GroundHeight, Random, Fallen, Along, Usable * .20, Width * .62, Height * .31);
            }
        }
    }
    Mesh.SetCollisionEnabled(ECollisionEnabled::NoCollision);
    if (Stone.Faces.IsEmpty()) return 0;
    Mesh.CreateMeshSection_LinearColor(0, Stone.Points, Stone.Faces, Stone.Normals, Stone.UV,
        Stone.Colors, Stone.Tangents, false);
    return Stone.Faces.Num() / 3;
}
}
