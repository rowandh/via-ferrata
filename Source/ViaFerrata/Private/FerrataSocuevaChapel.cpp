#include "FerrataSocuevaChapel.h"

#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "GameFramework/Actor.h"
#include "Materials/MaterialInterface.h"
#include "ProceduralMeshComponent.h"

namespace SocuevaChapelMesh
{
    // The shelter is fitted below the MDT05 cliff rim at the survey's chapel elevation.
    // The porch and enclosure follow figures 1, 9–15 and 26 of San Juan de Socueva.
    const FVector Origin(2907, -5368, -1263.3);
    const FVector Outward(0.891006524, 0.453990500, 0);
    const FVector Across(-Outward.Y, Outward.X, 0);
    const FVector Up = FVector::UpVector;

    constexpr double PorchLeft = -276, PorchRight = 265;
    constexpr double PorchFront = 167, RoofFront = 204, RoofBack = -193;
    constexpr double GateCenter = 133, GateHalfWidth = 48;
    constexpr int32 ApronColumns = 62, ApronRows = 49;
    constexpr double ApronWest = -1840, ApronEast = 1880, ApronBack = -490, ApronFront = 2360;
    // M_SocuevaChapelDetails uses the vertex alpha as a surface selector.
    constexpr float GroundMask = 0.20f, MasonryMask = 0.40f, TimberMask = 0.60f, ClayMask = 0.80f;

    FVector Position(double U, double V, double H)
    {
        return Origin + Across * U + Outward * V + Up * H;
    }

    double GroundHeight(double U, double V)
    {
        return -13 - 0.049 * FMath::Max(0.0, V - 130.0) - 0.000125 * FMath::Square(FMath::Max(0.0, V - 690.0))
            - 0.000033 * U * U + 12.0 * FMath::PerlinNoise2D(FVector2D(U / 250.0, V / 200.0));
    }

    double PathU(double V)
    {
        const double T = FMath::Clamp((V - 575.0) / 1450.0, 0.0, 1.0);
        return GateCenter + 450.0 * T - 210.0 * FMath::Sin(T * UE_DOUBLE_PI);
    }

    FLinearColor Shade(const FLinearColor& Color, double Factor)
    {
        return {static_cast<float>(Color.R * Factor), static_cast<float>(Color.G * Factor),
            static_cast<float>(Color.B * Factor), Color.A};
    }

    struct FMesh
    {
        TArray<FVector> Vertices;
        TArray<int32> Triangles;
        TArray<FLinearColor> Colors;
        TArray<FVector2D> UV;

        int32 Add(const FVector& P, const FLinearColor& Color)
        {
            Colors.Add(Color);
            UV.Emplace(P.X / 125.0, (P.Y + P.Z * 0.71) / 125.0);
            return Vertices.Add(P);
        }

        void Triangle(int32 A, int32 B, int32 C, const FVector& Facing)
        {
            if (FVector::DotProduct(FVector::CrossProduct(Vertices[C] - Vertices[A], Vertices[B] - Vertices[A]), Facing) < 0)
                Swap(B, C);
            Triangles.Append({A, B, C});
        }

        void Quad(int32 A, int32 B, int32 C, int32 D, const FVector& Facing)
        {
            Triangle(A, B, C, Facing);
            Triangle(A, C, D, Facing);
        }

        void Face(const FVector& A, const FVector& B, const FVector& C, const FVector& D,
            const FVector& Facing, const FLinearColor& Color)
        {
            const int32 Start = Add(A, Color);
            Add(B, Color);
            Add(C, Color);
            Add(D, Color);
            Quad(Start, Start + 1, Start + 2, Start + 3, Facing);
        }

        void Install(UProceduralMeshComponent& Component, bool bCollision) const
        {
            TArray<FVector> Normals;
            Normals.Init(FVector::ZeroVector, Vertices.Num());
            for (int32 I = 0; I < Triangles.Num(); I += 3)
            {
                const int32 A = Triangles[I], B = Triangles[I + 1], C = Triangles[I + 2];
                const FVector N = FVector::CrossProduct(Vertices[C] - Vertices[A], Vertices[B] - Vertices[A]).GetSafeNormal();
                Normals[A] += N;
                Normals[B] += N;
                Normals[C] += N;
            }
            for (FVector& N : Normals) N.Normalize();
            Component.CreateMeshSection_LinearColor(0, Vertices, Triangles, Normals, UV, Colors, {}, bCollision);
        }
    };

