#include "FerrataPenarruscos.h"

#include "FerrataCoordinates.h"
#include "FerrataPenarruscosLayout.h"
#include "ProceduralMeshComponent.h"

namespace PenarruscosRock
{
    namespace Site = vf::penarruscos;
    using FGround = FerrataPenarruscos::FGroundHeight;

    const FVector In = ToUnrealVector(Site::Into);
    const FVector Right = ToUnrealVector(Site::Right);
    const FVector Up = FVector::UpVector;

    struct FMesh
    {
        TArray<FVector> Positions;
        TArray<int32> Triangles;
        TArray<FVector2D> UVs;
        TArray<FLinearColor> Colors;

        int32 Vertex(const FVector& Point, double Dampness = .06)
        {
            const double U = FVector::DotProduct(Point, Right), Z = Point.Z;
            const double Grain = Z + .27 * U + 61 * Site::RockNoise(U / 221, Z / 371);
            const double Patina = Site::RockNoise(U / 278 + Z / 970, Z / 345);
            const double Streak = Site::RockNoise(U / 83.0 - Z / 4030, Z / 1035);
            const double Oxide = Site::Ease(.31 + .41 * Patina + .33 * Streak);
            const double Seams = FMath::Pow(FMath::Max(0.0, FMath::Sin(Grain / 27.0)), 13.0);
            const double Lift = .94 + .07 * Site::RockNoise(U / 68, Z / 110) - .16 * Seams;
            UVs.Emplace(U / 178, Grain / 184);
            Colors.Emplace(Oxide, Lift, Dampness, 1.0);
            return Positions.Add(Point);
        }

        void OrientedQuad(int32 A, int32 B, int32 C, int32 D)
        {
            Triangles.Append({A, B, C, A, C, D});
        }

