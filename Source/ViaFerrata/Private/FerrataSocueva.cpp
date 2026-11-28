#include "FerrataSocueva.h"

#include "FerrataCoordinates.h"
#include "FerrataSocuevaLayout.h"
#include "ProceduralMeshComponent.h"

namespace SocuevaMesh
{
    namespace Site = vf::socueva;

    struct FRock
    {
        TArray<FVector> Positions;
        TArray<int32> Triangles;
        TArray<FVector2D> UV;
        TArray<FLinearColor> Colors;

        int32 Vertex(const FVector& P, double U, double Dampness = 0.06)
        {
            const double Bedding = Site::FractureCourse(U, P.Z);
            const double Patina = Site::RockNoise((U + 0.18 * P.Z) / 266.0, P.Z / 417.0);
            const double Oxide = Site::RockNoise((U - 0.29 * P.Z) / 89.0, P.Z / 584.0);
            const double Cracks = FMath::Pow(FMath::Max(0.0, FMath::Sin(Bedding / 19.6)), 13.0);
            const double Warmth = Site::Ease(0.33 + Patina * 0.47 + Oxide * 0.3);
            const double Relief = 0.91 + 0.09 * Site::RockNoise(U / 65.0, P.Z / 82.0) - 0.16 * Cracks;
            UV.Emplace(U / 157.0, Bedding / 192.0);
            Colors.Emplace(Warmth, Relief, Dampness, 1.0);
            return Positions.Add(P);
        }

        void Quad(int32 A, int32 B, int32 C, int32 D, const FVector& Out)
        {
            const FVector N = FVector::CrossProduct(Positions[C] - Positions[A], Positions[B] - Positions[A]);
            if (FVector::DotProduct(N, Out) < 0) Swap(B, D);
            Triangles.Append({A, B, C, A, C, D});
        }

        void Finish(UProceduralMeshComponent& Mesh) const
        {
            TArray<FVector> Normals;
            Normals.Init(FVector::ZeroVector, Positions.Num());
            for (int32 I = 0; I < Triangles.Num(); I += 3)
            {
                const int32 A = Triangles[I], B = Triangles[I + 1], C = Triangles[I + 2];
                const FVector N = FVector::CrossProduct(Positions[C] - Positions[A], Positions[B] - Positions[A]);
                Normals[A] += N;
                Normals[B] += N;
                Normals[C] += N;
            }
            TArray<FProcMeshTangent> Tangents;
            Tangents.Reserve(Positions.Num());
            for (FVector& N : Normals)
            {
                N = N.GetSafeNormal();
                FVector Tangent, Other;
                N.FindBestAxisVectors(Tangent, Other);
                Tangents.Emplace(Tangent, false);
            }
            Mesh.SetCollisionEnabled(ECollisionEnabled::QueryOnly);
            Mesh.SetCollisionResponseToAllChannels(ECR_Block);
            Mesh.CreateMeshSection_LinearColor(0, Positions, Triangles, Normals, UV, Colors, Tangents, true);
        }
    };

