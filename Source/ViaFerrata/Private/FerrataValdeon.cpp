#include "FerrataValdeon.h"

#include "FerrataCoordinates.h"
#include "FerrataValdeonLayout.h"
#include "ProceduralMeshComponent.h"

namespace ValdeonMesh
{
    namespace Site = vf::valdeon;

    FLinearColor LimestoneColor(const FVector& PointOnRock, double U, double Damp)
    {
        const double Beds = Site::BeddingPhase(U, PointOnRock.Z);
        const double Exposed = Site::LimestoneNoise(U / 237, PointOnRock.Z / 291);
        const double Seams = FMath::Pow(FMath::Max(0.0, -FMath::Sin(Beds)), 10.0);
        const double Rust = Site::Smooth(0.15 + 0.68 * Exposed + 0.12 * FMath::Sin(Beds * 0.49));
        const double Weathering = Site::LimestoneNoise((PointOnRock.X - PointOnRock.Y) / 129, PointOnRock.Z / 103);
        return FLinearColor(Rust, 0.93 + 0.05 * Weathering - 0.19 * Seams, Damp, 1.0);
    }

    struct FRockMesh
    {
        TArray<FVector> Positions;
        TArray<int32> Triangles;
        TArray<FVector2D> UV;
        TArray<FLinearColor> Colors;

        int32 Vertex(const FVector& Position, double U, double Damp = 0)
        {
            UV.Emplace(U / 160, Position.Z / 170);
            Colors.Add(LimestoneColor(Position, U, Damp));
            return Positions.Add(Position);
        }

        void Quad(int32 A, int32 B, int32 C, int32 D, const FVector& Facing)
        {
            const FVector Normal = FVector::CrossProduct(Positions[C] - Positions[A], Positions[B] - Positions[A]);
            if (FVector::DotProduct(Normal, Facing) < 0.0) Swap(B, D);
            Triangles.Append({A, B, C, A, C, D});
        }

        void Finish(UProceduralMeshComponent& Mesh, int32 Section = 0, bool bCollision = true) const
        {
            TArray<FVector> Normals;
            Normals.Init(FVector::ZeroVector, Positions.Num());
            for (int32 I = 0; I < Triangles.Num(); I += 3)
            {
                const int32 A = Triangles[I], B = Triangles[I + 1], C = Triangles[I + 2];
                const FVector Normal = FVector::CrossProduct(Positions[C] - Positions[A], Positions[B] - Positions[A]);
                Normals[A] += Normal;
                Normals[B] += Normal;
                Normals[C] += Normal;
            }
            TArray<FProcMeshTangent> Tangents;
            Tangents.Reserve(Positions.Num());
            for (FVector& Normal : Normals)
            {
                Normal = Normal.GetSafeNormal();
                FVector Tangent, Other;
                Normal.FindBestAxisVectors(Tangent, Other);
                Tangents.Emplace(Tangent, false);
            }

            Mesh.SetCollisionEnabled(ECollisionEnabled::QueryOnly);
            Mesh.SetCollisionResponseToAllChannels(ECR_Block);
            Mesh.CreateMeshSection_LinearColor(Section, Positions, Triangles, Normals, UV, Colors, Tangents, bCollision);
        }
    };

    void BuildLongWallReturn(FRockMesh& Rock)
    {
        const auto& Face = Site::Faces()[Site::LongWall];
        const FVector Facing = ToUnrealVector(Face.intoRock);
        const double FirstHeight = Face.Position(Face.rows - 1, 0).z - 850.0;
        for (int32 Row = 0; Row < Face.rows; ++Row)
        {
            if (Face.Position(Row, 0).z < FirstHeight) continue;
            for (int32 Col = 0; Col < Face.cols; ++Col)
            {
                const int32 I = Rock.Vertex(ToUnrealVector(Face.Position(Row, Col)), Face.U(Row, Col));
                if (I >= Face.cols && Col > 0)
                    Rock.Quad(I - Face.cols - 1, I - Face.cols, I, I - 1, Facing);
            }
        }
    }

