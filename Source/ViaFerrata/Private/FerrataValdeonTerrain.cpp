#include "FerrataValdeonTerrain.h"

#include "FerrataCoordinates.h"
#include "FerrataValdeonLayout.h"
#include "ProceduralMeshComponent.h"

namespace
{
    constexpr double RiverBegin = -9200.0;
    constexpr double RiverEnd = 9900.0;
    constexpr double FitCell = 520.0;

    double CaresCenter(double Y)
    {
        // Cares reference stations in the east/south frame, with bends between them.
        const double Bridge = FMath::GetMappedRangeValueUnclamped(FVector2D(-3024, 617), FVector2D(1064, 1342), Y);
        const double Upstream = FMath::GetMappedRangeValueUnclamped(FVector2D(617, 6828), FVector2D(1342, 1742), Y);
        const double Blend = FMath::SmoothStep(-1500.0, 2500.0, Y);
        return FMath::Lerp(Bridge, Upstream, Blend) + 62.0 * FMath::Sin(Y / 731.0) * FMath::SmoothStep(850.0, 4500.0, FMath::Abs(Y));
    }

    double CaresHeight(double Y)
    {
        // The river falls north beneath the bridge. The furthest upstream bend
        // climbs toward the unmodified terrain and its visible riverbed.
        return -2800.0 + 0.020 * Y + 1440.0 * FMath::SmoothStep(5300.0, RiverEnd, Y);
    }

    double CaresHalfWidth(double Y)
    {
        return 210.0 + 51.0 * FMath::Sin(Y / 1410.0) + 36.0 * FMath::Cos(Y / 557.0);
    }

    double EndBlend(double Y)
    {
        return FMath::SmoothStep(RiverBegin, RiverBegin + 2050.0, Y)
            * (1.0 - FMath::SmoothStep(RiverEnd - 1450.0, RiverEnd, Y));
    }

    struct FFootClearance
    {
        FVector Origin;
        double Radius;
    };

    FIntPoint Cell(double X, double Y)
    {
        return FIntPoint(FMath::FloorToInt32(X / FitCell), FMath::FloorToInt32(Y / FitCell));
    }
}