    void BuildWall(FRock& Rock, int32 Index)
    {
        const Site::Wall& Wall = Site::Walls()[Index];
        const Site::FaceGrid& Face = Site::Faces()[Index];
        const FVector Up = FVector::UpVector;
        const FVector In = ToUnrealVector(Face.into), Across = ToUnrealVector(Face.right);
        const int32 TopRow = Face.rows - 1, LastColumn = Face.columns - 1;
        const int32 Front = Rock.Positions.Num();
        const auto From = [&](int32 Row, int32 Column) { return Front + Row * Face.columns + Column; };
        for (int32 Row = 0; Row <= TopRow; ++Row)
        {
            for (int32 Column = 0; Column <= LastColumn; ++Column)
            {
                const FVector Point = ToUnrealVector(Face.Point(Row, Column));
                const double U = Face.U(Row, Column);
                const double Drainage = Site::RockNoise((U - Point.Z * 0.11) / 205.0, Point.Z / 395.0);
                Rock.Vertex(Point, U, 0.035 + 0.21 * Site::Ease(0.46 + 0.48 * Drainage));
                if (Row > 0 && Column > 0)
                    Rock.Quad(From(Row - 1, Column - 1), From(Row - 1, Column), From(Row, Column),
                        From(Row, Column - 1), -In);
            }
        }

        // The sides, rear, and rim form a limestone spur visible from the next shelf.
        constexpr int32 Layers = 14;
        const auto SkinPoint = [&](int32 Row, int32 Column, double T)
        {
            const FVector Edge = Rock.Positions[From(Row, Column)];
            const double U = Face.U(Row, Column);
            const double AcrossFraction = 2.0 * Column / LastColumn - 1.0;
            const double Bulk = Site::RockNoise(U / 545.0 + 0.61 * T, Edge.Z / 910.0);
            const double Fracture = Site::RockNoise(U / 189.0 + 4.29 * T, Edge.Z / 238.0);
            const double Bed = FMath::Sin(Site::FractureCourse(U, Edge.Z) / 31.0 + 1.91 * T);
            const double Base = 1.0 - Site::Ease((Edge.Z - Face.firstZ) / 793.0);
            const double Crown = 1.0 - Site::Ease((Face.Z(TopRow) - Edge.Z) / 505.0);
            const double Depth = T * (Wall.thickness * (0.95 + 0.32 * Bulk) + 67 * Fracture + 130 * Base);
            const double Splay = T * AcrossFraction * (166 + 108 * Bulk + 41 * Fracture + 124 * Base);
            const double Settle = T * (29 * Fracture + 18 * Bed - 157 * Crown - 137 * Base);
            return Edge + In * Depth + Across * Splay + Up * Settle;
        };

        const int32 Back = Rock.Positions.Num();
        const auto Behind = [&](int32 Row, int32 Column) { return Back + Row * Face.columns + Column; };
        for (int32 Row = 0; Row <= TopRow; ++Row)
        {
            for (int32 Column = 0; Column <= LastColumn; ++Column)
            {
                Rock.Vertex(SkinPoint(Row, Column, 1.0), Face.U(Row, Column), 0.14);
                if (Row > 0 && Column > 0)
                    Rock.Quad(Behind(Row - 1, Column - 1), Behind(Row - 1, Column), Behind(Row, Column),
                        Behind(Row, Column - 1), In);
            }
        }

        for (const int32 Side : {-1, 1})
        {
            const int32 Column = Side == -1 ? 0 : LastColumn;
            const int32 StripStart = Rock.Positions.Num();
            const auto Strip = [&](int32 Row, int32 Layer)
            {
                if (Layer == 0) return From(Row, Column);
                if (Layer == Layers) return Behind(Row, Column);
                return StripStart + Row * (Layers - 1) + Layer - 1;
            };
            for (int32 Row = 0; Row <= TopRow; ++Row)
            {
                for (int32 Layer = 1; Layer < Layers; ++Layer)
                    Rock.Vertex(SkinPoint(Row, Column, static_cast<double>(Layer) / Layers), Face.U(Row, Column), 0.1);
                if (Row == 0) continue;
                for (int32 Layer = 1; Layer <= Layers; ++Layer)
                    Rock.Quad(Strip(Row - 1, Layer - 1), Strip(Row - 1, Layer), Strip(Row, Layer),
                        Strip(Row, Layer - 1), Across * Side);
            }
        }

        for (const int32 Row : {0, TopRow})
        {
            int32 LastStrip = 0;
            const FVector Out = Row == 0 ? -Up : Up;
            for (int32 Layer = 1; Layer <= Layers; ++Layer)
            {
                const int32 Strip = Rock.Positions.Num();
                for (int32 Column = 0; Column <= LastColumn; ++Column)
                {
                    const int32 I = Layer == Layers ? Behind(Row, Column) :
                        Rock.Vertex(SkinPoint(Row, Column, static_cast<double>(Layer) / Layers), Face.U(Row, Column));
                    if (Column == 0) continue;
                    const int32 A = Layer == 1 ? From(Row, Column - 1) : LastStrip + Column - 1;
                    const int32 B = Layer == 1 ? From(Row, Column) : LastStrip + Column;
                    Rock.Quad(A, B, I, I - 1, Out);
                }
                LastStrip = Strip;
            }
        }
    }