    void GrainFace(FMesh& Mesh, const FVector& A, const FVector& B, const FVector& C, const FVector& D,
        const FVector& Normal, const FVector& Lengthwise, const FVector& Crosswise, const FLinearColor& Color)
    {
        const int32 First = Mesh.Vertices.Num();
        Mesh.Face(A, B, C, D, Normal, Color);
        for (int32 I = First; I < First + 4; ++I)
        {
            const FVector Offset = Mesh.Vertices[I] - A;
            Mesh.UV[I] = {FVector::DotProduct(Offset, Lengthwise), FVector::DotProduct(Offset, Crosswise)};
        }
    }

    void Timber(FMesh& Mesh, const FVector& A, const FVector& B, const FVector& Crossgrain,
        double HalfWidth, double HalfDepth, const FLinearColor& Color)
    {
        const FVector Forward = (B - A).GetSafeNormal();
        const FVector AcrossBeam = FVector::VectorPlaneProject(Crossgrain, Forward).GetSafeNormal();
        const FVector Down = FVector::CrossProduct(Forward, AcrossBeam);
        const FVector W = AcrossBeam * HalfWidth, D = Down * HalfDepth;
        const FVector Corner[] = {W + D, -W + D, -W - D, W - D};
        for (int32 I = 0; I < 4; ++I)
        {
            const FVector& P = Corner[I];
            const FVector& Q = Corner[(I + 1) % 4];
            GrainFace(Mesh, A + P, A + Q, B + Q, B + P, P + Q, Forward, (Q - P).GetSafeNormal(),
                Shade(Color, 0.83 + 0.10 * I));
        }
        GrainFace(Mesh, A + Corner[0], A + Corner[1], A + Corner[2], A + Corner[3], -Forward,
            AcrossBeam, Down, Shade(Color, 0.77));
        GrainFace(Mesh, B + Corner[0], B + Corner[1], B + Corner[2], B + Corner[3], Forward,
            AcrossBeam, Down, Shade(Color, 1.09));
    }

    // Each fieldstone is a tapered irregular polygon with a raised face and recessed joints.
    void Stone(FMesh& Mesh, FRandomStream& Random, const FVector& Center, const FVector& Horizontal,
        const FVector& Face, const FVector& Vertical, double HalfWidth, double HalfHeight, double Depth,
        const FLinearColor& Color)
    {
        constexpr int32 Sides = 8;
        const FVector2D Profile[Sides] = {{-0.75,-1}, {0.63,-1}, {1,-0.61}, {1,0.57},
            {0.71,1}, {-0.69,1}, {-1,0.46}, {-1,-0.56}};
        const int32 Base = Mesh.Vertices.Num();
        const FLinearColor Edge = Shade(Color, 0.74);
        const double Twist = Random.FRandRange(-0.24, 0.24);
        const FVector Grain = Horizontal * FMath::Cos(Twist) + Vertical * FMath::Sin(Twist);
        const FVector AcrossGrain = Vertical * FMath::Cos(Twist) - Horizontal * FMath::Sin(Twist);
        const double Fracture = Random.FRandRange(-0.085, 0.085);
        for (int32 I = 0; I < Sides; ++I)
        {
            const double Shape = Random.FRandRange(0.73, 1.16);
            const FVector Offset = Grain * (Profile[I].X * HalfWidth * Shape)
                + AcrossGrain * (Profile[I].Y * HalfHeight * Random.FRandRange(0.66, 1.17));
            Mesh.Add(Center + Offset - Face * (Depth * 0.63), Edge);
            const double Relief = Depth * (Random.FRandRange(0.05, 0.23) + Profile[I].X * Fracture);
            Mesh.Add(Center + Offset * 0.95 + Face * Relief, Shade(Color, Random.FRandRange(0.73, 1.05)));
        }
        const int32 FaceBase = Mesh.Vertices.Num();
        for (int32 I = 0; I < Sides; ++I)
        {
            const int32 Rim = Base + 2 * I + 1;
            const FVector P = Mesh.Vertices[Rim];
            const FLinearColor Tint = Mesh.Colors[Rim];
            Mesh.Add(P, Tint);
        }
        const FVector Crown = Center + Grain * (HalfWidth * Random.FRandRange(-0.29, 0.29))
            + AcrossGrain * (HalfHeight * Random.FRandRange(-0.21, 0.21));
        const int32 Apex = Mesh.Add(Crown + Face * (Depth * Random.FRandRange(0.23, 0.39)),
            Shade(Color, Random.FRandRange(0.91, 1.12)));
        for (int32 I = 0; I < Sides; ++I)
        {
            const int32 A = Base + 2 * I, B = Base + 2 * ((I + 1) % Sides);
            const FVector EdgeNormal = FVector::VectorPlaneProject(Mesh.Vertices[A] + Mesh.Vertices[B] - 2.0 * Center, Face);
            Mesh.Quad(A, B, B + 1, A + 1, EdgeNormal);
            Mesh.Triangle(FaceBase + I, FaceBase + ((I + 1) % Sides), Apex, Face);
        }
    }

