#include "FerrataSorrosalWater.h"
#include "FerrataSorrosalLayout.h"

#include "Components/LocalFogVolumeComponent.h"
#include "GameFramework/Actor.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "ProceduralMeshComponent.h"

namespace
{
    constexpr double GravityCm = 981.0;
    constexpr double InitialFallSpeedCm = 175.0;

    struct FWaterMesh
    {
        TArray<FVector> Positions, Normals;
        TArray<FVector2D> UV, Detail, FlowOffset;
        TArray<FLinearColor> Colors;
        TArray<FProcMeshTangent> Tangents;
        TArray<int32> Triangles;

        void Vertex(const FVector& Position, const FVector& Normal, const FVector& Tangent,
                    const FVector2D& Texcoord, const FVector2D& Secondary, const FLinearColor& Color,
                    const FVector2D& Offset = FVector2D::ZeroVector)
        {
            Positions.Add(Position);
            Normals.Add(Normal);
            UV.Add(Texcoord);
            Detail.Add(Secondary);
            FlowOffset.Add(Offset);
            Colors.Add(Color);
            Tangents.Emplace(Tangent, true);
        }

        void Quad(int32 A, int32 B, int32 C, int32 D)
        {
            Triangles.Append({A, B, C, A, C, D});
        }

        void Attach(AActor& Owner, FName Name, UMaterialInterface& Material, float BoundsScale = 1.0f, bool bShadow = false) const
        {
            auto* Mesh = NewObject<UProceduralMeshComponent>(&Owner, Name);
            Mesh->SetupAttachment(Owner.GetRootComponent());
            Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
            Mesh->SetCastShadow(bShadow);
            Mesh->SetBoundsScale(BoundsScale);
            Mesh->SetMaterial(0, &Material);
            Mesh->CreateMeshSection_LinearColor(0, Positions, Triangles, Normals, UV, Detail, FlowOffset, {}, Colors, Tangents, false);
            Owner.AddInstanceComponent(Mesh);
            Mesh->RegisterComponent();
        }
    };

    FVector Horizontal(const FVector& Direction)
    {
        return FVector(Direction.X, Direction.Y, 0.0);
    }

    double BasinContour(double Angle)
    {
        return 1.0 + 0.07 * FMath::Sin(3.0 * Angle + 0.8)
            + 0.06 * FMath::Sin(7.0 * Angle - 0.25) + 0.025 * FMath::Sin(15.0 * Angle);
    }

    bool IsValidDrop(const FSorrosalWaterDrop& Drop)
    {
        return !Drop.Lip.ContainsNaN() && !Drop.Impact.ContainsNaN() && Drop.Lip.Z - Drop.Impact.Z > 200.0
            && FMath::IsFinite(Drop.LipHalfWidthCm) && Drop.LipHalfWidthCm > 0.0
            && FMath::IsFinite(Drop.ImpactHalfWidthCm) && Drop.ImpactHalfWidthCm > 0.0
            && FMath::IsFinite(Drop.MistRadiusCm) && Drop.MistRadiusCm > 0.0;
    }

    bool IsValidPool(const FSorrosalWaterPool& Pool)
    {
        return !Pool.Center.ContainsNaN() && !Pool.HalfSizeCm.ContainsNaN()
            && Pool.HalfSizeCm.X > 0.0 && Pool.HalfSizeCm.Y > 0.0 && FMath::IsFinite(Pool.YawDegrees);
    }