    void BuildTreads(FRock& Rock)
    {
        const auto& Rows = Site::RouteLayout().rows;
        for (int32 First = 0; First < static_cast<int32>(Rows.size());)
        {
            if (!Rows[First].rockFloor)
            {
                ++First;
                continue;
            }
            int32 Last = First;
            while (Last + 1 < static_cast<int32>(Rows.size()) && Rows[Last + 1].trail == Rows[First].trail) ++Last;

            constexpr int32 Half = 6;
            constexpr int32 Columns = Half * 2 + 1;
            const int32 Base = Rock.Positions.Num();
            const int32 Segments = (Last - First) * 3;
            for (int32 I = 0; I <= Segments; ++I)
            {
                const int32 Row = FMath::Min(First + I / 3, Last - 1);
                const double T = (I - (Row - First) * 3) / 3.0;
                const FVector Center = FMath::Lerp(ToUnrealVector(Site::FootPoint(Row)),
                    ToUnrealVector(Site::FootPoint(Row + 1)), T);
                const FVector Forward = FMath::Lerp(ToUnrealVector(Site::Forward(Row)),
                    ToUnrealVector(Site::Forward(Row + 1)), T).GetSafeNormal2D();
                const FVector Across(-Forward.Y, Forward.X, 0);
                for (int32 Column = -Half; Column <= Half; ++Column)
                {
                    const double Fraction = static_cast<double>(Column) / Half;
                    const double Rim = FMath::Abs(Fraction);
                    const double Along = Center.X * 0.48 + Center.Y * 0.52;
                    const double Grain = Site::RockNoise(Along / 47.0, Center.Z / 125.0 + Column * 0.67);
                    const double Width = Rows[Row].halfWidth + Rim * (24 * Grain + 15 * FMath::Sin(I / 5.7));
                    const double Height = 11 * Grain * Rim * Rim + 5 * Fraction * Rim;
                    const int32 V = Rock.Vertex(Center + Across * (Width * Fraction) + FVector(0, 0, Height),
                        Along + Width * Fraction, 0.09);
                    if (I > 0 && Column > -Half)
                        Rock.Quad(V - Columns - 1, V - Columns, V, V - 1, FVector::UpVector);
                }
            }

            TArray<int32> Rim;
            for (int32 C = 0; C < Columns; ++C) Rim.Add(Base + C);
            for (int32 I = 1; I <= Segments; ++I) Rim.Add(Base + I * Columns + Columns - 1);
            for (int32 C = Columns - 2; C >= 0; --C) Rim.Add(Base + Segments * Columns + C);
            for (int32 I = Segments - 1; I > 0; --I) Rim.Add(Base + I * Columns);
            const TArray<int32> Surface = Rim;
            constexpr int32 Layers = 16;
            const double Drop = First == 0 ? 208.0 : Rows[First].trail == 1 ? 1080.0 : 780.0;
            TArray<int32> Foot;
            Foot.Reserve(Rim.Num());
            for (int32 Layer = 1; Layer <= Layers; ++Layer)
            {
                const double Depth = Drop * FMath::Square(static_cast<double>(Layer) / Layers);
                Foot.Reset();
                for (int32 I = 0; I < Rim.Num(); ++I)
                {
                    const int32 V = Surface[I], Segment = (V - Base) / Columns;
                    const int32 Center = Base + Segment * Columns + Half;
                    const FVector Edge = Rock.Positions[V];
                    FVector Out = (Edge - Rock.Positions[Center]).GetSafeNormal2D();
                    if (Segment == 0 || Segment == Segments)
                    {
                        const int32 Inside = Center + (Segment == 0 ? Columns : -Columns);
                        Out = (Out + (Rock.Positions[Center] - Rock.Positions[Inside]).GetSafeNormal2D()).GetSafeNormal2D();
                    }
                    const double U = Edge.X * 0.48 + Edge.Y * 0.52;
                    const double Break = Site::RockNoise(U / 94.0, Depth / 62.0);
                    const double Stone = Site::Ease(Depth / 108.0);
                    const FVector P = Edge + Out * (0.23 * Depth + Stone * (33 * Break))
                        - FVector::UpVector * (Depth + Stone * 12 * Break);
                    Foot.Add(Rock.Vertex(P, U, 0.08 + 0.12 * Site::Ease(Depth / 264.0)));
                }
                for (int32 I = 0; I < Rim.Num(); ++I)
                {
                    const int32 Next = (I + 1) % Rim.Num();
                    const FVector Out = (Rock.Positions[Foot[I]] - Rock.Positions[Rim[I]]).GetSafeNormal2D();
                    Rock.Quad(Rim[I], Rim[Next], Foot[Next], Foot[I], Out);
                }
                Swap(Rim, Foot);
            }
            First = Last + 1;
        }
    }

