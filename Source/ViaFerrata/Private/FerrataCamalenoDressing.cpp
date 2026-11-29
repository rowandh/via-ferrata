#include "FerrataCamalenoDressing.h"

#include "Math/RandomStream.h"
#include "ProceduralMeshComponent.h"

namespace FerrataCamalenoDressing
{
namespace
{
    struct FVerge
    {
        double Y, HighwayEast, TrackWest, TrackEast;
    };

    // Conservative edges traced on the pinned near orthophoto in section centimetres.
    // The east/south map frame is shared with the initial playable scan.
    constexpr FVerge Verges[] = {
        {-5380, -2020, 1320, 2040}, {-4550, -2110, 1050, 1770},
        {-3900, -2030,  810, 1400}, {-3300, -1810,  514, 1050},
        {-2700, -1650,  200,  790}, {-2200, -1450,   18,  614},
        {-1500, -1230, -126,  448}, { -970, -1090, -275,  301},
        { -510,  -980, -339,  171}, {  -65,  -883, -348,  152},
        {  620,  -731, -349,  162}
    };

    FVerge VergeAt(double Y)
    {
        constexpr int32 Count = UE_ARRAY_COUNT(Verges);
        int32 I = 1;
        while (I < Count - 1 && Y > Verges[I].Y) ++I;
        const FVerge A = Verges[I - 1], B = Verges[I];
        const double T = FMath::Clamp((Y - A.Y) / (B.Y - A.Y), 0.0, 1.0);
        return {Y, FMath::Lerp(A.HighwayEast, B.HighwayEast, T), FMath::Lerp(A.TrackWest, B.TrackWest, T),
            FMath::Lerp(A.TrackEast, B.TrackEast, T)};
    }

    bool AllowsFootprint(const FVector2D& P, double R)
    {
        if (P.Y - R < Verges[0].Y || P.Y + R > Verges[UE_ARRAY_COUNT(Verges) - 1].Y) return false;
        // The toe apron, projected traverse stance, both harness sides, and outward fall drift.
        if (P.X + R > -327 && P.X - R < 178 && P.Y + R > -278 && P.Y - R < 265) return false;
        bool bWestOfTrack = true, bEastOfTrack = true;
        for (const double Y : {P.Y - R, P.Y, P.Y + R})
        {
            const FVerge Edge = VergeAt(Y);
            if (P.X - R < Edge.HighwayEast + 58) return false;
            bWestOfTrack &= P.X + R < Edge.TrackWest - 26;
            bEastOfTrack &= P.X - R > Edge.TrackEast + 26;
        }
        return bWestOfTrack || bEastOfTrack;
    }

    bool VisibleGround(FHeightQuery Terrain, FHeightQuery Overlay, const FVector2D& P, double& Z)
    {
        if (!Terrain(P.X, P.Y, Z) || !FMath::IsFinite(Z)) return false;
        double Extra = 0;
        if (Overlay(P.X, P.Y, Extra) && FMath::IsFinite(Extra)) Z = FMath::Max(Z, Extra);
        return true;
    }

    struct FBlock
    {
        FVector2D Center;
        double Length, Width, Height, Bearing;

        double Radius() const { return FMath::Max(Length, Width) * 1.38 + 2.0; }
    };

    struct FScatterPatch
    {
        FVector2D Center, Extent;
        double Yaw;
        double MinSize, MaxSize;
        int32 Rocks, Tufts;
    };

    // Outward pockets of scree and pasture on either side of the approach track.
    const FScatterPatch Patches[] = {
        {{ -555,  -260}, {168, 332}, 165, 3, 29, 26, 56},
        {{ -477,  -676}, {135, 274}, 103, 3, 37, 29, 59},
        {{ -643, -1145}, {330, 412}, 149, 4, 59, 38, 75},
        {{-1001, -1786}, {267, 488},  71, 4, 56, 37, 94},
        {{ -703, -2294}, {432, 546}, 115, 4, 67, 35, 87},
        {{ -995, -3020}, {634, 565}, 166, 5, 73, 32, 92},
        {{-1218, -3791}, {655, 560}, 154, 4, 64, 27, 76},
        {{ -868, -4470}, {716, 523},  43, 5, 59, 20, 68},
        {{  449,  -965}, {152, 334}, 106, 3, 39, 24, 54},
        {{  676, -1554}, {229, 435},  86, 4, 47, 24, 64},
        {{  918, -2164}, {263, 532}, 111, 3, 62, 32, 70},
        {{ 1248, -2793}, {299, 536},  50, 5, 72, 36, 49},
        {{ 1560, -3407}, {403, 665}, 122, 5, 71, 34, 49},
    };