void FerrataValdeonTerrain::Conform(TArray<FVector>& Vertices)
{
    namespace Route = vf::valdeon;
    TMap<FIntPoint, TArray<FFootClearance>> Corridor;
    const vf::CourseProfile Profile = Route::MakeProfile();
    for (const vf::Hold& Hold : Profile.holds)
    {
        const bool bWalking = Route::IsWalking(Hold.row);
        if (Hold.narrowFooting) continue;
        const FVector Floor = bWalking ? ToUnrealVector(Route::WalkingFloor(Hold.row))
            : ToUnrealVector(Route::StandingPosition(Hold)) - ToUnrealVector(Route::Forward(Hold.row)) * 70.0 - FVector(0, 0, 150);
        const double Radius = bWalking ? FMath::Max(130.0, Route::FloorHalfWidth(Hold.row)) + 185.0 : 430.0;
        const FIntPoint Lo = Cell(Floor.X - Radius, Floor.Y - Radius);
        const FIntPoint Hi = Cell(Floor.X + Radius, Floor.Y + Radius);
        for (int32 Y = Lo.Y; Y <= Hi.Y; ++Y)
            for (int32 X = Lo.X; X <= Hi.X; ++X)
                Corridor.FindOrAdd(FIntPoint(X, Y)).Add({Floor, Radius});
    }

    const FVector Near = ToUnrealVector(Route::WalkingFloor(Route::BridgeFirst(1)));
    const FVector Far = ToUnrealVector(Route::WalkingFloor(Route::BridgeLast(1)));
    const FVector2D AcrossBasin = FVector2D(Far - Near);
    int32 Changed = 0;
    for (FVector& Position : Vertices)
    {
        const double SourceHeight = Position.Z;
        if (Position.X > -1700 && Position.X < 5000 && Position.Y > RiverBegin && Position.Y < RiverEnd)
        {
            const double Distance = FMath::Abs(Position.X - CaresCenter(Position.Y));
            const double Water = CaresHeight(Position.Y);
            const double Bank = FMath::Max(0.0, Distance - CaresHalfWidth(Position.Y) * 0.88);
            const double Scarp = Water - 125.0 + Bank * 1.85 + 47.0 * FMath::Sin(Position.Y / 133.0 + Position.X / 289.0);
            const double Influence = EndBlend(Position.Y) * (1.0 - FMath::SmoothStep(1100.0, 1570.0, Distance));
            Position.Z = FMath::Lerp(Position.Z, FMath::Min(Position.Z, Scarp), Influence);
        }
        if (Position.X > Near.X - 760 && Position.X < Far.X + 760 && Position.Y > Near.Y && Position.Y < Far.Y)
        {
            const FVector2D Relative = FVector2D(Position - Near);
            const double T = FVector2D::DotProduct(Relative, AcrossBasin) / AcrossBasin.SizeSquared();
            if (T > 0.012 && T < 0.988)
            {
                const double Cross = (Relative - T * AcrossBasin).Size();
                const double Open = FMath::Sin(UE_DOUBLE_PI * T);
                const double Lip = FMath::Lerp(Near.Z, Far.Z, T) - (95.0 + 1685.0 * Open);
                const double Influence = 1.0 - FMath::SmoothStep(270.0, 680.0, Cross);
                Position.Z = FMath::Lerp(Position.Z, FMath::Min(Position.Z, Lip), Influence);
            }
        }
        if (const TArray<FFootClearance>* Samples = Corridor.Find(Cell(Position.X, Position.Y)))
            for (const FFootClearance& Sample : *Samples)
            {
                const double Distance = FVector::Dist2D(Position, Sample.Origin);
                if (Distance >= Sample.Radius) continue;
                const double Weight = 1.0 - FMath::SmoothStep(Sample.Radius * 0.34, Sample.Radius, Distance);
                const double Ceiling = Sample.Origin.Z - 17.0;
                Position.Z = FMath::Min(Position.Z, FMath::Lerp(SourceHeight, Ceiling, Weight));
            }
        Changed += Position.Z < SourceHeight - 0.01;
    }
    UE_LOG(LogTemp, Display, TEXT("Valdeon: fitted Cares, bridge gap and footing at %d terrain vertices"), Changed);
}

void FerrataValdeonTerrain::BuildCares(UProceduralMeshComponent& River)
{
    constexpr int32 Rows = 355;
    constexpr int32 Columns = 15;
    TArray<FVector> Vertices, Normals;
    TArray<FVector2D> FlowUV;
    TArray<FLinearColor> Mask;
    TArray<FProcMeshTangent> Tangents;
    TArray<int32> Triangles;
    for (int32 Row = 0; Row < Rows; ++Row)
    {
        const double Y = FMath::Lerp(RiverBegin + 1020.0, RiverEnd - 690.0, static_cast<double>(Row) / (Rows - 1));
        for (int32 Col = 0; Col < Columns; ++Col)
        {
            const double T = 2.0 * Col / (Columns - 1) - 1.0;
            const double X = CaresCenter(Y) + (CaresHalfWidth(Y) + 23.0 * FMath::Sin(Y / 251.0 + T)) * T;
            const double Shore = FMath::SmoothStep(0.58, 1.0, FMath::Abs(T));
            const double Z = CaresHeight(Y) + 4.0 * FMath::Sin(X / 57.0 - Y / 88.0) * (1.0 - Shore);
            Vertices.Emplace(X, Y, Z);
            Normals.Emplace(0, 0, 1);
            FlowUV.Emplace((X - CaresCenter(Y)) / 57.0, -Y / 100.0);
            Mask.Emplace(1.0, Shore, 0, 1);
            Tangents.Emplace(FVector::ForwardVector, true);
            if (Row < Rows - 1 && Col < Columns - 1)
            {
                const int32 A = Row * Columns + Col;
                // Match Unreal's top-facing winding for east/south samples.
                Triangles.Append({A, A + Columns + 1, A + 1, A, A + Columns, A + Columns + 1});
            }
        }
    }
    River.SetCollisionEnabled(ECollisionEnabled::NoCollision);
    River.SetCastShadow(false);
    River.CreateMeshSection_LinearColor(0, Vertices, Triangles, Normals, FlowUV, {}, {}, {}, Mask, Tangents, false);
}