        void Finish(UProceduralMeshComponent& Component) const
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
                FVector T, B;
                N.FindBestAxisVectors(T, B);
                Tangents.Emplace(T, false);
            }
            Component.SetCollisionEnabled(ECollisionEnabled::QueryOnly);
            Component.SetCollisionResponseToAllChannels(ECR_Block);
            Component.CreateMeshSection_LinearColor(0, Positions, Triangles, Normals, UVs, Colors, Tangents, true);
        }
    };

    bool Ground(FGround Survey, const FVector& At, double& Height)
    {
        return Survey(At.X, At.Y, Height) && FMath::IsFinite(Height);
    }

    struct FRimSample
    {
        double DistanceSquared = 1.e20;
        double Height = 0;
    };

    FRimSample NearestRim(const FVector& At)
    {
        FRimSample Result;
        for (int32 I = Site::SaddleRow(); I < Site::RimEndRow(); ++I)
        {
            const FVector A = ToUnrealVector(Site::WalkingFloor(I));
            const FVector B = ToUnrealVector(Site::WalkingFloor(I + 1));
            const FVector V(B.X - A.X, B.Y - A.Y, 0), P(At.X - A.X, At.Y - A.Y, 0);
            const double T = std::clamp(FVector::DotProduct(V, P) / FVector::DotProduct(V, V), 0.0, 1.0);
            const FVector Offset = P - V * T;
            const double Distance = FVector::DotProduct(Offset, Offset);
            if (Distance >= Result.DistanceSquared) continue;
            Result = {Distance, Site::Mix(A.Z, B.Z, T)};
        }
        return Result;
    }

    constexpr int32 FaceColumns = Site::FaceGrid::Columns;
    constexpr int32 FaceRows = Site::FaceGrid::Rows;
    constexpr int32 EndRow = FaceRows - 1;
    constexpr int32 EndColumn = FaceColumns - 1;
    constexpr int32 SideBands = 24;
    constexpr int32 RearStart = FaceColumns + SideBands - 1;
    constexpr int32 RingCount = 2 * FaceColumns + 2 * (SideBands - 1);

    FVector TurnInland(const FVector& Front, int32 Column, double Depth, double T)
    {
        const double U = FVector::DotProduct(Front, Right);
        const double W = 2.0 * Column / EndColumn - 1.0;
        const double Lobe = Site::RockNoise(U / 577 + 2.9 * T, Front.Z / 765);
        const double Fissure = Site::RockNoise(U / 151 + 3.58 * T, Front.Z / 248);
        const double Bend = FMath::Sin(UE_DOUBLE_PI * T * .5);
        const double Ridge = FMath::Sin(UE_DOUBLE_PI * T * 1.5);
        const double Rib = Site::Mix(1.0, .30, Site::Ease((Front.Z - 5390.0) / 785.0));
        const double Spread = W * Rib * (Bend * (255 + 177 * Lobe) - 187.0 * T * T + T * 55 * Fissure);
        const double Recess = 92 * T * (1.0 - T) * Ridge + 136 * T * (1.0 - T) * Fissure;
        return Front + In * (T * Depth + Recess) + Right * Spread;
    }

    bool FindBackingDepth(FGround Survey, const FVector& Front, int32 Column, double& Depth)
    {
        // The spur is rooted into measured hillside behind the active face.
        const double Minimum = 690 + 220 * Site::Ease((Front.Z - 580) / 980);
        constexpr double Step = 205, Maximum = 6900;
        for (double D = Minimum; D <= Maximum; D += Step)
        {
            const FVector P = TurnInland(Front, Column, D, 1.0);
            double Height = 0;
            if (!Ground(Survey, P, Height)) return false;
            if (Height < Front.Z + 195) continue;
            const FVector Heel = P + In * Step;
            double HeelHeight = 0;
            if (!Ground(Survey, Heel, HeelHeight)) return false;
            if (HeelHeight < Front.Z + 160) continue;
            Depth = D;
            return true;
        }
        return false;
    }

    struct FBacking
    {
        static constexpr int32 Step = 8;
        static constexpr int32 Rows = 1 + (EndRow + Step - 1) / Step;
        static constexpr int32 Columns = 1 + (EndColumn + Step - 1) / Step;
        std::array<double, Rows * Columns> Depth;

        double At(int32 Row, int32 Column) const
        {
            const int32 R = FMath::Min(Row / Step, Rows - 2), C = FMath::Min(Column / Step, Columns - 2);
            const double Y = static_cast<double>(Row - R * Step) / (FMath::Min((R + 1) * Step, EndRow) - R * Step);
            const double X = static_cast<double>(Column - C * Step) / (FMath::Min((C + 1) * Step, EndColumn) - C * Step);
            const int32 I = R * Columns + C;
            return Site::Mix(Site::Mix(Depth[I], Depth[I + 1], X),
                Site::Mix(Depth[I + Columns], Depth[I + Columns + 1], X), Y);
        }
    };

    bool FitBacking(FGround Survey, FBacking& Fit)
    {
        const auto& Face = Site::Face();
        for (int32 R = 0; R < FBacking::Rows; ++R)
        {
            const int32 Row = FMath::Min(R * FBacking::Step, EndRow);
            for (int32 C = 0; C < FBacking::Columns; ++C)
            {
                const int32 Column = FMath::Min(C * FBacking::Step, EndColumn);
                const FVector P = ToUnrealVector(Face.Point(Row, Column));
                if (!FindBackingDepth(Survey, P, Column, Fit.Depth[R * FBacking::Columns + C])) return false;
            }
        }
        return true;
    }

    FVector ShellPoint(int32 Row, int32 Column, double T, const FBacking& Fit)
    {
        const FVector Front = ToUnrealVector(Site::Face().Point(Row, Column));
        if (T == 0.0) return Front;
        FVector P = TurnInland(Front, Column, Fit.At(Row, Column), T);
        const double U = FVector::DotProduct(Front, Right);
        const double Break = Site::RockNoise(U / 258 + 2.43 * T, Front.Z / 334);
        const double Beds = FMath::Sin((Front.Z + .27 * U) / 56.0 + 4.2 * T);
        const double Upper = Site::Ease((Front.Z - 6840.0) / (Site::FaceGrid::LastZ - 6840.0));
        P.Z += T * (.46 * (55 * Break + 31 * Beds) - 165 * Upper);
        P.Z += 4.0 * T * (1.0 - T) * (64 * Break + 32 * Beds + 95 * Upper);
        if (P.Z >= 7075.0 && Upper > 0.0)
        {
            const FRimSample Rim = NearestRim(P);
            const double Fade = 1.0 - Site::Ease((std::sqrt(Rim.DistanceSquared) - 95) / 218);
            P.Z -= Fade * FMath::Max(0.0, P.Z - (Rim.Height - 27.0)) * Site::Ease(T * 7.0);
        }
        return P;
    }

    bool RootPoint(FGround Survey, const FVector& Top, FVector& Bottom)
    {
        const double U = FVector::DotProduct(Top, Right);
        Bottom = Top + In * (47 + 21 * Site::RockNoise(U / 103, Top.X / 153));
        double Height = 0;
        if (!Ground(Survey, Bottom, Height)) return false;
        Bottom.Z = FMath::Min(Top.Z - 103.0, Height - 130.0);
        return true;
    }

    int32 RingIndex(int32 Column, int32 Side)
    {
        if (Side == 0) return Column;
        if (Side == SideBands) return RearStart + EndColumn - Column;
        if (Column == EndColumn) return EndColumn + Side;
        return RingCount - Side;
    }

    bool BuildSpur(FMesh& Rock, FGround Survey)
    {
        FBacking Fit;
        if (!FitBacking(Survey, Fit)) return false;
        bool bCompleteSurvey = true;
        const auto Shell = [&](int32 Row, int32 Column, double T)
        {
            FVector P = ShellPoint(Row, Column, T, Fit);
            if (P.Z < 6580.0 || T == 0.0) return P;
            const FVector Front = ToUnrealVector(Site::Face().Point(Row, Column));
            const double Behind = FVector::DotProduct(P - Front, In);
            if (Behind < 97.0) return P;
            double GroundHeight = 0;
            if (!Ground(Survey, P, GroundHeight))
            {
                bCompleteSurvey = false;
                return P;
            }
            const FRimSample Rim = NearestRim(P);
            const double Distance = std::sqrt(Rim.DistanceSquared);
            const double Height = Site::Mix(Rim.Height - 31, GroundHeight + 24, Site::Ease((Distance - 123) / 185));
            P.Z -= FMath::Max(0.0, P.Z - Height) * Site::Ease((Behind - 97.0) / 612.0);
            return P;
        };
        const int32 Start = Rock.Positions.Num();
        for (int32 Row = 0; Row < FaceRows; ++Row)
        {
            for (int32 Col = 0; Col < FaceColumns; ++Col)
            {
                const FVector P = Shell(Row, Col, 0);
                const double U = FVector::DotProduct(P, Right);
                const double Runoff = Site::RockNoise(U / 142 - P.Z / 3750.0, P.Z / 668.0);
                Rock.Vertex(P, .035 + .25 * Site::Ease(.38 + .6 * Runoff));
            }
            for (int32 Layer = 1; Layer < SideBands; ++Layer)
                Rock.Vertex(Shell(Row, EndColumn, static_cast<double>(Layer) / SideBands), .12);
            for (int32 Col = EndColumn; Col >= 0; --Col)
                Rock.Vertex(Shell(Row, Col, 1.0), .15);
            for (int32 Layer = SideBands - 1; Layer > 0; --Layer)
                Rock.Vertex(Shell(Row, 0, static_cast<double>(Layer) / SideBands), .099);
            if (Row == 0) continue;
            const int32 Upper = Start + Row * RingCount, Lower = Upper - RingCount;
            for (int32 I = 0; I < RingCount; ++I)
            {
                const int32 Next = (I + 1) % RingCount;
                Rock.OrientedQuad(Lower + I, Lower + Next, Upper + Next, Upper + I);
            }
        }

        const int32 Root = Rock.Positions.Num();
        for (int32 I = 0; I < RingCount; ++I)
        {
            FVector Bed;
            if (!RootPoint(Survey, Rock.Positions[Start + I], Bed)) return false;
            Rock.Vertex(Bed, .19);
        }
        for (int32 I = 0; I < RingCount; ++I)
        {
            const int32 Next = (I + 1) % RingCount;
            Rock.OrientedQuad(Root + I, Root + Next, Start + Next, Start + I);
        }

        for (const int32 Row : {0, EndRow})
        {
            const bool bRoot = Row == 0;
            const int32 Rim = bRoot ? Root : Start + EndRow * RingCount;
            std::array<int32, FaceColumns> Previous;
            for (int32 Col = 0; Col < FaceColumns; ++Col) Previous[Col] = Rim + RingIndex(Col, 0);
            for (int32 Layer = 1; Layer <= SideBands; ++Layer)
            {
                std::array<int32, FaceColumns> Next;
                for (int32 Col = 0; Col < FaceColumns; ++Col)
                {
                    if (Col == 0 || Col == EndColumn || Layer == SideBands)
                        Next[Col] = Rim + RingIndex(Col, Layer);
                    else
                    {
                        const FVector P = Shell(Row, Col, static_cast<double>(Layer) / SideBands);
                        FVector Bed = P;
                        if (bRoot && !RootPoint(Survey, P, Bed)) return false;
                        Next[Col] = Rock.Vertex(Bed, bRoot ? .16 : .052);
                    }
                    if (Col == 0) continue;
                    if (bRoot) Rock.OrientedQuad(Previous[Col - 1], Next[Col - 1], Next[Col], Previous[Col]);
                    else Rock.OrientedQuad(Previous[Col - 1], Previous[Col], Next[Col], Next[Col - 1]);
                }
                Previous = Next;
            }
        }
        return bCompleteSurvey;
    }

    bool BuildRim(FMesh& Rock, FGround Survey)
    {
        const int32 First = Site::SaddleRow(), Last = Site::RimEndRow();
        const int32 Intervals = (Last - First) * 3;
        constexpr int32 Half = 8, Columns = Half * 2 + 1;
        constexpr int32 InsetLayers = 10;
        const int32 Top = Rock.Positions.Num();
        for (int32 I = 0; I <= Intervals; ++I)
        {
            const int32 Row = FMath::Min(First + I / 3, Last - 1);
            const double T = (I - (Row - First) * 3) / 3.0;
            const FVector Center = FMath::Lerp(ToUnrealVector(Site::FootPoint(Row)), ToUnrealVector(Site::FootPoint(Row + 1)), T);
            const FVector Travel = FMath::Lerp(ToUnrealVector(Site::Forward(Row)), ToUnrealVector(Site::Forward(Row + 1)), T).GetSafeNormal2D();
            const FVector Cross(-Travel.Y, Travel.X, 0);
            const double Tail = Site::Ease((Intervals - I) / 24.0);
            const double Crown = Site::Ease(I / 22.0);
            for (int32 J = -Half; J <= Half; ++J)
            {
                const double F = static_cast<double>(J) / Half, Edge = std::abs(F);
                const double Grain = Site::RockNoise((Center.X - Center.Y) / 117, Center.Z / 87 + J * .38);
                const double Spread = 38 + 42 * Edge * Grain + 18 * Edge * FMath::Sin(I * .17);
                const double Width = Site::Mix(80 + 13 * Edge * Grain, 89 + Tail * Spread, Crown);
                const double Relief = Tail * Edge * Edge * (19 * Grain + 9 * F);
                const int32 V = Rock.Vertex(Center + Cross * (F * Width) + Up * Relief, .054);
                if (I > 0 && J > -Half)
                    Rock.OrientedQuad(V - Columns - 1, V - Columns, V, V - 1);
            }
        }

        TArray<int32> Ledge;
        for (int32 C = 0; C < Columns; ++C) Ledge.Add(Top + C);
        for (int32 I = 1; I <= Intervals; ++I) Ledge.Add(Top + I * Columns + Columns - 1);
        for (int32 C = Columns - 2; C >= 0; --C) Ledge.Add(Top + Intervals * Columns + C);
        for (int32 I = Intervals - 1; I > 0; --I) Ledge.Add(Top + I * Columns);

        TArray<FVector> Roots;
        TArray<FVector> OutwardVectors;
        for (const int32 V : Ledge)
        {
            const int32 I = (V - Top) / Columns;
            const int32 Axis = Top + I * Columns + Half;
            const FVector Edge = Rock.Positions[V], Center = Rock.Positions[Axis];
            FVector Direction = (Edge - Center).GetSafeNormal2D();
            if (I == 0 || I == Intervals)
            {
                const FVector Inside = Rock.Positions[Axis + (I == 0 ? Columns : -Columns)];
                Direction = (Direction + (Center - Inside).GetSafeNormal2D()).GetSafeNormal2D();
            }
            double Height = 0;
            if (!Ground(Survey, Edge, Height)) return false;
            const double Relief = FMath::Max(39.0, Edge.Z - Height);
            const double Grain = Site::RockNoise(Edge.X / 275, Edge.Y / 398);
            FVector Root = Edge + Direction * (43 + .36 * Relief + 83 * Site::Ease(Relief / 500) * Grain);
            if (!Ground(Survey, Root, Height)) return false;
            Root.Z = FMath::Min(Edge.Z - 78.0, Height - 138.0);
            Roots.Add(Root);
            OutwardVectors.Add(Direction);
        }
        TArray<int32> Previous = Ledge;
        for (int32 Layer = 1; Layer <= InsetLayers; ++Layer)
        {
            const double T = static_cast<double>(Layer) / InsetLayers;
            TArray<int32> Next;
            Next.Reserve(Ledge.Num());
            for (int32 I = 0; I < Ledge.Num(); ++I)
            {
                const FVector Edge = Rock.Positions[Ledge[I]];
                const double Crease = Site::RockNoise(Edge.X / 231 + 4.36 * T, Edge.Y / 92 + 2.2 * T);
                const double Bulge = FMath::Sin(UE_DOUBLE_PI * T * .5) * (1.0 - T);
                const int32 Station = (Ledge[I] - Top) / Columns;
                const double Neck = 1.0 - Site::Ease((Station - 12) / 22.0);
                const double Flare = Site::Mix(T, T * T * T, Neck);
                FVector Point = FMath::Lerp(Edge, Roots[I], Flare)
                    + OutwardVectors[I] * (Bulge * (1.0 - .82 * Neck) * (96 + 93 * Crease));
                Point.Z = Site::Mix(Edge.Z, Roots[I].Z, T) + Bulge * 27 * Crease;
                Next.Add(Rock.Vertex(Point, .09 + .12 * T));
            }
            for (int32 I = 0; I < Ledge.Num(); ++I)
            {
                const int32 N = (I + 1) % Ledge.Num();
                Rock.OrientedQuad(Previous[N], Previous[I], Next[I], Next[N]);
            }
            Swap(Previous, Next);
        }
        TArray<int32> Bottom;
        Bottom.Init(-1, (Intervals + 1) * Columns);
        for (int32 I = 0; I < Ledge.Num(); ++I) Bottom[Ledge[I] - Top] = Previous[I];
        for (int32 I = 0; I <= Intervals; ++I)
        {
            const int32 Row = I * Columns;
            const FVector Left = Rock.Positions[Bottom[Row]], RightSide = Rock.Positions[Bottom[Row + Columns - 1]];
            for (int32 C = 0; C < Columns; ++C)
            {
                const int32 Index = Row + C;
                if (Bottom[Index] < 0)
                {
                    FVector Point = FMath::Lerp(Left, RightSide, static_cast<double>(C) / (Columns - 1));
                    double Height = 0;
                    if (!Ground(Survey, Point, Height)) return false;
                    Point.Z = FMath::Min(Point.Z, Height - 138.0);
                    Bottom[Index] = Rock.Vertex(Point, .15);
                }
                if (I > 0 && C > 0)
                    Rock.OrientedQuad(Bottom[Index - Columns - 1], Bottom[Index - 1],
                        Bottom[Index], Bottom[Index - Columns]);
            }
        }
        return true;
    }

    void BuildFootings(FMesh& Rock)
    {
        for (int32 Row = Site::ToeRow(); Row < Site::SaddleRow(); ++Row)
        {
            if (!Site::Row(Row).recoveryShelf && !Site::HasSplitFooting(Row)) continue;
            for (const auto& Bed : Site::Footings(Row))
            {
                const int32 Base = Rock.Positions.Num();
                constexpr int32 Slices = 12, CrossSection = 6;
                for (int32 I = 0; I <= Slices; ++I)
                {
                    const double S = 2.0 * I / Slices - 1.0;
                    const double Grain = Site::RockNoise((Bed.across + 34 * S) / 76.0, Bed.contact.z / 93.0);
                    const double Taper = 1.0 - Site::Ease((std::abs(S) - .32 - .08 * Grain) / .62);
                    const double U = Bed.across + S * Bed.width * (1.0 - .10 * S);
                    const double Z = Bed.contact.z + S * (3.7 + 2.4 * Grain);
                    const double Nose = Site::Mix(-11, Bed.projection + 1.5 * Grain, Taper);
                    const double Slab = 7 + Taper * (9 + 3 * Grain);
                    const vf::Vec3 Section[] = {
                        Site::SurfaceAt(U, Z, Nose),
                        Site::SurfaceAt(U, Z + 1.25 * Taper, Site::Mix(-18, Nose, .59)),
                        Site::SurfaceAt(U, Z + 3, -23),
                        Site::SurfaceAt(U, Z - 43 - 6 * Grain, -25),
                        Site::SurfaceAt(U, Z - 29 - 6 * Grain, Site::Mix(-16, Nose, .26)),
                        Site::SurfaceAt(U, Z - Slab, Site::Mix(-16, Nose, .76))
                    };
                    for (int32 J = 0; J < CrossSection; ++J)
                        Rock.Vertex(ToUnrealVector(Section[J]), J < 3 ? .061 : .105);
                    if (I == 0) continue;
                    const int32 A = Base + (I - 1) * CrossSection, B = A + CrossSection;
                    for (int32 J = 0; J < CrossSection; ++J)
                    {
                        const int32 Next = (J + 1) % CrossSection;
                        Rock.OrientedQuad(A + J, B + J, B + Next, A + Next);
                    }
                }
                const int32 End = Base + Slices * CrossSection;
                for (int32 J = 1; J < CrossSection - 1; ++J)
                {
                    Rock.Triangles.Append({Base, Base + J, Base + J + 1});
                    Rock.Triangles.Append({End, End + J + 1, End + J});
                }
            }
        }
    }
}

