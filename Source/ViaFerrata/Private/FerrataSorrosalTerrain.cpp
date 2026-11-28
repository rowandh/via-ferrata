#include "FerrataSorrosalTerrain.h"

#include "FerrataSorrosalLayout.h"
#include "FerrataSorrosalWater.h"

namespace
{
    namespace Site = vf::sorrosal;

    FVector Point(const vf::Vec3& Position)
    {
        return FVector(Position.x, Position.y, Position.z);
    }

    FVector2D GroundPoint(const FVector& Position)
    {
        return FVector2D(Position.X, Position.Y);
    }

    struct FGroundStrip
    {
        FVector Start, End;
        double HalfWidthStart, HalfWidthEnd, Shoulder;

        double HeightAt(const FVector& P) const
        {
            const FVector2D Along = GroundPoint(End - Start);
            const FVector2D Offset = GroundPoint(P - Start);
            const double T = FMath::Clamp(FVector2D::DotProduct(Offset, Along) / Along.SizeSquared(), 0.0, 1.0);
            const double Distance = (Offset - Along * T).Size();
            const double Width = FMath::Lerp(HalfWidthStart, HalfWidthEnd, T);
            if (Distance >= Width + Shoulder) return P.Z;
            const double Bank = FMath::SmoothStep(Width, Width + Shoulder, Distance);
            return FMath::Lerp(FMath::Min(P.Z, FMath::Lerp(Start.Z, End.Z, T)), P.Z, Bank);
        }
    };

    using FCenterLine = vf::Vec3(*)(double);

    void AddFloor(TArray<FGroundStrip>& Strips, FCenterLine Floor, int32 Slices, double Inside, double Shoulder)
    {
        for (int32 I = 0; I < Slices; ++I)
        {
            const FVector Start = Point(Floor(static_cast<double>(I) / Slices)) - FVector::UpVector * 36.0;
            const FVector End = Point(Floor(static_cast<double>(I + 1) / Slices)) - FVector::UpVector * 36.0;
            Strips.Add({Start, End, Inside, Inside, Shoulder});
        }
    }

    vf::Vec3 BridgeFloor(double T)
    {
        vf::Vec3 Floor = Site::BridgeDeck(T);
        Floor.z -= 210.0 * Site::Ease(0.0, 0.22, T) * (1.0 - Site::Ease(0.78, 1.0, T));
        return Floor;
    }

    double BehindMainFace(const FVector& Original)
    {
        const double Edge = FMath::Min(Original.Y - Site::MinY, Site::MaxY - Original.Y);
        if (Edge <= 0.0 || Original.X < -1700.0 || Original.X > 2900.0 || Original.Z < Site::MinZ) return Original.Z;
        // A horizontal terrain triangle can otherwise poke through the 10cm
        // flysch relief as the incline turns toward a near-vertical wall.
        constexpr double Clearance = 28.0;
        double High = FMath::Min(Original.Z, Site::MaxZ);
        if (Original.X >= Site::FaceX(Original.Y, High) + Clearance) return Original.Z;
        double Low = Site::MinZ;
        for (int32 I = 0; I < 15; ++I)
        {
            const double Middle = (Low + High) * 0.5;
            if (Original.X >= Site::FaceX(Original.Y, Middle) + Clearance) Low = Middle;
            else High = Middle;
        }
        const double Blend = FMath::SmoothStep(0.0, 130.0, Edge);
        return FMath::Lerp(Original.Z, FMath::Min(Original.Z, Low - 12.0), Blend);
    }