    FWaterMesh MakeSheet(const FSorrosalWaterDrop& Drop)
    {
        const FVector Drift = Horizontal(Drop.Impact - Drop.Lip);
        const FVector Outward = Drift.GetSafeNormal(SMALL_NUMBER, -FVector::ForwardVector);
        const FVector Across = FVector::CrossProduct(FVector::UpVector, Outward);
        const double Height = Drop.Lip.Z - Drop.Impact.Z;
        const double Flight = Drop.FlightSeconds();
        const int32 Rows = FMath::Clamp(FMath::CeilToInt32(Height / 34.0), 32, 180);
        constexpr int32 Columns = 42;
        FWaterMesh Mesh;
        for (int32 Row = 0; Row <= Rows; ++Row)
        {
            const double Fraction = static_cast<double>(Row) / Rows;
            const double Seconds = Fraction * Flight;
            const FVector Center = Drop.CenterAt(Fraction);
            const double Fall = Drop.Lip.Z - Center.Z;
            const double HeightFraction = Fall / Height;
            const double Spread = Drop.HalfWidthAt(Fraction);
            const double Disruption = FMath::SmoothStep(0.04, 0.28, HeightFraction);
            const double Depth = Spread * FMath::Lerp(0.18, 0.47, FMath::SmoothStep(0.12, 0.88, HeightFraction));
            const double Bend = 0.10 * FMath::Sin(Fraction * 11.0) + 0.065 * FMath::Sin(Fraction * 23.0 + 0.6);
            const double DriftAcross = Spread * Disruption * (0.047 * FMath::Sin(12.2 * Fraction)
                + 0.033 * FMath::Sin(27.2 * Fraction + 0.4));
            for (int32 Column = 0; Column <= Columns; ++Column)
            {
                const double U = static_cast<double>(Column) / Columns;
                const double Turn = U * UE_DOUBLE_TWO_PI + Bend;
                const double Churn = 1.0 + Disruption * (0.084 * FMath::Sin(3.0 * Turn + 4.0 * Fraction)
                    + 0.039 * FMath::Sin(7.0 * Turn - 12.0 * Fraction) + 0.018 * FMath::Sin(11.0 * Turn + 19.0 * Fraction));
                const FVector Offset = Across * (FMath::Sin(Turn) * Spread * Churn + DriftAcross)
                    + Outward * (Depth * (1.13 + FMath::Cos(Turn) * Churn));
                Mesh.Vertex(Center + Offset, Outward, Across, FVector2D(U, Seconds), FVector2D(HeightFraction, Fall * 0.01),
                    FLinearColor::White, FVector2D(Offset.X, Offset.Y));
                if (Row < Rows && Column < Columns)
                {
                    const int32 A = Row * (Columns + 1) + Column;
                    Mesh.Quad(A, A + 1, A + Columns + 2, A + Columns + 1);
                }
            }
        }
        constexpr int32 Stride = Columns + 1;
        for (int32 Row = 0; Row <= Rows; ++Row)
        {
            for (int32 Column = 0; Column <= Columns; ++Column)
            {
                const int32 I = Row * Stride + Column;
                const FVector Down = Mesh.Positions[FMath::Min(Row + 1, Rows) * Stride + Column]
                    - Mesh.Positions[FMath::Max(Row - 1, 0) * Stride + Column];
                const FVector Side = Mesh.Positions[Row * Stride + (Column + 1) % Columns]
                    - Mesh.Positions[Row * Stride + (Column + Columns - 1) % Columns];
                Mesh.Normals[I] = FVector::CrossProduct(Down, Side).GetSafeNormal();
                Mesh.Tangents[I] = FProcMeshTangent(Side.GetSafeNormal(), true);
            }
        }
        return Mesh;
    }