    FVector2D InPatch(const FScatterPatch& P, FRandomStream& Random)
    {
        const double Angle = UE_DOUBLE_TWO_PI * Random.FRand();
        const double R = FMath::Sqrt(Random.FRand());
        const double X = R * FMath::Cos(Angle) * P.Extent.X;
        const double Y = R * FMath::Sin(Angle) * P.Extent.Y;
        const double Heading = FMath::DegreesToRadians(P.Yaw);
        return P.Center + FVector2D(FMath::Cos(Heading) * X - FMath::Sin(Heading) * Y,
            FMath::Sin(Heading) * X + FMath::Cos(Heading) * Y);
    }

    struct FTalus
    {
        TArray<FVector> Points;
        TArray<int32> Triangles;
        TArray<FVector2D> UV;
        TArray<FLinearColor> Color;

        void Vertex(const FVector& P, double Patina, double Shade, double Dampness)
        {
            Points.Add(P);
            UV.Emplace(P.X / 112.0, P.Y / 112.0);
            Color.Emplace(Patina, Shade, Dampness, 1.0);
        }

        void Quad(int32 A, int32 B, int32 C, int32 D)
        {
            Triangles.Append({A, B, C, A, C, D});
        }

        void Finish(UProceduralMeshComponent& Stone) const
        {
            TArray<FVector> Normals;
            Normals.Init(FVector::ZeroVector, Points.Num());
            for (int32 I = 0; I < Triangles.Num(); I += 3)
            {
                const int32 A = Triangles[I], B = Triangles[I + 1], C = Triangles[I + 2];
                const FVector N = FVector::CrossProduct(Points[C] - Points[A], Points[B] - Points[A]);
                for (const int32 Index : {A, B, C}) Normals[Index] += N;
            }
            TArray<FProcMeshTangent> Tangents;
            Tangents.Reserve(Points.Num());
            for (FVector& Normal : Normals)
            {
                Normal = Normal.GetSafeNormal();
                FVector Tangent, Other;
                Normal.FindBestAxisVectors(Tangent, Other);
                Tangents.Emplace(Tangent, false);
            }
            Stone.SetCollisionEnabled(ECollisionEnabled::NoCollision);
            Stone.CreateMeshSection_LinearColor(0, Points, Triangles, Normals, UV, Color, Tangents, false);
        }
    };