    const FLinearColor Mortar(0.154f, 0.134f, 0.100f, MasonryMask);
    const FLinearColor Fieldstone(0.353f, 0.327f, 0.280f, MasonryMask);
    const FLinearColor WarmStone(0.383f, 0.305f, 0.217f, MasonryMask);
    const FLinearColor Clay(0.438f, 0.174f, 0.083f, ClayMask);
    const FLinearColor PaleClay(0.482f, 0.30f, 0.188f, ClayMask);
    const FLinearColor Oak(0.202f, 0.151f, 0.110f, TimberMask);

    void Wall(FMesh& Mesh, FRandomStream& Random, double Length, double Height, double Thickness,
        TFunctionRef<FVector(double)> At, double Unevenness = 0)
    {
        const auto WallHeight = [&](double T)
        {
            return Height + Unevenness * (0.60 * FMath::Sin(T * 6.3 + 0.4) + 0.40 * FMath::Sin(T * 13.1));
        };
        const auto Horizontal = [&](double T)
        {
            FVector Delta = At(FMath::Min(1.0, T + 0.008)) - At(FMath::Max(0.0, T - 0.008));
            Delta.Z = 0;
            return Delta.GetSafeNormal();
        };
        const int32 CoreSections = FMath::Max(1, FMath::CeilToInt32(Length / 108.0));
        for (int32 Section = 0; Section < CoreSections; ++Section)
        {
            const double Left = static_cast<double>(Section) / CoreSections, Right = static_cast<double>(Section + 1) / CoreSections;
            const FVector Front = FVector::CrossProduct(Horizontal((Left + Right) * 0.5), Up);
            for (const double Side : {-1.0, 1.0})
            {
                const FVector A = At(Left) + Front * (Thickness * 0.20 * Side);
                const FVector B = At(Right) + Front * (Thickness * 0.20 * Side);
                Mesh.Face(A, B, B + Up * (WallHeight(Right) - 11), A + Up * (WallHeight(Left) - 11),
                    Front * Side, Mortar);
            }
        }
        const int32 Courses = FMath::Max(2, FMath::RoundToInt(Height / 22.0));
        for (int32 Course = 0; Course < Courses; ++Course)
        {
            double Travel = 0;
            while (Travel < Length - 1.0)
            {
                const double Candidate = Random.FRandRange(15.0f, 66.0f) * (Course == 0 ? 1.19 : 1.0);
                const double Width = FMath::Min(Length - Travel, Candidate);
                if (Width < 5.0) break;
                const double T = (Travel + Width * 0.5) / Length;
                const double Rise = WallHeight(T) / Courses;
                const double Step = Rise * (Course + 0.46) + Random.FRandRange(-5, 5);
                const FVector Center = At(T) + Up * Step;
                const FVector Run = Horizontal(T), Front = FVector::CrossProduct(Run, Up);
                const FLinearColor Color = Shade(FMath::Lerp(Fieldstone, WarmStone, Random.FRand()),
                    Random.FRandRange(0.72, 1.10));
                const double Tall = Random.FRandRange(0.49, 0.75);
                for (const double Side : {-1.0, 1.0})
                    Stone(Mesh, Random, Center + Front * (Side * Thickness * 0.24), Run, Front * Side, Up,
                        Width * 0.56, Rise * Tall, Thickness * 0.59, Color);
                Travel += Width;
            }
        }
    }

    void Wall(FMesh& Mesh, FRandomStream& Random, const FVector& A, const FVector& B, double Height, double Thickness)
    {
        Wall(Mesh, Random, FVector::Dist2D(A, B), Height, Thickness, [&](double T) { return FMath::Lerp(A, B, T); });
    }

    double CliffDepth(double U, double H)
    {
        // The hollow behind the lean-to rises steeply to a broken outward lip.
        const double Shelter = 1.0 - FMath::SmoothStep(650.0, 1480.0, FMath::Abs(U - 135));
        const double Lip = FMath::SmoothStep(275.0, 815.0 + U * 0.08, H)
            * (1.0 - FMath::SmoothStep(1300.0, 2800.0, H));
        const double Rifts = 94.0 * FMath::PerlinNoise2D(FVector2D((U + 0.19 * H) / 370, H / 640))
            + 27.0 * FMath::PerlinNoise2D(FVector2D((U - 0.15 * H) / 84, H / 112));
        const double Layers = FMath::Sin((H - U * 0.17) * 0.024) * 15;
        return -194.0 - 0.115 * H - 166.0 * Shelter * (1.0 - FMath::SmoothStep(280.0, 560.0, H))
            + 690.0 * Lip * Shelter + Rifts + Layers + 94.0 * FMath::Sin(U / 550);
    }