    FWaterMesh MakePool(const FSorrosalWaterPool& Pool, const FVector& Impact)
    {
        FWaterMesh Mesh;
        const double Angle = FMath::DegreesToRadians(Pool.YawDegrees);
        const FVector Along(FMath::Cos(Angle), FMath::Sin(Angle), 0.0);
        const FVector Across(-Along.Y, Along.X, 0.0);
        const auto Vertex = [&](const FVector& Position, double Radius)
        {
            const FVector Local = Position - Pool.Center;
            const FVector FromStrike = Position - Impact;
            Mesh.Vertex(Position, FVector::UpVector, Across,
                FVector2D(FVector::DotProduct(Local, Across), FVector::DotProduct(Local, Along)) * 0.01,
                FVector2D(FVector::DotProduct(FromStrike, Across), FVector::DotProduct(FromStrike, Along)) * 0.01,
                FLinearColor(0.0, Radius, 0.0, 1.0));
        };
        constexpr int32 Rings = 6;
        constexpr int32 Sides = 72;
        Vertex(Pool.Center, 0.0);
        for (int32 Ring = 1; Ring <= Rings; ++Ring)
        {
            for (int32 Side = 0; Side < Sides; ++Side)
            {
                const double Rotation = UE_DOUBLE_TWO_PI * Side / Sides;
                const double Radius = static_cast<double>(Ring) / Rings;
                const double Bank = BasinContour(Rotation);
                Vertex(Pool.Center + Radius * Bank * (Along * (Pool.HalfSizeCm.X * FMath::Cos(Rotation))
                    + Across * (Pool.HalfSizeCm.Y * FMath::Sin(Rotation))), Radius);
                const int32 A = 1 + (Ring - 1) * Sides + Side;
                const int32 B = 1 + (Ring - 1) * Sides + (Side + 1) % Sides;
                if (Ring == 1)
                    Mesh.Triangles.Append({0, B, A});
                else
                    Mesh.Quad(A - Sides, B - Sides, B, A);
            }
        }
        return Mesh;
    }