    bool BuildBlock(FTalus& Talus, FHeightQuery Terrain, FHeightQuery Overlay, const FBlock& Block, FRandomStream& Random)
    {
        double Ground = 0;
        if (!VisibleGround(Terrain, Overlay, Block.Center, Ground)) return false;
        constexpr int32 MaximumCorners = 19;
        constexpr int32 Rings = 6;
        const int32 Corners = Block.Length > 24 ? MaximumCorners : 11;
        FVector Position[Rings * MaximumCorners];
        const auto Take = [&](double A, double B) { return FMath::Lerp(A, B, static_cast<double>(Random.FRand())); };
        const double Angle = FMath::DegreesToRadians(Block.Bearing);
        const FVector2D Main(FMath::Cos(Angle), FMath::Sin(Angle)), Side(-Main.Y, Main.X);
        const double Outline[] = {.72, .96, 1.0, .88, .73, .46};
        const double Layers[] = {-.27, .035, .30, .56, .77, .88};
        const double Drift = Take(-.24, .24), Slope = Take(-.28, .30);
        const double Salt = Take(.22, .75), Offset = Take(-UE_DOUBLE_PI, UE_DOUBLE_PI);
        double Angles[MaximumCorners], Roughness[MaximumCorners];
        for (int32 Corner = 0; Corner < Corners; ++Corner)
        {
            Angles[Corner] = UE_DOUBLE_TWO_PI * (Corner + Take(-.23, .23)) / Corners;
            Roughness[Corner] = Take(.87, 1.12);
        }
        double Crown = 0;
        for (int32 Ring = 0; Ring < Rings; ++Ring)
        {
            const double D = Layers[Ring];
            for (int32 Corner = 0; Corner < Corners; ++Corner)
            {
                const double Phi = Angles[Corner];
                const double Broken = 1.0 + .12 * FMath::Sin(3 * Phi + Offset) - .075 * FMath::Cos(5 * Phi - Ring * .77);
                const double R = Outline[Ring] * Roughness[Corner] * Broken;
                const double Long = Block.Length * (R * FMath::Cos(Phi) + Drift * FMath::Max(0.0, D));
                const double Wide = Block.Width * (R * FMath::Sin(Phi) - .13 * D);
                const FVector2D P = Block.Center + Main * Long + Side * Wide;
                double Bed = 0;
                if (!VisibleGround(Terrain, Overlay, P, Bed)) return false;
                const double GlacialTilt = FMath::Clamp((Bed - Ground) * .67, -Block.Height * .44, Block.Height * .44);
                const double Edge = (.055 * FMath::Sin(2 * Phi + Offset) + .04 * FMath::Sin(5 * Phi + D * 6)) * Block.Height;
                const double Measured = Ground + GlacialTilt + Block.Height * (D + Slope * Long / Block.Length) + Edge;
                const double Z = Ring == 0 ? FMath::Min(Bed - 2.0, Measured) : Measured;
                Position[Ring * Corners + Corner] = FVector(P.X, P.Y, Z);
                Crown = FMath::Max(Crown, Z - Bed);
            }
        }
        if (Crown < .34 * Block.Height) return false;

        const int32 Base = Talus.Points.Num();
        for (int32 Ring = 0; Ring < Rings; ++Ring)
        {
            for (int32 Corner = 0; Corner < Corners; ++Corner)
            {
                const double Strata = FMath::Sin(Angles[Corner] + Ring * 1.38 + Offset);
                Talus.Vertex(Position[Ring * Corners + Corner], FMath::Clamp(Salt + Strata * .115, .12, .92),
                    .85 + .13 * Strata, Ring < 2 ? .17 : .025 + .043 * (1.0 - Layers[Ring]));
            }
            if (Ring == 0) continue;
            const int32 Last = Base + (Ring - 1) * Corners;
            for (int32 Corner = 0; Corner < Corners; ++Corner)
            {
                const int32 Next = (Corner + 1) % Corners;
                Talus.Quad(Last + Corner, Last + Corner + Corners, Last + Next + Corners, Last + Next);
            }
        }

        const FVector2D Cap = Block.Center + Main * (Drift * Block.Length * .91) - Side * (.12 * Block.Width);
        const int32 Bottom = Talus.Points.Num(), Top = Bottom + 1;
        Talus.Vertex(FVector(Block.Center.X, Block.Center.Y, Ground - Block.Height * .31 - 3), Salt, .73, .18);
        Talus.Vertex(FVector(Cap.X, Cap.Y, Ground + Block.Height * (1 + Slope * Drift)), Salt, .95, .03);
        const int32 CrownStart = Base + (Rings - 1) * Corners;
        for (int32 Corner = 0; Corner < Corners; ++Corner)
        {
            const int32 Next = (Corner + 1) % Corners;
            Talus.Triangles.Append({Bottom, Base + Corner, Base + Next});
            Talus.Triangles.Append({Top, CrownStart + Next, CrownStart + Corner});
        }
        return true;
    }

    bool AwayFromStone(const TArray<FBlock>& Blocks, const FVector2D& Center, double Footprint, double Spacing)
    {
        for (const FBlock& Other : Blocks)
        {
            const double Distance = (Center - Other.Center).SizeSquared();
            if (Distance < FMath::Square((Footprint + Other.Radius()) * Spacing)) return false;
        }
        return true;
    }

