#include "FerrataCamalenoCliffToe.h"

#include "ProceduralMeshComponent.h"

namespace FerrataCamalenoCliffToe
{
namespace
{
    struct FFootwallStation
    {
        double South;
        double SampleElevation;
        double ToeEast;
        double PathEdge;
    };

    // Lower Raw/High cross-sections and the eastern edge of the actual PNOA path.
    // Positive Y is the gear-view shoulder. The raised ledge starts south of the playable apron.
    constexpr FFootwallStation SouthShoulder[] = {
        {280, -86,  75,  57}, {302, -84,  44,  64},
        {324, -81,  30,  69}, {349, -81,  25,  77},
        {372, -85,  32,  86}, {396, -86,  51,  95},
        {419, -88,  42, 103}, {445, -91,  66, 112},
        {468, -90,  82, 121}, {490, -96,  98, 131},
    };
    constexpr FFootwallStation NorthShoulder[] = {
        {-550, 129, 311, 171}, {-526, 133, 263, 158},
        {-501, 138, 242, 153}, {-470, 140, 265, 153},
        {-447, 137, 266, 153}, {-421, 141, 252, 153},
        {-397, 145, 232, 154}, {-376, 141, 245, 153},
        {-354, 140, 291, 151}, {-333, 133, 321, 151},
    };

    struct FFootwallFragment
    {
        FVector2D Center;
        double HalfLength, HalfWidth, Height, Bearing;
    };

    // Small flakes spread from the southern footwall along the outer margin of the real path.
    const FFootwallFragment SouthFragments[] = {
        {{58.0, 292.0}, 11.0,  7.0,  8.0, -36.0},
        {{36.0, 301.0},  9.0,  6.0,  5.0,  21.0},
        {{42.0, 315.0}, 16.0,  9.0, 13.0, -22.0},
        {{64.0, 321.0},  9.0,  6.0,  7.0,  36.0},
        {{19.0, 329.0},  8.0,  5.0,  5.0,  -2.0},
        {{52.0, 340.0}, 15.0, 11.0,  9.0,  18.0},
        {{27.0, 347.0}, 12.0,  8.0,  7.0, -29.0},
        {{70.0, 359.0}, 12.0,  9.0, 10.0,  54.0},
        {{44.0, 367.0}, 13.0, 10.0, 12.0, -48.0},
        {{57.0, 388.0}, 15.0,  9.0,  8.0,  32.0},
    };

    bool ToeGround(FHeightQuery Terrain, FHeightQuery Overlay, double X, double Y, double& Z)
    {
        if (!Terrain(X, Y, Z) || !FMath::IsFinite(Z)) return false;
        double Raised = 0.0;
        if (Overlay(X, Y, Raised) && FMath::IsFinite(Raised)) Z = FMath::Max(Z, Raised);
        return true;
    }

    FFootwallStation FootwallAt(TConstArrayView<FFootwallStation> Stations, double Y)
    {
        int32 I = 1;
        while (I < Stations.Num() - 1 && Y > Stations[I].South) ++I;
        const FFootwallStation& A = Stations[I - 1];
        const FFootwallStation& B = Stations[I];
        const double T = (Y - A.South) / (B.South - A.South);
        return {Y, FMath::Lerp(A.SampleElevation, B.SampleElevation, T), FMath::Lerp(A.ToeEast, B.ToeEast, T),
            FMath::Lerp(A.PathEdge, B.PathEdge, T)};
    }

    struct FToeMesh
    {
        TArray<FVector> Points;
        TArray<FVector2D> UV;
        TArray<FLinearColor> Color;
        TArray<int32> Faces;

        int32 Finish(UProceduralMeshComponent& Mesh) const
        {
            if (Faces.IsEmpty()) return 0;
            TArray<FVector> Normals;
            Normals.Init(FVector::ZeroVector, Points.Num());
            for (int32 I = 0; I < Faces.Num(); I += 3)
            {
                const int32 A = Faces[I], B = Faces[I + 1], C = Faces[I + 2];
                const FVector N = FVector::CrossProduct(Points[C] - Points[A], Points[B] - Points[A]);
                Normals[A] += N;
                Normals[B] += N;
                Normals[C] += N;
            }
            TArray<FProcMeshTangent> Tangents;
            Tangents.Reserve(Points.Num());
            for (FVector& N : Normals)
            {
                N = N.GetSafeNormal();
                FVector Tangent, Bitangent;
                N.FindBestAxisVectors(Tangent, Bitangent);
                Tangents.Emplace(Tangent, false);
            }
            Mesh.SetCollisionEnabled(ECollisionEnabled::NoCollision);
            Mesh.CreateMeshSection_LinearColor(0, Points, Faces, Normals, UV, Color, Tangents, false);
            return Faces.Num() / 3;
        }
    };