    FWaterMesh MakePoolRim(const FSorrosalWaterPool& Pool, const TArray<TArray<FSorrosalWaterChannelPoint>>& Channels,
                           TFunctionRef<double(double, double)> SampleGroundZ)
    {
        FWaterMesh Mesh;
        const double Angle = FMath::DegreesToRadians(Pool.YawDegrees);
        const FVector Along(FMath::Cos(Angle), FMath::Sin(Angle), 0.0);
        const FVector Across(-Along.Y, Along.X, 0.0);
        constexpr double Radii[] = {0.78, 0.87, 0.95, 1.02, 1.13, 1.29, 1.47, 1.66, 1.86, 2.05};
        constexpr double ShoreHeights[] = {-52.0, -22.0, 9.0, 22.0, 24.0, 2.0, -31.0, -37.0, -42.0, -48.0};
        constexpr int32 Rings = UE_ARRAY_COUNT(Radii);
        constexpr int32 Sides = 100;
        for (int32 Ring = 0; Ring < Rings; ++Ring)
        {
            for (int32 Side = 0; Side < Sides; ++Side)
            {
                const double Turn = UE_DOUBLE_TWO_PI * Side / Sides;
                const FVector Radius = BasinContour(Turn) * (Along * (Pool.HalfSizeCm.X * FMath::Cos(Turn))
                    + Across * (Pool.HalfSizeCm.Y * FMath::Sin(Turn)));
                const FVector Shoulder = Pool.Center + Radius * 1.47;
                const double Depth = FMath::Clamp((Pool.Center.Z - SampleGroundZ(Shoulder.X, Shoulder.Y)) / 610.0, 0.0, 1.0);
                // Open banks broaden into sloping strata. Where the natural bank
                // rises beside the pool, keep the rock support short and buried.
                const double RockShape = 0.76 + 0.19 * FMath::Sin(Turn * 3.0 + 0.2)
                    + 0.15 * FMath::Sin(Turn * 6.0 - 0.45);
                const double Abutment = FMath::SmoothStep(1.03, 2.05, Radii[Ring]);
                FVector P = Pool.Center + Radius * (Radii[Ring] + Depth * RockShape * Abutment);
                P.Z += ShoreHeights[Ring] + 5.0 * FMath::Sin(Turn * 13.0 + Ring * 0.85)
                    + 2.7 * FMath::Sin(Turn * 31.0 - 0.6);
                if (Abutment > 0.0)
                {
                    const double GroundZ = FMath::Max(Pool.Center.Z - 3000.0, SampleGroundZ(P.X, P.Y));
                    const double BrokenLayers = (1.0 - Abutment) * (24.0 * FMath::Sin(Turn * 7.0 + 0.20 * Ring)
                        + 14.0 * FMath::Sin(Turn * 14.0 - 0.45 * Ring));
                    P.Z = FMath::Lerp(P.Z, GroundZ - 45.0, Abutment) + BrokenLayers;
                }
                const double RimDrop = FMath::Lerp(140.0, 850.0, Abutment);
                for (const auto& Channel : Channels)
                {
                    for (int32 I = 1; I < Channel.Num(); ++I)
                    {
                        const auto& A = Channel[I - 1];
                        const auto& B = Channel[I];
                        const FVector Edge = Horizontal(B.Center - A.Center);
                        const double Alpha = FMath::Clamp(FVector::DotProduct(Horizontal(P - A.Center), Edge)
                            / FMath::Max(1.0, Edge.SizeSquared()), 0.0, 1.0);
                        const FVector Water = FMath::Lerp(A.Center, B.Center, Alpha);
                        if (Water.Z > Pool.Center.Z + 145.0 || Water.Z < Pool.Center.Z - RimDrop) continue;
                        const double Distance = Horizontal(P - Water).Size();
                        const double Width = FMath::Lerp(A.HalfWidthCm, B.HalfWidthCm, Alpha);
                        const double Bank = 1.0 - FMath::SmoothStep(1.16 * Width, 1.90 * Width, Distance);
                        const double Spill = 1.0 - FMath::SmoothStep(0.55 * RimDrop, RimDrop, Pool.Center.Z - Water.Z);
                        P.Z = FMath::Lerp(P.Z, FMath::Min(P.Z, Water.Z - 12.0), Bank * Spill);
                    }
                }
                const double Sandstone = 0.56 + 0.27 * FMath::Sin(0.16 * P.Z - 0.006 * P.Y);
                Mesh.Vertex(P, FVector::UpVector, Across, FVector2D(P.X, P.Y) * 0.01,
                    FVector2D::ZeroVector, FLinearColor(Sandstone, 0.57 + 0.15 * FMath::Sin(Turn * 11.0 + Ring),
                        FMath::Lerp(0.84, 0.19, Abutment), 1.0));
                if (Ring < Rings - 1)
                {
                    const int32 A = Ring * Sides + Side;
                    const int32 B = Ring * Sides + (Side + 1) % Sides;
                    Mesh.Quad(A, B, B + Sides, A + Sides);
                }
            }
        }
        for (int32 Ring = 0; Ring < Rings; ++Ring)
        {
            for (int32 Side = 0; Side < Sides; ++Side)
            {
                const int32 I = Ring * Sides + Side;
                const FVector Out = Mesh.Positions[FMath::Min(Ring + 1, Rings - 1) * Sides + Side]
                    - Mesh.Positions[FMath::Max(Ring - 1, 0) * Sides + Side];
                const FVector Around = Mesh.Positions[Ring * Sides + (Side + 1) % Sides]
                    - Mesh.Positions[Ring * Sides + (Side + Sides - 1) % Sides];
                Mesh.Normals[I] = FVector::CrossProduct(Out, Around).GetSafeNormal();
                Mesh.Tangents[I] = FProcMeshTangent(Around.GetSafeNormal(), true);
            }
        }
        return Mesh;
    }