    struct FBankCrossSection
    {
        double Y, PavedEdge, PathEdge;
        double Cover[6];

        double CoverAt(double X) const
        {
            const double T = FMath::Clamp(6.0 * (X - PavedEdge - 70.0) / (PathEdge - PavedEdge - 120.0) - 0.5,
                0.0, 5.0);
            const int32 Column = FMath::Min(FMath::FloorToInt(T), 4);
            return FMath::Lerp(Cover[Column], Cover[Column + 1], T - Column);
        }
    };

    // Ground-cover estimates from six equal bands across the pinned 2023 PNOA bank.
    // Each number averages greenness and a small shade contribution in a 3.3 m north/south swath.
    // Understory is illustrative where canopy obscures the ground. Edges follow the paved shoulder and worn path.
    constexpr FBankCrossSection BankSections[] = {
        {-4300, -2175,  925, {0.22, 0.64, 0.80, 0.72, 0.82, 0.66}},
        {-3900, -2151,  740, {0.41, 0.62, 0.75, 0.74, 0.96, 0.74}},
        {-3500, -2119,  575, {0.58, 0.90, 0.76, 0.95, 0.56, 0.51}},
        {-3100, -2065,  475, {0.25, 0.80, 0.31, 0.69, 0.54, 0.44}},
        {-2700, -1983,  305, {0.17, 0.50, 0.38, 0.86, 0.81, 0.70}},
        {-2300, -1896,  166, {0.51, 0.27, 0.79, 0.84, 0.74, 0.43}},
        {-1900, -1771,   50, {0.11, 0.20, 0.32, 0.68, 0.95, 0.46}},
        {-1500, -1635,  -20, {0.09, 0.44, 0.28, 0.47, 0.80, 0.46}},
        {-1100, -1477, -135, {0.07, 0.24, 0.81, 0.63, 0.54, 0.46}},
        { -700, -1320, -255, {0.08, 0.27, 0.60, 0.58, 0.47, 0.24}},
        { -300, -1166, -330, {0.07, 0.02, 0.03, 0.01, 0.01, 0.01}},
    };

    FBankCrossSection CamalenoBankAt(double Y)
    {
        int32 I = 1;
        while (I < UE_ARRAY_COUNT(BankSections) - 1 && Y > BankSections[I].Y) ++I;
        const FBankCrossSection& A = BankSections[I - 1];
        const FBankCrossSection& B = BankSections[I];
        const double T = FMath::Clamp((Y - A.Y) / (B.Y - A.Y), 0.0, 1.0);
        FBankCrossSection Result{Y, FMath::Lerp(A.PavedEdge, B.PavedEdge, T), FMath::Lerp(A.PathEdge, B.PathEdge, T), {}};
        for (int32 Column = 0; Column < UE_ARRAY_COUNT(Result.Cover); ++Column)
            Result.Cover[Column] = FMath::Lerp(A.Cover[Column], B.Cover[Column], T);
        return Result;
    }