FFerrataFittedCourse FerrataPenarruscos::MakeCourse()
{
    const auto& Layout = vf::penarruscos::RouteLayout();
    const int32 Count = static_cast<int32>(Layout.rows.size());
    FFerrataFittedCourse Course;
    Course.Profile = vf::penarruscos::MakeProfile();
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
            const auto& S = P.staple;
            Course.Hardware.Staples.Add(Row, {ToUnrealVector(S.grip), S.yaw, S.width, S.leftDepth, S.rightDepth});
        }
    }
    for (const auto& A : Layout.anchors)
        Course.Hardware.Anchors.Add(A.row, {ToUnrealVector(A.cable), ToUnrealVector(A.mount)});
    return Course;
}

FTransform FerrataPenarruscos::SectionToGeography()
{
    return FTransform::Identity;
}

bool FerrataPenarruscos::SampleFace(const FVector& Position, const FVector& Forward, double& Distance)
{
    return vf::penarruscos::SampleFace({Position.X, Position.Y, Position.Z}, {Forward.X, Forward.Y, Forward.Z}, Distance);
}

bool FerrataPenarruscos::BuildRock(UProceduralMeshComponent& Mesh, FGroundHeight TerrainHeight)
{
    PenarruscosRock::FMesh Rock;
    if (!PenarruscosRock::BuildSpur(Rock, TerrainHeight) || !PenarruscosRock::BuildRim(Rock, TerrainHeight)) return false;
    PenarruscosRock::BuildFootings(Rock);
    Rock.Finish(Mesh);
    return true;
}