    void BuildWall(FRockMesh& Rock, int32 Index)
    {
        const auto& Face = Site::Faces()[Index];
        const FVector Inward = ToUnrealVector(Face.intoRock);
        const FVector Right = ToUnrealVector(Face.right);
        const int32 Start = Rock.Positions.Num();
        for (int32 Row = 0; Row < Face.rows; ++Row)
        {
            for (int32 Col = 0; Col < Face.cols; ++Col)
            {
                const FVector Position = ToUnrealVector(Face.Position(Row, Col));
                const double U = Face.U(Row, Col);
                const double Groove = Site::LimestoneNoise(U / 156, Position.Z / 235);
                const double Damp = (Index == Site::LowerWall || Index == Site::BridgeWall)
                    ? 0.05 + Site::Smooth(Groove) * 0.25 : 0.025 + Site::Smooth(Groove) * 0.13;
                const int32 V = Rock.Vertex(Position, U, Damp);
                if (Row > 0 && Col > 0)
                    Rock.Quad(V - Face.cols - 1, V - Face.cols, V, V - 1, -Inward);
            }
        }

        if (Index == Site::LowerWall)
        {
            // The exposed base behind the far timber portal runs down into the Cares bank.
            constexpr double Layers[] = {22, 53, 97, 151, 210, 281, 368, 469, 587, 724, 885, 1060};
            int32 Previous = Start;
            for (const double Drop : Layers)
            {
                const int32 Layer = Rock.Positions.Num();
                const double Shape = Site::Smooth(Drop / 105.0);
                for (int32 Col = 0; Col < Face.cols; ++Col)
                {
                    const FVector Edge = Rock.Positions[Start + Col];
                    const double U = Face.U(0, Col);
                    const double Break = Site::LimestoneNoise(U / 210, Drop / 128);
                    const double Seam = Site::BeddingPhase(U, Edge.Z - Drop);
                    const double Setback = 0.13 * Drop + Shape * (27 * Break + 11 * FMath::Sin(Seam));
                    const FVector Position = Edge + Inward * Setback + Right * (Shape * 16 * Break)
                        - FVector::UpVector * (Drop + Shape * 14 * Break);
                    Rock.Vertex(Position, U, 0.14 + 0.18 * Site::Smooth(Drop / 570));
                    if (Col > 0) Rock.Quad(Previous + Col - 1, Previous + Col,
                        Layer + Col, Layer + Col - 1, -Inward);
                }
                Previous = Layer;
            }
        }

        // The exposed panel sides turn back into the spur instead of ending in a sheet.
        for (int32 Side : {-1, 1})
        {
            const int32 Col = Side == -1 ? 0 : Face.cols - 1;
            const auto Rim = [&](int32 Row) { return Start + Row * Face.cols + Col; };
            constexpr int32 Strips = 13;
            for (int32 Row = 0; Row < Face.rows; ++Row)
            {
                const FVector Begin = Rock.Positions[Rim(Row)];
                const double U = Face.U(Row, Col);
                for (int32 Strip = 1; Strip <= Strips; ++Strip)
                {
                    const double Ease = static_cast<double>(Strip) / Strips;
                    const double Fracture = Site::LimestoneNoise(U / 193 + Strip * 0.37, Begin.Z / 177);
                    const double Depth = 495 * Ease + 25 * Ease * Fracture;
                    const double Spread = (76 * Ease + 20 * Ease * Fracture) * Side;
                    const FVector Position = Begin + Inward * Depth + Right * Spread
                        + FVector::UpVector * (28 * Ease * Fracture);
                    const int32 I = Rock.Vertex(Position, U + Spread, 0.09 + 0.12 * Site::Smooth(Fracture));
                    if (Row == 0) continue;
                    const int32 A = Strip == 1 ? Rim(Row - 1) : I - Strips - 1;
                    const int32 D = Strip == 1 ? Rim(Row) : I - 1;
                    Rock.Quad(A, I - Strips, I, D, Right * Side);
                }
            }
        }

        // A narrow broken crown softens the skyline edge of the unweathered face.
        const int32 Upper = Start + (Face.rows - 1) * Face.cols;
        const int32 Cap = Rock.Positions.Num();
        for (int32 Col = 0; Col < Face.cols; ++Col)
        {
            const FVector Edge = Rock.Positions[Upper + Col];
            const double U = Face.U(Face.rows - 1, Col);
            const double Variation = Site::LimestoneNoise(U / 127, Edge.Z / 193);
            Rock.Vertex(Edge + Inward * (49 + 14 * Variation) - FVector::UpVector * (27 + 15 * Variation), U);
            if (Col > 0)
                Rock.Quad(Upper + Col - 1, Upper + Col, Cap + Col, Cap + Col - 1, FVector::UpVector);
        }
    }