    void BuildBankGrass(const TArray<FBlock>& Blocks, FHeightQuery Terrain, FHeightQuery Overlay,
                        FCliffQuery CliffFront, TArray<FTransform>& Grass)
    {
        constexpr double Step = 31.0;
        FRandomStream Random(59361);
        for (double Y = -4280.0; Y < -520.0; Y += Step)
        {
            const FBankCrossSection Belt = CamalenoBankAt(Y);
            for (double X = Belt.PavedEdge + 80.0; X < Belt.PathEdge - 45.0; X += Step)
            {
                const FVector2D P(X + Random.FRandRange(-13.0, 13.0), Y + Random.FRandRange(-13.0, 13.0));
                const FBankCrossSection Site = CamalenoBankAt(P.Y);
                const double Cover = Site.CoverAt(P.X);
                const double Patch = FMath::PerlinNoise2D(P / 318.0 + FVector2D(13.8, 6.3));
                const double Edge = FMath::PerlinNoise2D(P / 121.0 + FVector2D(5.7, -8.6));
                const double Clump = 0.46 * Cover + 0.25 + 0.46 * Patch + 0.18 * Edge;
                const double Meadow = 0.76 * FMath::SmoothStep(0.32, 0.65, Clump) * (0.62 + 0.38 * Cover);
                const double Verge = (1.0 - FMath::SmoothStep(74.0, 235.0, P.X - Site.PavedEdge))
                    * 0.36 * FMath::SmoothStep(-0.24, 0.4, Patch + Edge * 0.5);
                const double Along = FMath::SmoothStep(-4300.0, -3370.0, P.Y)
                    * (1.0 - FMath::SmoothStep(-870.0, -510.0, P.Y));
                if (Random.FRand() >= Along * (Meadow + Verge)) continue;

                const double Spread = Random.FRandRange(1.00, 1.94);
                const double Height = FMath::Lerp(0.57, 1.30, FMath::Pow(static_cast<double>(Random.FRand()), 0.8))
                    + Cover * 0.15;
                // Radius includes the diagonal of the tall_a source mesh bounds at this instance scale.
                const double Radius = 12.0 * Spread;
                const FBankCrossSection North = CamalenoBankAt(P.Y - Radius), South = CamalenoBankAt(P.Y + Radius);
                if (P.X - Radius < FMath::Max(North.PavedEdge, South.PavedEdge) + 59.0 ||
                    P.X + Radius > FMath::Min(North.PathEdge, South.PathEdge) - 36.0 ||
                    !AwayFromStone(Blocks, P, Radius, 0.66)) continue;

                double Ground = 0, East = 0, NorthGround = 0;
                if (!VisibleGround(Terrain, Overlay, P, Ground) ||
                    !VisibleGround(Terrain, Overlay, P + FVector2D(16.0, 0.0), East) ||
                    !VisibleGround(Terrain, Overlay, P + FVector2D(0.0, -16.0), NorthGround)) continue;
                if (FMath::Square(East - Ground) + FMath::Square(NorthGround - Ground) > FMath::Square(15.0)) continue;
                float Face = 0;
                if (CliffFront(P.Y, Ground + 31.7 * Height, Face) && P.X + Radius > Face - 14.0) continue;
                Grass.Emplace(FRotator(0, Random.FRandRange(0.0, 360.0), 0),
                    FVector(P.X, P.Y, Ground - 1.25), FVector(Spread, Spread * 0.85, Height));
            }
        }
    }

    struct FScrubPocket
    {
        FVector2D Center, Extent;
        double Bearing;
        int32 Crowns;
    };

    // Vegetated pockets between the measured road and track in the same PNOA crop.
    // Broadleaf crowns are illustrative understory, including within photographed tree shadows.
    const FScrubPocket ScrubPockets[] = {
        {{ -608, -1060}, {164, 159},  -18, 3},
        {{-1044, -1390}, {169, 167},   13, 4},
        {{ -425, -1745}, {170, 206},  -32, 4},
        {{-1368, -1858}, {147, 181},   17, 4},
        {{ -251, -2350}, {158, 181},   25, 4},
        {{ -915, -2458}, {223, 202}, -119, 5},
        {{-1585, -2530}, {129, 194},   78, 4},
        {{-1795, -3104}, {115, 190}, -103, 3},
        {{ -430, -3187}, {236, 206},   63, 4},
        {{  287, -3620}, {159, 189},  131, 3},
    };