    void BuildShelter(FMesh& Rock)
    {
        constexpr int32 Wide = 68, High = 70;
        for (int32 Row = 0; Row <= High; ++Row)
        {
            const double T = static_cast<double>(Row) / High;
            const double NominalH = FMath::Lerp(-265.0, 3480.0, T);
            for (int32 Column = 0; Column <= Wide; ++Column)
            {
                const double NominalU = FMath::Lerp(-1680.0, 1750.0, static_cast<double>(Column) / Wide);
                const FVector2D Coord(Column * 0.67, Row * 0.89);
                const double U = NominalU + 17 * FMath::PerlinNoise2D(Coord);
                const double H = NominalH + 19 * FMath::PerlinNoise2D(Coord + FVector2D(4.71, -13.92));
                const double V = CliffDepth(U, H);
                const float Ribbon = static_cast<float>(FMath::PerlinNoise2D(FVector2D((U + H * 0.17) / 178.0, H / 1700.0)));
                const float Stain = FMath::Clamp(0.38f + 0.57f * Ribbon, 0.04f, 0.85f);
                const float Dark = static_cast<float>(0.88 + 0.13 * FMath::PerlinNoise2D(Coord / 2.2));
                Rock.Add(Position(U, V, H), FLinearColor(Stain, Dark, 0.07f, 1));
                if (Row > 0 && Column > 0)
                {
                    const int32 I = Row * (Wide + 1) + Column;
                    Rock.Quad(I - Wide - 2, I - Wide - 1, I, I - 1, Outward);
                }
            }
        }
    }

    void BuildApron(FMesh& Ground, FRandomStream& Random)
    {
        constexpr int32 Wide = ApronColumns, Deep = ApronRows;
        const FLinearColor Loam(0.145f, 0.102f, 0.067f, GroundMask), Turf(0.119f, 0.157f, 0.062f, GroundMask);
        for (int32 Row = 0; Row <= Deep; ++Row)
        {
            const double V = FMath::Lerp(ApronBack, ApronFront, static_cast<double>(Row) / Deep);
            for (int32 Col = 0; Col <= Wide; ++Col)
            {
                const double U = FMath::Lerp(ApronWest, ApronEast, static_cast<double>(Col) / Wide);
                const double Irregular = FMath::PerlinNoise2D(FVector2D(U / 156, V / 153));
                const double Track = FMath::SmoothStep(39.0, 115.0, FMath::Abs(U - PathU(V)) + 35 * Irregular);
                const double Grass = Track * FMath::SmoothStep(90.0, 535.0, V);
                const double EdgeBurial = 98.0 * FMath::SmoothStep(1400.0, 1880.0, FMath::Abs(U))
                    + 140.0 * FMath::SmoothStep(2040.0, 2360.0, V);
                const FLinearColor Color = FMath::Lerp(Loam, Turf, Grass);
                Ground.Add(Position(U, V, GroundHeight(U, V) - EdgeBurial), Shade(Color, 1.0 + Irregular * 0.47));
                if (Row > 0 && Col > 0)
                {
                    const int32 I = Row * (Wide + 1) + Col;
                    Ground.Quad(I - Wide - 2, I - Wide - 1, I, I - 1, Up);
                }
            }
        }

        for (int32 I = 0; I < 136; ++I)
        {
            const double V = Random.FRandRange(300, 2070);
            const double U = PathU(V) + Random.FRandRange(-101, 101);
            Stone(Ground, Random, Position(U, V, GroundHeight(U, V) + Random.FRandRange(-6, 1)),
                Across, Up, Outward, Random.FRandRange(7, 24), Random.FRandRange(7, 21), Random.FRandRange(5, 16),
                Shade(Fieldstone, Random.FRandRange(0.58, 1.0)));
        }
        for (int32 I = 0; I < 58; ++I)
        {
            const double Angle = Random.FRandRange(-3.14, 3.14);
            const double U = Random.FRandRange(-1350, 1300);
            const double V = Random.FRandRange(325, 1770);
            if (FMath::Abs(U - PathU(V)) < 110) continue;
            const FVector StoneAxis = Across * FMath::Cos(Angle) + Outward * FMath::Sin(Angle);
            const double Size = Random.FRandRange(15, 79);
            Stone(Ground, Random, Position(U, V, GroundHeight(U, V) - 9), StoneAxis, Up,
                FVector::CrossProduct(Up, StoneAxis), Size, Size * 0.69, Size * 0.62, Shade(Fieldstone, Random.FRandRange(0.65, 1.0)));
        }
    }