    void BuildLedges(FRockMesh& Rock)
    {
        const auto& Rows = Site::RouteLayout().rows;
        for (int32 First = 0; First < static_cast<int32>(Rows.size());)
        {
            const int32 Ledge = Rows[First].ledge;
            if (Ledge < 0)
            {
                ++First;
                continue;
            }
            int32 Last = First;
            while (Last + 1 < static_cast<int32>(Rows.size()) && Rows[Last + 1].ledge == Ledge) ++Last;

            constexpr int32 Half = 6;
            constexpr int32 RowSize = Half * 2 + 1;
            const int32 Top = Rock.Positions.Num();
            const int32 Segments = (Last - First) * 3;
            for (int32 Segment = 0; Segment <= Segments; ++Segment)
            {
                const int32 Row = FMath::Min(First + Segment / 3, Last - 1);
                const double T = static_cast<double>(Segment - (Row - First) * 3) / 3.0;
                const FVector Center = FMath::Lerp(ToUnrealVector(Site::WalkingFloor(Row)), ToUnrealVector(Site::WalkingFloor(Row + 1)), T);
                const FVector Forward = FMath::Lerp(ToUnrealVector(Site::Forward(Row)), ToUnrealVector(Site::Forward(Row + 1)), T).GetSafeNormal2D();
                const FVector Across(-Forward.Y, Forward.X, 0);
                for (int32 Column = -Half; Column <= Half; ++Column)
                {
                    const double Fraction = static_cast<double>(Column) / Half;
                    const double Grain = Site::LimestoneNoise((Center.X + 0.28 * Center.Y) / 95, Center.Z / 103 + Column * 0.49);
                    const double Rim = FMath::Abs(Fraction);
                    const double Width = Rows[Row].floorWidth + Rim * (26 * Grain + 15 * FMath::Sin(Segment / 6.0));
                    const double Raise = FMath::Square(Rim) * (14 * Grain + 9 * Fraction);
                    const FVector Position = Center + Across * (Width * Fraction) + FVector::UpVector * Raise;
                    const double U = Center.X * 0.56 + Center.Y * 0.44 + Width * Fraction;
                    const int32 I = Rock.Vertex(Position, U, 0.13 * Site::Smooth(Grain));
                    if (Segment > 0 && Column > -Half)
                        Rock.Quad(I - RowSize - 1, I - RowSize, I, I - 1, FVector::UpVector);
                }
            }

            TArray<int32> Rim;
            for (int32 Column = 0; Column < RowSize; ++Column) Rim.Add(Top + Column);
            for (int32 Segment = 1; Segment <= Segments; ++Segment) Rim.Add(Top + Segment * RowSize + RowSize - 1);
            for (int32 Column = RowSize - 2; Column >= 0; --Column) Rim.Add(Top + Segments * RowSize + Column);
            for (int32 Segment = Segments - 1; Segment > 0; --Segment) Rim.Add(Top + Segment * RowSize);

            const TArray<int32> SurfaceRim = Rim;
            TArray<int32> Layers;
            Layers.Reserve(Rim.Num());
            const double Height = Ledge == 4 || Ledge == 6 ? 1950 : Ledge == 3 || Ledge == 7 ? 950 : 410;
            constexpr int32 RowsDown = 16;
            for (int32 Layer = 1; Layer <= RowsDown; ++Layer)
            {
                const double Drop = Height * FMath::Square(static_cast<double>(Layer) / RowsDown);
                Layers.Reset();
                for (int32 I = 0; I < Rim.Num(); ++I)
                {
                    const int32 Vertex = SurfaceRim[I], Segment = (Vertex - Top) / RowSize;
                    const int32 CenterIndex = Top + Segment * RowSize + Half;
                    const FVector Edge = Rock.Positions[Vertex];
                    FVector Out = (Edge - Rock.Positions[CenterIndex]).GetSafeNormal2D();
                    if (Segment == 0 || Segment == Segments)
                    {
                        const int32 Adjacent = CenterIndex + (Segment == 0 ? RowSize : -RowSize);
                        Out = (Out + (Rock.Positions[CenterIndex] - Rock.Positions[Adjacent]).GetSafeNormal2D()).GetSafeNormal2D();
                    }
                    const double U = Edge.X * 0.56 + Edge.Y * 0.44;
                    const double Fracture = Site::LimestoneNoise(U / 123, Drop / 65);
                    const double Taper = Site::Smooth(Drop / 105);
                    const FVector Position = Edge + Out * (0.28 * Drop + 24 * Fracture * Taper)
                        - FVector::UpVector * (Drop + 9 * Fracture * Taper);
                    Layers.Add(Rock.Vertex(Position, U, 0.06 + 0.21 * Site::Smooth(Drop / 350)));
                }
                for (int32 I = 0; I < Rim.Num(); ++I)
                {
                    const int32 Next = (I + 1) % Rim.Num();
                    const FVector Out = (Rock.Positions[Layers[I]] - Rock.Positions[Rim[I]]).GetSafeNormal2D();
                    Rock.Quad(Rim[I], Rim[Next], Layers[Next], Layers[I], Out);
                }
                Swap(Rim, Layers);
            }

            First = Last + 1;
        }
    }