    FWaterMesh MakeChannels(const TArray<TArray<FSorrosalWaterChannelPoint>>& Channels)
    {
        FWaterMesh Mesh;
        constexpr int32 Columns = 12;
        for (const auto& Channel : Channels)
        {
            if (Channel.Num() < 2) continue;
            double Distance = 0.0;
            const int32 Start = Mesh.Positions.Num();
            for (int32 Row = 0; Row < Channel.Num(); ++Row)
            {
                const auto& Point = Channel[Row];
                if (Row > 0) Distance += FVector::Dist(Channel[Row - 1].Center, Point.Center);
                const FVector Direction = (Channel[FMath::Min(Row + 1, Channel.Num() - 1)].Center
                    - Channel[FMath::Max(Row - 1, 0)].Center).GetSafeNormal();
                const FVector Across = FVector::CrossProduct(FVector::UpVector, Direction).GetSafeNormal();
                const FVector Normal = FVector::CrossProduct(Direction, Across).GetSafeNormal();
                for (int32 Col = 0; Col <= Columns; ++Col)
                {
                    const double U = static_cast<double>(Col) / Columns * 2.0 - 1.0;
                    const double Bank = 1.0 + 0.09 * FMath::Sin(Distance * 0.027 + U * 2.0);
                    const FVector P = Point.Center + Across * (U * Point.HalfWidthCm * Bank);
                    Mesh.Vertex(P, Normal, Across, FVector2D(U * Point.HalfWidthCm * 0.01, Distance * 0.01),
                        FVector2D::ZeroVector, FLinearColor(1.0, FMath::Abs(U), 0.0, 1.0));
                    if (Row < Channel.Num() - 1 && Col < Columns)
                    {
                        const int32 A = Start + Row * (Columns + 1) + Col;
                        Mesh.Quad(A, A + 1, A + Columns + 2, A + Columns + 1);
                    }
                }
            }
        }
        return Mesh;
    }

    FWaterMesh MakeSpray(const FSorrosalWaterDrop& Drop, int32 Seed)
    {
        FWaterMesh Mesh;
        FRandomStream Random(Seed);
        const FVector Outward = Horizontal(Drop.Impact - Drop.Lip).GetSafeNormal(SMALL_NUMBER, -FVector::ForwardVector);
        constexpr int32 ImpactCards = 51;
        for (int32 Index = 0; Index < ImpactCards + 34; ++Index)
        {
            const bool bImpact = Index < ImpactCards;
            const FVector Heading = Outward.RotateAngleAxis(Random.FRandRange(-78.0f, 78.0f), FVector::UpVector);
            const FVector Across = FVector::CrossProduct(FVector::UpVector, Heading);
            const double Fraction = Random.FRandRange(0.44f, 0.95f);
            const FVector Centroid = bImpact ? Drop.Impact + Heading * (Drop.MistRadiusCm * Random.FRandRange(0.06f, 0.62f))
                + FVector::UpVector * Random.FRandRange(35.0f, 120.0f)
                : Drop.CenterAt(Fraction) + Heading * (Drop.HalfWidthAt(Fraction) * Random.FRandRange(0.62f, 1.30f));
            const double Size = Drop.MistRadiusCm * Random.FRandRange(0.10f, bImpact ? 0.46f : 0.23f);
            const double Speed = Random.FRandRange(0.72f, 1.32f);
            const double DriftDistance = Drop.MistRadiusCm * (bImpact ? 0.62 : 0.22);
            const FVector2D Drift(Heading.X * DriftDistance, Heading.Y * DriftDistance);
            const FLinearColor Color(Random.FRand(), (Speed - 0.72) / 0.60, Random.FRand(), bImpact ? 1.0 : 0.0);
            const int32 A = Mesh.Positions.Num();
            for (const FVector2D UV : {FVector2D(0, 0), FVector2D(1, 0), FVector2D(1, 1), FVector2D(0, 1)})
            {
                const FVector P = Centroid + Size * ((UV.X * 2.0 - 1.0) * Across
                    + (1.0 - UV.Y * 2.0) * FVector::UpVector * (bImpact ? 1.0 : 2.5));
                Mesh.Vertex(P, Heading, Across, UV, Drift, Color);
            }
            Mesh.Quad(A, A + 1, A + 2, A + 3);
        }
        return Mesh;
    }

    void AttachPlume(AActor& Owner, FName Name, const FSorrosalWaterDrop& Drop)
    {
        const FVector Outward = Horizontal(Drop.Impact - Drop.Lip).GetSafeNormal(SMALL_NUMBER, -FVector::ForwardVector);
        auto* Plume = NewObject<ULocalFogVolumeComponent>(&Owner, Name);
        Plume->SetupAttachment(Owner.GetRootComponent());
        Plume->SetRelativeLocation(Drop.Impact + Outward * (Drop.MistRadiusCm * 0.60)
            + FVector::UpVector * (Drop.MistRadiusCm * 0.43));
        Plume->SetRelativeScale3D(FVector(Drop.MistRadiusCm / ULocalFogVolumeComponent::GetBaseVolumeSize()));
        Plume->SetRadialFogExtinction(0.38f);
        Plume->SetHeightFogExtinction(0.07f);
        Plume->SetHeightFogFalloff(1780.0f);
        Plume->SetFogPhaseG(0.30f);
        Plume->SetFogAlbedo(FLinearColor(0.84, 0.89, 0.91));
        Owner.AddInstanceComponent(Plume);
        Plume->RegisterComponent();
    }
}