    struct FScrubCanopy
    {
        FVector2D Center;
        double Radius;
    };
}

void BuildBankScrub(FHeightQuery TerrainHeight, FHeightQuery StartingGroundHeight,
    const FBox& SourceBounds, TArray<FTransform>& Scrub)
{
    const FVector Extent = SourceBounds.GetExtent(), Center = SourceBounds.GetCenter();
    // The Tree Small 02 leaf mesh starts at +145.8 cm. Bury the bare stem below the fitted surface.
    constexpr double FirstLeaves = 146.0;
    if (SourceBounds.Max.Z < 440.0 || SourceBounds.Max.Z > 470.0 || Extent.X <= 0.0 || Extent.Y <= 0.0) return;

    FRandomStream Random(624963);
    TArray<FScrubCanopy> Planted;
    for (const FScrubPocket& Pocket : ScrubPockets)
    {
        const double Bearing = FMath::DegreesToRadians(Pocket.Bearing);
        const FVector2D Along(FMath::Cos(Bearing), FMath::Sin(Bearing)), Across(-Along.Y, Along.X);
        for (int32 Placed = 0, Attempt = 0; Placed < Pocket.Crowns && Attempt < Pocket.Crowns * 12; ++Attempt)
        {
            const double Angle = UE_DOUBLE_TWO_PI * Random.FRand();
            const double Distance = FMath::Sqrt(Random.FRand());
            const FVector2D P = Pocket.Center + Along * (Distance * FMath::Cos(Angle) * Pocket.Extent.X)
                + Across * (Distance * FMath::Sin(Angle) * Pocket.Extent.Y);
            const double SX = Random.FRandRange(0.22, 0.49), SY = Random.FRandRange(0.18, 0.39);
            const double Yaw = Random.FRandRange(0.0, 360.0), Radians = FMath::DegreesToRadians(Yaw);
            const FVector2D East(FMath::Cos(Radians), FMath::Sin(Radians)), North(-East.Y, East.X);
            const FVector2D HalfSize(Extent.X * SX, Extent.Y * SY);
            const FVector2D Padding(FMath::Abs(East.X) * HalfSize.X + FMath::Abs(North.X) * HalfSize.Y,
                FMath::Abs(East.Y) * HalfSize.X + FMath::Abs(North.Y) * HalfSize.Y);
            const FBankCrossSection NorthEdge = CamalenoBankAt(P.Y - Padding.Y), SouthEdge = CamalenoBankAt(P.Y + Padding.Y);
            if (P.Y + Padding.Y > -650.0 ||
                P.X - Padding.X < FMath::Max(NorthEdge.PavedEdge, SouthEdge.PavedEdge) + 64.0 ||
                P.X + Padding.X > FMath::Min(NorthEdge.PathEdge, SouthEdge.PathEdge) - 43.0) continue;

            const double Radius = HalfSize.Size();
            const auto Overlap = [&](const FScrubCanopy& Other)
            {
                return (P - Other.Center).SizeSquared() < FMath::Square(0.52 * (Radius + Other.Radius));
            };
            if (Planted.ContainsByPredicate(Overlap)) continue;

            const FVector2D Stem = P - East * (Center.X * SX) - North * (Center.Y * SY);
            double CanopyGround = 0.0, StemGround = 0.0;
            if (!VisibleGround(TerrainHeight, StartingGroundHeight, P, CanopyGround) ||
                !VisibleGround(TerrainHeight, StartingGroundHeight, Stem, StemGround)) continue;
            const double Bed = FMath::Min(CanopyGround, StemGround);
            double LowGround = Bed;
            for (double U : {-1.0, -0.5, 0.0, 0.5, 1.0})
                for (double V : {-1.0, -0.5, 0.0, 0.5, 1.0})
                {
                    const FVector2D XY = P + East * (U * HalfSize.X) + North * (V * HalfSize.Y);
                    double Z = Bed;
                    if (VisibleGround(TerrainHeight, StartingGroundHeight, XY, Z)) LowGround = FMath::Min(LowGround, Z);
                }
            const double Height = FMath::Min(Random.FRandRange(55.0, 121.0), 134.0 + LowGround - Bed);
            if (Height < 48.0) continue;
            const double SZ = (Height + 5.0) / (SourceBounds.Max.Z - FirstLeaves);
            Scrub.Emplace(FRotator(0, Yaw, 0), FVector(Stem.X, Stem.Y, Bed - FirstLeaves * SZ - 5.0),
                FVector(SX, SY, SZ));
            Planted.Add({P, Radius});
            ++Placed;
        }
    }
}

bool Build(UProceduralMeshComponent& Stone, FHeightQuery TerrainHeight, FHeightQuery StartingGroundHeight,
    FCliffQuery CliffFront, TArray<FTransform> (&Grass)[3], TArray<FTransform>& BankGrass)
{
    double Origin = 0;
    if (!VisibleGround(TerrainHeight, StartingGroundHeight, FVector2D::ZeroVector, Origin)) return false;
    FTalus Talus;
    TArray<FBlock> Blocks;
    FRandomStream Random(729413);

    // The breaks on the north shoulder continue the existing scanned footwall.
    const FVector2D RootStarts[] = {{504,-565}, {448,-529}, {436,-480}, {391,-439}, {366,-398}, {351,-357}};
    for (const FVector2D& Seed : RootStarts)
    {
        double Ground = 0;
        float Face = 0;
        if (!VisibleGround(TerrainHeight, StartingGroundHeight, Seed, Ground) ||
            !CliffFront(Seed.Y, Ground + 48.0, Face) || !FMath::IsFinite(Face)) continue;
        const double Radius = Random.FRandRange(38.0, 61.0);
        const FBlock Block{{Face - Radius * .29, Seed.Y}, Radius, Radius * .68, Radius * .82,
            Random.FRandRange(-24.0, 36.0)};
        if (AllowsFootprint(Block.Center, Block.Radius()) && AwayFromStone(Blocks, Block.Center, Block.Radius(), .56) &&
            BuildBlock(Talus, TerrainHeight, StartingGroundHeight, Block, Random)) Blocks.Add(Block);
    }
    const int32 CliffRocks = Blocks.Num();

    for (const FScatterPatch& Patch : Patches)
    {
        int32 Placed = 0;
        for (int32 Attempt = 0; Attempt < Patch.Rocks * 8 && Placed < Patch.Rocks; ++Attempt)
        {
            const FVector2D P = InPatch(Patch, Random);
            const double Weight = FMath::Pow(static_cast<double>(Random.FRand()), 2.4);
            const double L = FMath::Lerp(Patch.MinSize, Patch.MaxSize, Weight);
            const double Width = L * Random.FRandRange(.48, .89);
            const double Height = L * Random.FRandRange(.24, .93);
            const FBlock Block{P, L, Width, Height, Patch.Yaw + Random.FRandRange(-57.0, 57.0)};
            if (!AllowsFootprint(P, Block.Radius()) || !AwayFromStone(Blocks, P, Block.Radius(), .49)) continue;
            if (L > 18)
            {
                double Ground = 0;
                float Face = 0;
                if (!VisibleGround(TerrainHeight, StartingGroundHeight, P, Ground)) continue;
                if (CliffFront(P.Y, Ground + Height * .69, Face) && P.X > Face - Block.Radius() * .2) continue;
            }
            if (!BuildBlock(Talus, TerrainHeight, StartingGroundHeight, Block, Random)) continue;
            Blocks.Add(Block);
            ++Placed;
        }
    }
    if (Blocks.IsEmpty()) return false;

    int32 Tufts = 0;
    for (const FScatterPatch& Patch : Patches)
    {
        int32 Placed = 0;
        for (int32 Attempt = 0; Attempt < Patch.Tufts * 5 && Placed < Patch.Tufts; ++Attempt)
        {
            const FVector2D P = InPatch(Patch, Random);
            if (!AllowsFootprint(P, 30.0) || !AwayFromStone(Blocks, P, 18, .58)) continue;
            double Ground = 0;
            if (!VisibleGround(TerrainHeight, StartingGroundHeight, P, Ground)) continue;
            float Face = 0;
            if (CliffFront(P.Y, Ground + 22.0, Face) && P.X > Face - 9.0) continue;
            const FVector Root(P.X, P.Y, Ground - 1.2);
            const FRotator Rotation(0, Random.FRandRange(0.0, 360.0), 0);
            const FVector Scale(Random.FRandRange(.52, .97), Random.FRandRange(.52, .97), Random.FRandRange(.47, .82));
            Grass[Random.RandRange(0, 2)].Emplace(Rotation, Root, Scale);
            ++Placed;
            ++Tufts;
        }
    }
    Talus.Finish(Stone);
    BuildBankGrass(Blocks, TerrainHeight, StartingGroundHeight, CliffFront, BankGrass);
    UE_LOG(LogTemp, Display, TEXT("Camaleno dressing: %d rooted blocks (%d at the scanned footwall), %d fitted grass tufts"),
        Blocks.Num(), CliffRocks, Tufts);
    return true;
}
}
