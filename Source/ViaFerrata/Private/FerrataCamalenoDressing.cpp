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
}

bool Build(UProceduralMeshComponent& Stone, FHeightQuery TerrainHeight, FHeightQuery StartingGroundHeight,
    FCliffQuery CliffFront, TArray<FTransform> (&Grass)[3])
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
    UE_LOG(LogTemp, Display, TEXT("Camaleno dressing: %d rooted blocks (%d at the scanned footwall), %d fitted grass tufts"),
        Blocks.Num(), CliffRocks, Tufts);
    return true;
}
}