    void BuildToeBlend(FRock& Rock)
    {
        struct FBlock
        {
            FVector Base;
            double Width, Depth, Height, Yaw;
        };
        // Footprint heights from the close terrain grid around the approach apron.
        const FBlock Scree[] = {
            {{466, 497, -863}, 68, 76, 122, .63},
            {{555, 511, -929}, 113, 87, 152, .88},
            {{324, 442, -775}, 84, 102, 137, .20},
            {{304, 503, -780}, 122, 103, 118, 1.19},
            {{190, 420, -677}, 135, 115, 191, 2.64},
            {{463, 126, -761}, 103, 63, 115, .76},
            {{373, 93, -694}, 119, 96, 151, 1.54},
            {{598, 314, -909}, 68, 63, 112, .39},
            {{630, 226, -888}, 84, 112, 143, 2.19}
        };
        constexpr int32 Corners = 12;
        constexpr double Levels[] = {0., .20, .51, .76, .96};
        constexpr double Rims[] = {.77, 1., .94, .83, .56};
        for (const FBlock& B : Scree)
        {
            const FVector X(FMath::Cos(B.Yaw), FMath::Sin(B.Yaw), 0);
            const FVector Y(-X.Y, X.X, 0);
            const int32 Base = Rock.Positions.Num();
            for (int32 Level = 0; Level < UE_ARRAY_COUNT(Levels); ++Level)
            {
                for (int32 Side = 0; Side < Corners; ++Side)
                {
                    const double Angle = Side * (UE_DOUBLE_PI * 2.0 / Corners);
                    const double Rough = Site::RockNoise(B.Base.X / 87.0 + 0.64 * Side, B.Base.Y / 77.0 + 0.39 * Level);
                    const double Rim = Rims[Level] * (1.0 + 0.15 * Rough);
                    const double Across = B.Width * Rim * FMath::Cos(Angle) + Levels[Level] * 15 * Rough;
                    const double Back = B.Depth * Rim * FMath::Sin(Angle) - 17 * Levels[Level];
                    const double Height = B.Height * Levels[Level] + 0.18 * Across + Rough * 12;
                    const FVector P = B.Base + X * Across + Y * Back + FVector(0, 0, Height);
                    Rock.Vertex(P, Across, 0.09);
                }
                if (Level == 0) continue;
                for (int32 Side = 0; Side < Corners; ++Side)
                {
                    const int32 Next = (Side + 1) % Corners;
                    const int32 A = Base + (Level - 1) * Corners + Side;
                    const int32 BIndex = Base + (Level - 1) * Corners + Next;
                    const FVector Out = Rock.Positions[A] - B.Base;
                    Rock.Quad(A, BIndex, BIndex + Corners, A + Corners, Out.GetSafeNormal2D());
                }
            }
            const int32 Rim = Rock.Positions.Num() - Corners;
            const int32 Cap = Rock.Vertex(B.Base + FVector(0, 0, B.Height), 0.);
            for (int32 Side = 0; Side < Corners; ++Side)
            {
                const int32 A = Rim + Side, Next = Rim + (Side + 1) % Corners;
                const FVector Normal = FVector::CrossProduct(Rock.Positions[Next] - Rock.Positions[Cap],
                    Rock.Positions[A] - Rock.Positions[Cap]);
                if (FVector::DotProduct(Normal, FVector::UpVector) > 0) Rock.Triangles.Append({Cap, A, Next});
                else Rock.Triangles.Append({Cap, Next, A});
            }
        }
    }

    void BuildForkShelf(FRock& Rock)
    {
        const Site::FaceGrid& Face = Site::Faces()[Site::FirstWall];
        const vf::Vec3 Foot = Site::FootPoint(Site::ForkRow());
        const double U = Site::DotXY(Foot, Face.right);
        const int32 Start = Rock.Positions.Num();
        constexpr int32 Segments = 24;
        for (int32 Segment = 0; Segment <= Segments; ++Segment)
        {
            const double T = static_cast<double>(Segment) / Segments;
            const double Along = U - 22 - 460 * T;
            const double Grain = Site::RockNoise(Along / 82.0, Foot.z / 116.0);
            const double Height = Foot.z - 13 + 86 * T + 16 * Grain;
            const double Breadth = 67 + 27 * Grain + 36 * FMath::Sin(UE_DOUBLE_PI * T);
            const double Drop = 104 + 27 * Grain + 41 * FMath::Sin(UE_DOUBLE_PI * T);
            const FVector Lip = ToUnrealVector(Site::SurfaceAt(Site::FirstWall, Along, Height, Breadth));
            const FVector Inner = ToUnrealVector(Site::SurfaceAt(Site::FirstWall, Along, Height - 5, -21));
            const FVector Bevel = ToUnrealVector(Site::SurfaceAt(Site::FirstWall, Along, Height - .34 * Drop, Breadth * .72));
            const FVector Heel = ToUnrealVector(Site::SurfaceAt(Site::FirstWall, Along, Height - Drop, -22));
            for (const FVector& P : {Lip, Inner, Bevel, Heel}) Rock.Vertex(P, Along, 0.12);
            if (Segment == 0) continue;
            const int32 I = Start + Segment * 4;
            Rock.Quad(I - 4, I - 3, I + 1, I, FVector::UpVector);
            Rock.Quad(I - 4, I, I + 2, I - 2, -ToUnrealVector(Face.into));
            Rock.Quad(I - 2, I + 2, I + 3, I - 1, -FVector::UpVector);
        }
        const int32 Last = Start + Segments * 4;
        Rock.Quad(Start, Start + 2, Start + 3, Start + 1, ToUnrealVector(Face.right));
        Rock.Quad(Last, Last + 2, Last + 3, Last + 1, -ToUnrealVector(Face.right));
    }