    double ApronZ(const FMesh& Apron, double U, double V)
    {
        const double X = FMath::Clamp((U - ApronWest) / (ApronEast - ApronWest), 0.0, 1.0) * ApronColumns;
        const double Y = FMath::Clamp((V - ApronBack) / (ApronFront - ApronBack), 0.0, 1.0) * ApronRows;
        const int32 Column = FMath::Min(FMath::FloorToInt32(X), ApronColumns - 1);
        const int32 Row = FMath::Min(FMath::FloorToInt32(Y), ApronRows - 1);
        const double S = X - Column, T = Y - Row;
        const int32 A = Row * (ApronColumns + 1) + Column;
        const int32 B = A + (S >= T ? 1 : ApronColumns + 1), C = A + ApronColumns + 2;
        return Apron.Vertices[A].Z * (1 - FMath::Max(S, T)) + Apron.Vertices[B].Z * FMath::Abs(S - T)
            + Apron.Vertices[C].Z * FMath::Min(S, T);
    }

    void BuildScrub(FMesh& Leaves, const FMesh& Ground, FRandomStream& Random)
    {
        const FLinearColor FirGreen(0.056f, 0.118f, 0.029f), LeafGreen(0.153f, 0.246f, 0.061f);
        for (int32 Clump = 0; Clump < 36; ++Clump)
        {
            const double V = Random.FRandRange(660, 1950);
            const double Side = Clump % 2 == 0 ? -1 : 1;
            const double U = PathU(V) + Side * Random.FRandRange(105, 790);
            const double Growth = Random.FRandRange(35, 104);
            const double Turn = Random.FRandRange(0, UE_DOUBLE_TWO_PI);
            const FVector Root = Position(U, V, ApronZ(Ground, U, V) - Origin.Z - 2.3);
            for (int32 Frond = 0; Frond < 5; ++Frond)
            {
                const double Angle = Turn + Frond * 1.2566 + Random.FRandRange(-0.17, 0.18);
                const FVector Out = Across * FMath::Cos(Angle) + Outward * FMath::Sin(Angle);
                const FVector Sideways = FVector::CrossProduct(Up, Out);
                const double Reach = Growth * Random.FRandRange(0.48, 0.92);
                const double Rise = Growth * Random.FRandRange(0.51, 0.92);
                const auto Stem = [&](double T) { return Root + Out * (Reach * T) + Up * (Rise * T * (2.10 - 1.34 * T)); };
                const FLinearColor Color = FMath::Lerp(FirGreen, LeafGreen, Random.FRandRange(0.16f, 0.84f));
                for (int32 Node = 0; Node <= 7; ++Node)
                {
                    const double T = Node / 8.0;
                    const FVector Join = Stem(T);
                    const FVector Next = Stem(T + 0.125);
                    Leaves.Face(Join - Sideways * 0.65, Join + Sideways * 0.65,
                        Next + Sideways * 0.52, Next - Sideways * 0.52, Up, Shade(Color, 0.72));
                    if (Node == 0) continue;
                    const double Blade = Growth * (0.29 - 0.22 * T) * Random.FRandRange(0.81, 1.15);
                    for (const double Direction : {-1.0, 1.0})
                    {
                        const FVector Tip = Join + Out * (Blade * 0.46) + Sideways * (Blade * Direction) - Up * (Blade * 0.22);
                        const FVector Mid = FMath::Lerp(Join, Tip, 0.39) + Up * 1.2;
                        const FVector Spread = Out * (Blade * 0.17);
                        Leaves.Face(Join, Mid - Spread, Tip, Mid + Spread, Up, Shade(Color, Random.FRandRange(0.72, 1.14)));
                    }
                }
            }
        }
    }