double FSorrosalWaterDrop::FlightSeconds() const
{
    return (FMath::Sqrt(InitialFallSpeedCm * InitialFallSpeedCm + 2.0 * GravityCm * (Lip.Z - Impact.Z))
        - InitialFallSpeedCm) / GravityCm;
}

FVector FSorrosalWaterDrop::CenterAt(double Fraction) const
{
    const double Seconds = Fraction * FlightSeconds();
    const double Fall = Seconds * (InitialFallSpeedCm + GravityCm * 0.5 * Seconds);
    return Lip + Horizontal(Impact - Lip) * Fraction - FVector::UpVector * Fall;
}

double FSorrosalWaterDrop::HalfWidthAt(double Fraction) const
{
    const double HeightFraction = (Lip.Z - CenterAt(Fraction).Z) / (Lip.Z - Impact.Z);
    const double Width = FMath::Lerp(LipHalfWidthCm, ImpactHalfWidthCm, FMath::SmoothStep(0.62, 1.0, HeightFraction));
    return Width * (1.0 - 0.22 * FMath::Sin(UE_PI * HeightFraction));
}

FSorrosalWaterLayout FerrataSorrosalWater::MakeLayout()
{
    FSorrosalWaterLayout Layout;
    // The two pool footprints come from the Broto orthophoto. Short rock chutes
    // precede the free jets and carry the upper stream beneath the gorge bridge.
    Layout.Upper = {FVector(4680, 5090, 1280), FVector(3770, 6174, -1320), 95.0, 164.0, 330.0};
    Layout.Lower = {FVector(2260, 6760, -2580), FVector(980, 7140, -5400), 108.0, 192.0, 410.0};
    Layout.ShelfPool = {FVector(3624, 6404, -1320), FVector2D(505, 400), 133.0};
    Layout.BasePool = {FVector(1016, 7512, -5400), FVector2D(1050, 530), 87.0};
    Layout.Channels = {
        {{FVector(6150, 3980, 2310), 94.0}, {FVector(5770, 4110, 2220), 115.0},
         {FVector(5515, 4318, 2120), 112.0}, {FVector(5160, 4570, 1980), 115.0},
         {FVector(4920, 4770, 1680), 120.0}, {Layout.Upper.Lip, Layout.Upper.LipHalfWidthCm}},
        {{FVector(3610, 6240, -1324), 124.0}, {FVector(3390, 6210, -1600), 127.0},
         {FVector(3180, 6270, -1880), 108.0}, {FVector(2740, 6480, -2220), 120.0},
         {Layout.Lower.Lip, Layout.Lower.LipHalfWidthCm}},
        {{FVector(715, 7660, -5404), 124.0}, {FVector(445, 7660, -5420), 132.0},
         {FVector(160, 7750, -5480), 141.0}, {FVector(-330, 7840, -5502), 148.0},
         {FVector(-690, 7910, -5530), 155.0}}
    };
    auto& TunnelFilm = Layout.Channels.AddDefaulted_GetRef();
    constexpr int32 TunnelSegments = 38;
    for (int32 I = 0; I <= TunnelSegments; ++I)
    {
        const double Along = FMath::Lerp(0.965, 0.015, static_cast<double>(I) / TunnelSegments);
        const auto Point = vf::sorrosal::TunnelSection(Along, -10.5, -1.4);
        TunnelFilm.Add({FVector(Point.x, Point.y, Point.z), 20.5});
    }
    return Layout;
}