    bool BuildFootwall(FToeMesh& Out, TConstArrayView<FFootwallStation> Stations,
        FHeightQuery Terrain, FHeightQuery Overlay, FCliffQuery CliffFront)
    {
        constexpr int32 Columns = 37;
        constexpr double SampleStep = 4.0;
        constexpr double Burial = 6.0;
        constexpr double JoinOverlap = 22.0;
        // The far east and west rims are buried. The ridge is a single height field over the TIN.
        const double First = Stations[0].South, Last = Stations.Last().South;
        const int32 Rows = FMath::CeilToInt((Last - First) / SampleStep) + 1;
        FToeMesh Section;
        Section.Points.Reserve(Rows * Columns);
        for (int32 Row = 0; Row < Rows; ++Row)
        {
            const double Y = FMath::Lerp(First, Last, static_cast<double>(Row) / (Rows - 1));
            const FFootwallStation Site = FootwallAt(Stations, Y);
            float Face = 0.0f;
            if (!CliffFront(Y, Site.SampleElevation, Face) || !FMath::IsFinite(Face)) return false;
            const double Join = Face + JoinOverlap;
            if (Join < Site.ToeEast + 18.0) return false;
            double AtJoin = 0.0;
            if (!ToeGround(Terrain, Overlay, Join, Y, AtJoin)) return false;
            const double Rise = FMath::Clamp(Site.SampleElevation + Burial - AtJoin, 12.0, 82.0);
            const double EndFade = FMath::SmoothStep(0.0, 30.0, FMath::Min(Y - First, Last - Y));
            const double U = (Y - First) / (Last - First);
            for (int32 Col = 0; Col < Columns; ++Col)
            {
                const double T = static_cast<double>(Col - 5) / (Columns - 6);
                // The first few columns run into the uphill substrate behind the sampled scan.
                const double X = T < 0.0 ? Join - 245.0 * T : FMath::Lerp(Join, Site.ToeEast, T);
                double Ground = 0.0;
                if (!ToeGround(Terrain, Overlay, X, Y, Ground)) return false;
                const double Fissure1 = 0.25 + 0.06 * FMath::Sin(U * 6.7);
                const double Fissure2 = 0.49 + 0.06 * FMath::Sin(U * 10.4 + 1.2);
                const double Fissure3 = 0.75 + 0.04 * FMath::Cos(U * 9.3 - 0.8);
                const double Beds = 0.53 * (1.0 - T)
                    + 0.19 * (1.0 - FMath::SmoothStep(Fissure1 - 0.04, Fissure1 + 0.05, T))
                    + 0.16 * (1.0 - FMath::SmoothStep(Fissure2 - 0.035, Fissure2 + 0.07, T))
                    + 0.12 * (1.0 - FMath::SmoothStep(Fissure3 - 0.06, Fissure3 + 0.09, T));
                const double Joint = FMath::Min(FMath::Abs(U - 0.29 + 0.07 * T), FMath::Abs(U - 0.61 - 0.09 * T));
                const double Split = 1.0 - 0.51 * (1.0 - FMath::SmoothStep(0.014, 0.064, Joint));
                const double Shape = T < 0.0 ? FMath::SmoothStep(-5.0 / (Columns - 6), 0.0, T)
                    : Beds * FMath::Lerp(1.0, Split, FMath::SmoothStep(0.02, 0.46, T));
                const double Grain = FMath::PerlinNoise2D(FVector2D(X / 44.0 + 14.7, Y / 53.0 - 6.4));
                const double TextureHeight = 5.5 * Grain * FMath::Sin(UE_DOUBLE_PI * FMath::Max(0.0, T));
                const double Verge = FMath::Lerp(0.24, 1.0, FMath::SmoothStep(Site.PathEdge - 17.0, Site.PathEdge + 16.0, X));
                const double Relief = EndFade * Verge * FMath::Max(0.0, Rise * Shape + TextureHeight);
                Section.Points.Emplace(X, Y, Ground + Relief - Burial);
                Section.UV.Emplace(X / 105.0, Y / 105.0);
                Section.Color.Emplace(0.55 + 0.16 * Grain, 0.79 + 0.13 * Shape + 0.12 * Grain, 0.07, 1.0);
                if (Row && Col)
                {
                    const int32 C = Section.Points.Num() - 1, A = C - Columns - 1;
                    Section.Faces.Append({A, A + 1, C, A, C, C - 1});
                }
            }
        }
        const int32 Base = Out.Points.Num();
        Out.Points.Append(Section.Points);
        Out.UV.Append(Section.UV);
        Out.Color.Append(Section.Color);
        for (const int32 Face : Section.Faces) Out.Faces.Add(Base + Face);
        return true;
    }