    void BuildBridgeAprons(FRockMesh& Rock)
    {
        constexpr int32 Columns = 9;
        constexpr double Stations[] = {0.0, 0.10, 0.22, 0.42, 0.67, 1.0};
        constexpr double Layers[] = {16, 34, 64, 105, 168, 254, 380};
        const FVector Up = FVector::UpVector;
        for (int32 Index = 0; Index < 2; ++Index)
        {
            const FVector Across = ToUnrealVector(Site::BridgeAcross(Index));
            const FVector Forward = ToUnrealVector(Site::BridgeForward(Index));
            for (int32 End = 0; End < 2; ++End)
            {
                const FVector Deck = ToUnrealVector(Site::BridgeDeck(Index, End));
                const FVector IntoBank = End == 0 ? -Forward : Forward;
                const double Width = Index == 0 ? 84.0 : 69.0;
                const double Length = End == 0 ? 115.0 : 158.0;
                const double Rise = End == 0 ? 12.0 : Index == 0 ? 49.0 : 20.0;
                const int32 Top = Rock.Positions.Num();
                for (int32 Row = 0; Row < UE_ARRAY_COUNT(Stations); ++Row)
                {
                    const double T = Stations[Row];
                    for (int32 Col = 0; Col < Columns; ++Col)
                    {
                        const double Side = 2.0 * Col / (Columns - 1) - 1.0;
                        const double Grain = Site::LimestoneNoise(T * 4.1, Side * 2.9 + End + Index * 3.7);
                        const double Flare = Site::Smooth(T) * (22 + 10 * Grain);
                        const double Setback = 1.0 + T * (Length + 4.5 * FMath::Square(Side) * Grain);
                        const double Height = -3.6 + Rise * Site::Smooth(T) + Grain * (0.6 + 4.0 * T);
                        const FVector P = Deck + IntoBank * Setback + Across * (Side * (Width + Flare)) + Up * Height;
                        const int32 I = Rock.Vertex(P, FVector::DotProduct(P, Across), 0.16);
                        if (Row > 0 && Col > 0) Rock.Quad(I - Columns - 1, I - Columns, I, I - 1, Up);
                    }
                }

                TArray<int32> Rim;
                for (int32 Col = 0; Col < Columns; ++Col) Rim.Add(Top + Col);
                for (int32 Row = 1; Row < UE_ARRAY_COUNT(Stations); ++Row) Rim.Add(Top + Row * Columns + Columns - 1);
                for (int32 Col = Columns - 2; Col >= 0; --Col) Rim.Add(Top + (UE_ARRAY_COUNT(Stations) - 1) * Columns + Col);
                for (int32 Row = UE_ARRAY_COUNT(Stations) - 2; Row > 0; --Row) Rim.Add(Top + Row * Columns);
                const TArray<int32> Surface = Rim;
                const FVector Center = Deck + IntoBank * (Length * 0.42);
                for (double Drop : Layers)
                {
                    const int32 RowStart = Rock.Positions.Num();
                    for (int32 I = 0; I < Surface.Num(); ++I)
                    {
                        const FVector P = Rock.Positions[Surface[I]];
                        const FVector Out = (P - Center).GetSafeNormal2D();
                        const double Grain = Site::LimestoneNoise(P.X / 95.0 + P.Y / 117.0, Drop / 65.0);
                        Rock.Vertex(P + Out * (0.11 * Drop + 6.3 * Grain) - Up * (Drop + 3.4 * Grain),
                            FVector::DotProduct(P, Across), 0.17);
                    }
                    for (int32 I = 0; I < Rim.Num(); ++I)
                    {
                        const int32 Next = (I + 1) % Rim.Num();
                        Rock.Quad(Rim[I], Rim[Next], RowStart + Next, RowStart + I,
                            (Rock.Positions[Surface[I]] - Center).GetSafeNormal2D());
                    }
                    for (int32 I = 0; I < Rim.Num(); ++I) Rim[I] = RowStart + I;
                }
            }
        }
    }