    void InstallGrass(AActor& Owner, USceneComponent& Parent, const FMesh& Ground, FRandomStream& Random)
    {
        const FVector2D Patches[] = {{-35, 770}, {418, 866}, {-258, 960}, {575, 1055}, {-310, 1170},
            {498, 1280}, {171, 1400}, {-328, 1510}, {722, 1575}, {292, 1780}, {972, 1820}, {196, 1940}};
        const TCHAR* Assets[] = {TEXT("/Game/Scans/Grass/SM_GrassMedium01_A.SM_GrassMedium01_A"),
            TEXT("/Game/Scans/Grass/SM_GrassMedium01_B.SM_GrassMedium01_B"),
            TEXT("/Game/Scans/Grass/SM_GrassMedium01_C.SM_GrassMedium01_C")};
        const TCHAR* Names[] = {TEXT("SocuevaChapelGrassA"), TEXT("SocuevaChapelGrassB"), TEXT("SocuevaChapelGrassC")};
        constexpr int32 Variants = UE_ARRAY_COUNT(Assets);
        for (int32 Variant = 0; Variant < Variants; ++Variant)
        {
            auto* Mesh = LoadObject<UStaticMesh>(nullptr, Assets[Variant]);
            if (!Mesh) continue;
            auto* Grass = NewObject<UHierarchicalInstancedStaticMeshComponent>(&Owner,
                FName(Names[Variant]));
            Grass->SetupAttachment(&Parent);
            Grass->SetStaticMesh(Mesh);
            Grass->SetCollisionEnabled(ECollisionEnabled::NoCollision);
            Grass->SetCanEverAffectNavigation(false);
            Grass->SetCastShadow(true);
            Grass->SetCullDistances(4400, 7000);
            Owner.AddInstanceComponent(Grass);
            Grass->RegisterComponent();
            const auto Bounds = Mesh->GetBounds();
            const double RootZ = Bounds.Origin.Z - Bounds.BoxExtent.Z;
            TArray<FTransform> Tufts;
            for (const FVector2D& Patch : Patches)
            {
                for (int32 I = 0; I < 14; ++I)
                {
                    const double U = Patch.X + Random.FRandRange(-118.0f, 118.0f);
                    const double V = Patch.Y + Random.FRandRange(-130.0f, 130.0f);
                    if (FMath::Abs(U - PathU(V)) < 72) continue;
                    const double Scale = Random.FRandRange(0.80f, 1.48f);
                    const double Floor = ApronZ(Ground, U, V) - Origin.Z;
                    const FRotator Rotation(0, Random.FRandRange(0.0f, 360.0f), 0);
                    Tufts.Emplace(Rotation, Position(U, V, Floor - RootZ * Scale - 1.0), FVector(Scale));
                }
            }
            Grass->AddInstances(Tufts, false, false, false);
        }
    }

    double RoofHeight(double V)
    {
        return 211.0 + (RoofFront - V) * 0.276;
    }

    void BuildTile(FMesh& Roof, double U, double Start, double Length, double Lift, double Radius,
        bool bCover, const FLinearColor& Color)
    {
        constexpr int32 Segments = 7;
        FVector Edge[Segments + 1];
        const int32 Base = Roof.Vertices.Num();
        for (int32 Side = 0; Side <= Segments; ++Side)
        {
            const double Angle = FMath::Lerp(-1.24, 1.24, static_cast<double>(Side) / Segments);
            const double AcrossTile = U + Radius * FMath::Sin(Angle);
            const double Roll = FMath::Cos(Angle) * (bCover ? 7.8 : -5.2);
            const double End = Start - Length;
            Edge[Side] = Position(AcrossTile, Start, RoofHeight(Start) + Lift + Roll);
            Roof.Add(Edge[Side], Shade(Color, 0.80 + 0.22 * FMath::Cos(Angle)));
            Roof.Add(Position(U + (AcrossTile - U) * 0.79, End, RoofHeight(End) + Lift + Roll * 0.76), Color);
            if (Side > 0)
            {
                const int32 B = Base + Side * 2;
                Roof.Quad(B - 2, B, B + 1, B - 1, Up);
            }
        }
        for (int32 Side = 0; Side < Segments; ++Side)
            Roof.Face(Edge[Side], Edge[Side + 1], Edge[Side + 1] - Up * 1.7, Edge[Side] - Up * 1.7,
                Outward, Shade(Color, 0.70));
    }