    void BuildRestShelves(FRock& Rock)
    {
        for (const Site::Placement& P : Site::RouteLayout().rows)
        {
            if (!P.restShelf || P.wall < 0) continue;
            const auto Shelf = Site::FootShelf(P);
            const FVector In = ToUnrealVector(P.forward);
            const FVector Across = ToUnrealVector(Site::Faces()[P.wall].right);
            const int32 Base = Rock.Positions.Num();
            for (const auto& Rib : Shelf)
                for (const vf::Vec3& V : Rib)
                    Rock.Vertex(ToUnrealVector(V), Site::DotXY(V, Site::Faces()[P.wall].right), 0.093);
            for (int32 I = Base; I < Base + 8; I += 4)
            {
                Rock.Quad(I, I + 1, I + 5, I + 4, FVector::UpVector);
                Rock.Quad(I, I + 4, I + 6, I + 2, -In);
                Rock.Quad(I + 2, I + 6, I + 7, I + 3, -FVector::UpVector);
            }
            Rock.Quad(Base, Base + 2, Base + 3, Base + 1, -Across);
            Rock.Quad(Base + 8, Base + 10, Base + 11, Base + 9, Across);
        }
    }
}

FFerrataFittedCourse FerrataSocueva::MakeCourse()
{
    const auto& Layout = vf::socueva::RouteLayout();
    const int32 Count = static_cast<int32>(Layout.rows.size());
    FFerrataFittedCourse Course;
    Course.Profile = vf::socueva::MakeProfile();
    Course.RockContacts.SetNum(Count);
    Course.Stances.Reserve(Count);
    for (int32 Row = 0; Row < Count; ++Row)
    {
        const auto& P = Layout.rows[Row];
        Course.Stances.Add(ToUnrealVector(P.stance));
        if (P.kind == vf::HoldKind::Rock)
        {
            for (int32 Hand = 0; Hand < 2; ++Hand) Course.RockContacts[Row][Hand] = ToUnrealVector(P.hands[Hand]);
        }
        else
        {
            const auto& Staple = P.staple;
            Course.Hardware.Staples.Add(Row,
                {ToUnrealVector(Staple.grip), Staple.yaw, Staple.width, Staple.leftDepth, Staple.rightDepth});
        }
    }
    for (const auto& Anchor : Layout.anchors)
        Course.Hardware.Anchors.Add(Anchor.row, {ToUnrealVector(Anchor.cable), ToUnrealVector(Anchor.mount)});
    return Course;
}

FTransform FerrataSocueva::SectionToGeography()
{
    return FTransform::Identity;
}

bool FerrataSocueva::SampleFace(const FVector& Position, const FVector& Forward, double& Distance)
{
    return vf::socueva::SampleFace({Position.X, Position.Y, Position.Z}, {Forward.X, Forward.Y, Forward.Z}, Distance);
}

void FerrataSocueva::BuildRock(UProceduralMeshComponent& Mesh)
{
    SocuevaMesh::FRock Rock;
    for (int32 Index = 0; Index < static_cast<int32>(vf::socueva::Faces().size()); ++Index)
        SocuevaMesh::BuildWall(Rock, Index);
    SocuevaMesh::BuildTreads(Rock);
    SocuevaMesh::BuildToeBlend(Rock);
    SocuevaMesh::BuildForkShelf(Rock);
    SocuevaMesh::BuildRestShelves(Rock);
    Rock.Finish(Mesh);
}