bool FerrataSorrosalWater::Build(AActor& Owner, const FSorrosalWaterLayout& Layout,
    TFunctionRef<double(double, double)> SampleGroundZ, TArray<TObjectPtr<UMaterialInstanceDynamic>>& WetMaterials)
{
    if (!Owner.GetRootComponent() || !IsValidDrop(Layout.Upper) || !IsValidDrop(Layout.Lower)
        || !IsValidPool(Layout.ShelfPool) || !IsValidPool(Layout.BasePool))
        return false;
    auto* Fall = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Sorrosal/Materials/M_SorrosalFall.M_SorrosalFall"));
    auto* Pool = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Sorrosal/Materials/M_SorrosalWaterSurface.M_SorrosalWaterSurface"));
    auto* Spray = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Sorrosal/Materials/M_SorrosalSpray.M_SorrosalSpray"));
    auto* Flysch = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Sorrosal/Materials/M_SorrosalFlysch.M_SorrosalFlysch"));
    if (!Fall || !Pool || !Spray || !Flysch)
    {
        UE_LOG(LogTemp, Error, TEXT("Sorrosal water materials are missing. Run project.py prepare."));
        return false;
    }

    auto* FallMaterial = UMaterialInstanceDynamic::Create(Fall, &Owner);
    auto* PoolMaterial = UMaterialInstanceDynamic::Create(Pool, &Owner);
    auto* SprayMaterial = UMaterialInstanceDynamic::Create(Spray, &Owner);
    auto* RimMaterial = UMaterialInstanceDynamic::Create(Flysch, &Owner);
    for (UMaterialInstanceDynamic* Material : {FallMaterial, PoolMaterial, SprayMaterial, RimMaterial}) WetMaterials.Add(Material);

    const auto Upper = MakeSheet(Layout.Upper);
    const auto Lower = MakeSheet(Layout.Lower);
    Upper.Attach(Owner, TEXT("SorrosalUpperFall"), *FallMaterial, 1.23f);
    Lower.Attach(Owner, TEXT("SorrosalLowerFall"), *FallMaterial, 1.23f);
    MakePoolRim(Layout.ShelfPool, Layout.Channels, SampleGroundZ).Attach(Owner, TEXT("SorrosalShelfPoolRim"), *RimMaterial, 1.0f, true);
    MakePoolRim(Layout.BasePool, Layout.Channels, SampleGroundZ).Attach(Owner, TEXT("SorrosalBasePoolRim"), *RimMaterial, 1.0f, true);
    MakePool(Layout.ShelfPool, Layout.Upper.Impact).Attach(Owner, TEXT("SorrosalShelfPool"), *PoolMaterial);
    MakePool(Layout.BasePool, Layout.Lower.Impact).Attach(Owner, TEXT("SorrosalBasePool"), *PoolMaterial);
    const auto Channel = MakeChannels(Layout.Channels);
    if (!Channel.Triangles.IsEmpty()) Channel.Attach(Owner, TEXT("SorrosalRunoff"), *PoolMaterial);
    MakeSpray(Layout.Upper, 26501).Attach(Owner, TEXT("SorrosalUpperSpray"), *SprayMaterial, 2.0f);
    MakeSpray(Layout.Lower, 26502).Attach(Owner, TEXT("SorrosalLowerSpray"), *SprayMaterial, 2.0f);
    AttachPlume(Owner, TEXT("SorrosalShelfMist"), Layout.Upper);
    AttachPlume(Owner, TEXT("SorrosalBaseMist"), Layout.Lower);
    UE_LOG(LogTemp, Display, TEXT("Sorrosal: two modeled waterfall drops %.1f m and %.1f m, %d animated sheet triangles, two plunge pools"),
        (Layout.Upper.Lip.Z - Layout.Upper.Impact.Z) * 0.01,
        (Layout.Lower.Lip.Z - Layout.Lower.Impact.Z) * 0.01, (Upper.Triangles.Num() + Lower.Triangles.Num()) / 3);
    return true;
}