    void BuildPorch(FMesh& Structure, FRandomStream& Random)
    {
        const double DoorLeft = -65, DoorRight = 29;
        Wall(Structure, Random, Position(PorchLeft, PorchFront, -9), Position(DoorLeft, PorchFront, -9), 93, 36);
        Wall(Structure, Random, Position(DoorRight, PorchFront, -9), Position(PorchRight, PorchFront, -9), 86, 39);
        Wall(Structure, Random, Position(PorchRight, PorchFront, -17), Position(PorchRight - 28, -210, 3), 184, 54);
        Wall(Structure, Random, Position(PorchLeft - 4, -192, 0), Position(PorchLeft + 26, PorchFront - 59, -4), 135, 46);

        // Low enclosed porch, with its timber screen and continuous single-slope eave.
        Timber(Structure, Position(PorchLeft - 11, PorchFront, 197), Position(PorchRight + 13, PorchFront, 197), Up, 8.0, 7.4, Oak);
        Timber(Structure, Position(PorchLeft - 8, RoofBack, RoofHeight(RoofBack) - 12),
            Position(PorchRight + 3, RoofBack, RoofHeight(RoofBack) - 12), Up, 10, 10, Oak);
        for (int32 I = 0; I < 12; ++I)
        {
            const double U = FMath::Lerp(PorchLeft - 5, PorchRight + 7, I / 11.0);
            Timber(Structure, Position(U, RoofBack, RoofHeight(RoofBack) - 11),
                Position(U, RoofFront - 9, RoofHeight(RoofFront - 9) - 12), Across, 5.2, 5.6,
                Shade(Oak, Random.FRandRange(0.67, 1.13)));
        }
        for (const double U : {PorchLeft + 9, DoorLeft, DoorRight, PorchRight - 8})
            Timber(Structure, Position(U, PorchFront + 4, -3), Position(U - 1.5, PorchFront, 195), Across, 6.0, 5.2, Shade(Oak, 0.74));
        for (double From : {PorchLeft + 7, DoorRight})
        {
            const double End = From < DoorLeft ? DoorLeft : PorchRight - 8;
            Timber(Structure, Position(From, PorchFront + 3, 91), Position(End, PorchFront + 3, 91), Up, 4.0, 4.4, Oak);
            for (double U = From + 17; U < End - 7; U += 16)
                Timber(Structure, Position(U, PorchFront + 2, 92), Position(U + Random.FRandRange(-3, 3), PorchFront - 2, 191),
                    Across, 1.75, 2.3, Shade(Oak, Random.FRandRange(0.61, 0.98)));
        }
        Timber(Structure, Position(DoorLeft - 10, PorchFront + 9, 7), Position(DoorRight + 11, PorchFront + 9, 7), Up, 3.7, 8.5, Oak);
        for (int32 Board = 0; Board < 6; ++Board)
        {
            const double U = FMath::Lerp(DoorLeft + 9, DoorRight - 8, Board / 5.0);
            Timber(Structure, Position(U, PorchFront - 26, 8), Position(U, PorchFront - 26, 172), Across, 7.6, 2.7,
                Shade(Oak, Random.FRandRange(0.32, 0.56)));
        }
        GrainFace(Structure, Position(PorchLeft - 14, RoofFront - 2, RoofHeight(RoofFront) - 8),
            Position(PorchRight + 17, RoofFront - 2, RoofHeight(RoofFront) - 8),
            Position(PorchRight + 17, RoofBack, RoofHeight(RoofBack) - 8),
            Position(PorchLeft - 14, RoofBack, RoofHeight(RoofBack) - 8), -Up, Outward, Across, Shade(Oak, 0.76));
        for (int32 Course = 9; Course >= 0; --Course)
        {
            for (int32 Column = 0; Column < 29; ++Column)
            {
                const double U = PorchLeft - 9 + Column * 19.8;
                const double V = RoofFront - Course * 40.1 + Random.FRandRange(-4.5, 5.0);
                const FLinearColor Tile = FMath::Lerp(Clay, PaleClay, Random.FRandRange(0.02, 0.86));
                BuildTile(Structure, U, V, Random.FRandRange(44, 52), Random.FRandRange(-1.7, 2.7), 13.0,
                    false, Shade(Tile, Random.FRandRange(0.58, 0.84)));
                BuildTile(Structure, U + 9.6 + Random.FRandRange(-1.7, 2.1), V + 1.6, Random.FRandRange(45, 54),
                    Random.FRandRange(2.2, 6.3), Random.FRandRange(10.3, 12.0), true, Shade(Tile, Random.FRandRange(0.74, 1.22)));
            }
        }
    }

    double FenceV(double U)
    {
        return 614.0 - 0.00034 * FMath::Square(U - GateCenter) + 18.0 * FMath::Sin(U / 300.0);
    }