    void BuildFragment(FToeMesh& Out, const FFootwallFragment& Stone, FHeightQuery Terrain, FHeightQuery Overlay)
    {
        constexpr int32 Corners = 8;
        constexpr int32 Rings = 3;
        const double Bearing = FMath::DegreesToRadians(Stone.Bearing);
        const FVector2D Long(FMath::Cos(Bearing), FMath::Sin(Bearing)), Wide(-Long.Y, Long.X);
        FVector Bed[Rings][Corners];
        constexpr double Spread[] = {0.84, 1.0, 0.72};
        const double Elevation[] = {-5.0, Stone.Height * 0.25, Stone.Height * 0.82};
        const FVector2D Crown = Stone.Center + Long * (0.19 * Stone.HalfLength);
        double CenterGround = 0.0, CapGround = 0.0;
        if (!ToeGround(Terrain, Overlay, Stone.Center.X, Stone.Center.Y, CenterGround) ||
            !ToeGround(Terrain, Overlay, Crown.X, Crown.Y, CapGround)) return;
        for (int32 Ring = 0; Ring < Rings; ++Ring)
            for (int32 I = 0; I < Corners; ++I)
            {
                const double Angle = UE_DOUBLE_TWO_PI * I / Corners + 0.08 * FMath::Sin(I * 3.0 + Bearing);
                const double Radius = Spread[Ring] * (1.0 + 0.19 * FMath::Sin(3.0 * Angle + Bearing));
                const FVector2D XY = Stone.Center + Long * (Stone.HalfLength * Radius * FMath::Cos(Angle))
                    + Wide * (Stone.HalfWidth * Radius * FMath::Sin(Angle));
                double Ground = 0.0;
                if (XY.Y <= 278.0 || XY.X < 6.0 || !ToeGround(Terrain, Overlay, XY.X, XY.Y, Ground)) return;
                const double Chip = Ring == 0 ? 0.0 : Stone.Height * 0.12 * FMath::Cos(Angle + Bearing);
                Bed[Ring][I] = FVector(XY.X, XY.Y, Ground + Elevation[Ring] + Chip);
            }

        const auto Vertex = [&Out, Bearing](const FVector& P, double Tone)
        {
            Out.Points.Add(P);
            Out.UV.Emplace(P.X / 105.0, P.Y / 105.0);
            Out.Color.Emplace(0.47 + 0.13 * FMath::Sin(Bearing * 4.0), Tone, 0.055, 1.0);
        };
        const int32 Base = Out.Points.Num();
        for (int32 Ring = 0; Ring < Rings; ++Ring)
            for (int32 I = 0; I < Corners; ++I)
            {
                Vertex(Bed[Ring][I], 0.72 + Ring * 0.10 + 0.063 * FMath::Sin(I * 3.4 + Bearing));
                if (Ring == 0) continue;
                const int32 A = Base + (Ring - 1) * Corners + I;
                const int32 B = Base + (Ring - 1) * Corners + ((I + 1) % Corners);
                Out.Faces.Append({A, A + Corners, B + Corners, A, B + Corners, B});
            }
        const int32 Bottom = Out.Points.Num(), Top = Bottom + 1;
        Vertex(FVector(Stone.Center.X, Stone.Center.Y, CenterGround - 8.0), 0.71);
        Vertex(FVector(Crown.X, Crown.Y, CapGround + Stone.Height), 0.93);
        for (int32 I = 0; I < Corners; ++I)
        {
            const int32 Next = (I + 1) % Corners, Rim = Base + (Rings - 1) * Corners;
            Out.Faces.Append({Bottom, Base + I, Base + Next, Top, Rim + Next, Rim + I});
        }
    }
}

int32 Build(UProceduralMeshComponent& Mesh, FHeightQuery TerrainHeight, FHeightQuery StartingGroundHeight,
    FCliffQuery CliffFront)
{
    FToeMesh Toe;
    const bool bSouthJoined = BuildFootwall(Toe, SouthShoulder, TerrainHeight, StartingGroundHeight, CliffFront);
    BuildFootwall(Toe, NorthShoulder, TerrainHeight, StartingGroundHeight, CliffFront);
    if (bSouthJoined)
        for (const FFootwallFragment& Fragment : SouthFragments)
            BuildFragment(Toe, Fragment, TerrainHeight, StartingGroundHeight);
    return Toe.Finish(Mesh);
}
}