    double UnderDrop(const FVector& Original, const FSorrosalWaterDrop& Drop)
    {
        const FVector2D Along = GroundPoint(Drop.Impact - Drop.Lip);
        const FVector2D Offset = GroundPoint(Original - Drop.Lip);
        const double T = FMath::Clamp(FVector2D::DotProduct(Offset, Along) / Along.SizeSquared(), 0.0, 1.0);
        const double Distance = (Offset - Along * T).Size();
        constexpr double AirMargin = 100.0;
        const double Width = Drop.HalfWidthAt(T) + AirMargin;
        constexpr double BankBlend = 280.0;
        if (Distance >= Width + BankBlend) return Original.Z;

        // The rock drops away behind the accelerated sheet. Recover to the
        // pool bottom at impact so the two erosion cuts don't leave a trench.
        const double Void = 44.0 + 310.0 * FMath::Sin(UE_DOUBLE_PI * 0.5 * T);
        const double Ground = FMath::Max(Drop.Impact.Z - 125.0, Drop.CenterAt(T).Z - Void);
        const double Bank = FMath::SmoothStep(Width, Width + BankBlend, Distance);
        return FMath::Lerp(FMath::Min(Original.Z, Ground), Original.Z, Bank);
    }

    double UnderPool(const FVector& Original, const FSorrosalWaterPool& Pool)
    {
        const FVector2D Offset = GroundPoint(Original - Pool.Center);
        const double Angle = FMath::DegreesToRadians(Pool.YawDegrees);
        const FVector2D Along(FMath::Cos(Angle), FMath::Sin(Angle));
        const FVector2D Across(-Along.Y, Along.X);
        const FVector2D Relative(FVector2D::DotProduct(Offset, Along) / Pool.HalfSizeCm.X,
            FVector2D::DotProduct(Offset, Across) / Pool.HalfSizeCm.Y);
        const double Radius = Relative.Size();
        constexpr double PoolRim = 1.27; // Irregular edge, plus one local terrain sample.
        const double Bank = FMath::SmoothStep(PoolRim, 1.73, Radius);
        const double Depth = FMath::Lerp(120.0, 37.0, FMath::SmoothStep(0.35, 1.0, Radius));
        return FMath::Lerp(FMath::Min(Original.Z, Pool.Center.Z - Depth), Original.Z, Bank);
    }
}

void FerrataSorrosalTerrain::Conform(TArray<FVector>& Vertices)
{
    const FSorrosalWaterLayout Water = FerrataSorrosalWater::MakeLayout();
    TArray<FGroundStrip> Strips;
    AddFloor(Strips, Site::LandingCenter, 10, 174.0, 245.0);
    AddFloor(Strips, Site::TunnelCenter, 25, 166.0, 178.0);
    AddFloor(Strips, Site::WindowCenter, 15, 174.0, 245.0);
    AddFloor(Strips, BridgeFloor, 8, 132.0, 176.0);
    AddFloor(Strips, Site::ExitCenter, 13, 174.0, 245.0);
    for (const auto& Channel : Water.Channels)
    {
        for (int32 I = 1; I < Channel.Num(); ++I)
        {
            const auto& A = Channel[I - 1];
            const auto& B = Channel[I];
            Strips.Add({A.Center - FVector::UpVector * 55.0, B.Center - FVector::UpVector * 55.0,
                A.HalfWidthCm + 75.0, B.HalfWidthCm + 75.0, 165.0});
        }
    }

    int32 Changed = 0;
    double LargestDrop = 0.0;
    for (FVector& Position : Vertices)
    {
        const FVector Original = Position;
        Position.Z = BehindMainFace(Original);
        if (Position.X >= -1350.0 && Position.X <= 7250.0 && Position.Y >= 1350.0 && Position.Y <= 9550.0)
        {
            for (const FGroundStrip& Strip : Strips)
                Position.Z = FMath::Min(Position.Z, Strip.HeightAt(Original));
            for (const auto* Drop : {&Water.Upper, &Water.Lower})
                Position.Z = FMath::Min(Position.Z, UnderDrop(Original, *Drop));
            for (const auto* Pool : {&Water.ShelfPool, &Water.BasePool})
                Position.Z = FMath::Min(Position.Z, UnderPool(Original, *Pool));
        }
        if (Position.Z < Original.Z)
        {
            ++Changed;
            LargestDrop = FMath::Max(LargestDrop, Original.Z - Position.Z);
        }
    }
    UE_LOG(LogTemp, Display, TEXT("Sorrosal: fit %d of %d terrain vertices beneath the authored gorge, max cut %.2f m"),
        Changed, Vertices.Num(), LargestDrop * 0.01);
}