    void BuildRestShelves(FRockMesh& Rock)
    {
        const auto& Face = Site::Faces()[Site::OverhangWall];
        const FVector Outward = -ToUnrealVector(Face.intoRock);
        const FVector Right = ToUnrealVector(Face.right);
        for (const auto& Row : Site::RouteLayout().rows)
        {
            if (Row.wall != Site::OverhangWall || !Site::IsRestShelf(Row.center.z)) continue;
            const auto Shelf = Site::RestShelf(Row);
            const int32 Base = Rock.Positions.Num();
            for (const auto& Rib : Shelf)
            {
                for (const auto& P : Rib)
                    Rock.Vertex(ToUnrealVector(P), Site::DotXY(P, Face.right), 0.13);
            }
            for (int32 Col = 1; Col < static_cast<int32>(Shelf.size()); ++Col)
            {
                const int32 A = Base + (Col - 1) * 4, B = A + 4;
                Rock.Quad(A, A + 1, B + 1, B, FVector::UpVector);
                Rock.Quad(A, B, B + 2, A + 2, Outward);
                Rock.Quad(A + 2, B + 2, B + 3, A + 3, -FVector::UpVector);
            }
            const int32 Last = Base + (static_cast<int32>(Shelf.size()) - 1) * 4;
            Rock.Quad(Base, Base + 1, Base + 3, Base + 2, -Right);
            Rock.Quad(Last, Last + 1, Last + 3, Last + 2, Right);
        }
    }
}

FFerrataFittedCourse FerrataValdeon::MakeCourse()
{
    const auto& Layout = vf::valdeon::RouteLayout();
    FFerrataFittedCourse Course;
    Course.Profile = vf::valdeon::MakeProfile();
    const int32 Count = static_cast<int32>(Layout.rows.size());
    Course.RockContacts.SetNum(Count);
    Course.Stances.Reserve(Count);
    for (int32 Row = 0; Row < Count; ++Row)
    {
        const auto& Placement = Layout.rows[Row];
        Course.Stances.Add(ToUnrealVector(Placement.stance));
        if (Placement.kind == vf::HoldKind::Rock)
        {
            for (int32 Hand = 0; Hand < 2; ++Hand)
                Course.RockContacts[Row][Hand] = ToUnrealVector(Placement.contacts[Hand]);
        }
        else
        {
            const auto& Staple = Placement.staple;
            Course.Hardware.Staples.Add(Row,
                {ToUnrealVector(Staple.grip), Staple.yaw, Staple.width, Staple.leftDepth, Staple.rightDepth});
        }
    }
    for (const auto& Anchor : Layout.anchors)
        Course.Hardware.Anchors.Add(Anchor.row, {ToUnrealVector(Anchor.cable), ToUnrealVector(Anchor.mount)});
    return Course;
}

FTransform FerrataValdeon::SectionToGeography()
{
    return FTransform::Identity;
}

bool FerrataValdeon::SampleFace(const FVector& Position, const FVector& Forward, double& Distance)
{
    return vf::valdeon::SampleFace({Position.X, Position.Y, Position.Z}, {Forward.X, Forward.Y, Forward.Z}, Distance);
}

void FerrataValdeon::BuildRock(UProceduralMeshComponent& Mesh)
{
    ValdeonMesh::FRockMesh Rock;
    for (int32 Index = 0; Index < static_cast<int32>(vf::valdeon::Faces().size()); ++Index) ValdeonMesh::BuildWall(Rock, Index);
    ValdeonMesh::BuildLedges(Rock);
    ValdeonMesh::BuildBridgeAprons(Rock);
    ValdeonMesh::BuildRestShelves(Rock);
    Rock.Finish(Mesh);
    // The crest looks back across the upper wall. Cover the rear of that lip
    // while preserving the hand contacts and the walking collision corridor.
    ValdeonMesh::FRockMesh RearLip;
    ValdeonMesh::BuildLongWallReturn(RearLip);
    RearLip.Finish(Mesh, 1, false);
    Mesh.SetMaterial(1, Mesh.GetMaterial(0));
}