    void BuildCourt(FMesh& Structure, FRandomStream& Random)
    {
        const auto Fence = [](double U)
        {
            const double V = FenceV(U);
            return Position(U, V, GroundHeight(U, V) - 14);
        };
        for (const auto& Limits : {FVector2D(-945, GateCenter - GateHalfWidth), FVector2D(GateCenter + GateHalfWidth, 965)})
        {
            Wall(Structure, Random, Limits.Y - Limits.X, 101, 52, [&](double T)
            {
                return Fence(FMath::Lerp(Limits.X, Limits.Y, T));
            }, 23);
        }
        const FVector Left = Fence(GateCenter - GateHalfWidth);
        const FVector Right = Fence(GateCenter + GateHalfWidth);
        Wall(Structure, Random, Left - Across * 30, Left, 150, 55);
        Wall(Structure, Random, Right, Right + Across * 30, 151, 56);
        const FVector Mid = (Left + Right) * 0.5 + Up * 151;
        Stone(Structure, Random, Mid, Across, Outward, Up, 83, 12.8, 60, Shade(Fieldstone, 0.95));
        Stone(Structure, Random, Mid - Outward * 22, Across, -Outward, Up, 76, 12.6, 44, Shade(Fieldstone, 0.83));
    }

    void Install(AActor& Owner, USceneComponent& Parent, const TCHAR* Name,
        UMaterialInterface& Material, const FMesh& Mesh, bool bCollision)
    {
        auto* Component = NewObject<UProceduralMeshComponent>(&Owner, FName(Name));
        Component->SetupAttachment(&Parent);
        Component->SetCanEverAffectNavigation(false);
        Component->SetCollisionEnabled(bCollision ? ECollisionEnabled::QueryOnly : ECollisionEnabled::NoCollision);
        if (bCollision) Component->SetCollisionResponseToAllChannels(ECR_Block);
        Component->bUseComplexAsSimpleCollision = bCollision;
        Component->bUseAsyncCooking = bCollision;
        Component->SetMaterial(0, &Material);
        Owner.AddInstanceComponent(Component);
        Component->RegisterComponent();
        Mesh.Install(*Component, bCollision);
    }
}

double FerrataSocuevaChapel::ConformTerrainHeight(double EastCm, double SouthCm, double TerrainZ)
{
    namespace Geometry = SocuevaChapelMesh;
    const FVector Local(EastCm - Geometry::Origin.X, SouthCm - Geometry::Origin.Y, 0);
    const double U = FVector::DotProduct(Local, Geometry::Across), V = FVector::DotProduct(Local, Geometry::Outward);
    if (FMath::Abs(U) >= 1950 || V <= -510 || V >= 2450) return TerrainZ;
    const double Mask = (1.0 - FMath::SmoothStep(1400.0, 1950.0, FMath::Abs(U)))
        * FMath::SmoothStep(-510.0, -360.0, V) * (1.0 - FMath::SmoothStep(1990.0, 2450.0, V));
    const double Cut = FMath::Min(TerrainZ, Geometry::Origin.Z + Geometry::GroundHeight(U, V) - 76);
    return FMath::Lerp(TerrainZ, Cut, Mask);
}

bool FerrataSocuevaChapel::Build(AActor& Owner, USceneComponent& Parent, UMaterialInterface& PaleLimestone)
{
    namespace Geometry = SocuevaChapelMesh;
    auto* Detail = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Socueva/Materials/M_SocuevaChapelDetails.M_SocuevaChapelDetails"));
    auto* Vegetation = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Materials/M_Vegetation.M_Vegetation"));
    if (!Detail || !Vegetation) return false;
    FRandomStream Random(238195);
    Geometry::FMesh Rock, Ground, Building, Scrub;
    Geometry::BuildShelter(Rock);
    Geometry::BuildApron(Ground, Random);
    Geometry::BuildPorch(Building, Random);
    Geometry::BuildCourt(Building, Random);
    Geometry::BuildScrub(Scrub, Ground, Random);
    Geometry::Install(Owner, Parent, TEXT("SocuevaChapelShelter"), PaleLimestone, Rock, true);
    Geometry::Install(Owner, Parent, TEXT("SocuevaChapelApron"), *Detail, Ground, true);
    Geometry::Install(Owner, Parent, TEXT("SocuevaChapelPorch"), *Detail, Building, true);
    Geometry::Install(Owner, Parent, TEXT("SocuevaChapelScrub"), *Vegetation, Scrub, false);
    Geometry::InstallGrass(Owner, Parent, Ground, Random);
    return true;
}

FVector FerrataSocuevaChapel::LookoutPosition()
{
    return SocuevaChapelMesh::Position(515, 1550, SocuevaChapelMesh::GroundHeight(515, 1550) + 175);
}

FVector FerrataSocuevaChapel::LookoutTarget()
{
    return SocuevaChapelMesh::Position(6, 155, 247);
}
