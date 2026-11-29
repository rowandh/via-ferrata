#include "FerrataSorrosal.h"

#include "FerrataCoordinates.h"
#include "FerrataEnvironment.h"
#include "FerrataSorrosalLayout.h"
#include "ProceduralMeshComponent.h"

namespace
{
    namespace Site = vf::sorrosal;

    FLinearColor RockColor(const FVector& P, double Damp = 0.0)
    {
        const double Grain = Site::Noise((P.Y + P.X * 0.31) / 135, P.Z / 81);
        return {static_cast<float>(Site::Sandstone(P.Y, P.Z)),
            static_cast<float>(0.92 + 0.073 * Grain), static_cast<float>(Damp), 1.0f};
    }

    const FVector SlotOrigin = ToUnrealVector(Site::BridgeDeck(0.5));
    const FVector SlotDownstream = ToUnrealVector(Site::GorgeFlow).GetSafeNormal2D();
    const FVector SlotAcross = (ToUnrealVector(Site::BridgeFar) - ToUnrealVector(Site::BridgeNear)).GetSafeNormal2D();

    struct FFlysch
    {
        double Projection, Sandstone, Tone;

        FLinearColor Color(double Damp) const
        {
            return {static_cast<float>(Sandstone), static_cast<float>(Tone),
                static_cast<float>(FMath::Clamp(Damp, 0.0, 1.0)), 1.0f};
        }
    };

    FFlysch SlotFlysch(double Run, double Z, double Bank)
    {
        // Thin marls separate resistant beds of varying thickness. The beds dip along the slot
        // and turn more sharply into the downstream wall, with the same sequence on both banks.
        const double Bend = 0.10 * Run + 119.0 * Site::Ease(205, 750, Run);
        const double Stratum = Z + Bend + 16 * Bank + 27 * Site::Noise(Run / 285, Z / 420);
        struct FBed { double Base, Thickness, Projection; };
        constexpr FBed Beds[] = {{1124, 29, 12}, {1196, 61, 23}, {1300, 28, 15}, {1391, 75, 29},
            {1491, 36, 18}, {1570, 24, 12}, {1663, 66, 28}, {1758, 39, 16}, {1858, 72, 34},
            {1954, 28, 12}, {2019, 46, 26}, {2120, 92, 41}, {2248, 43, 26}, {2339, 25, 13},
            {2394, 56, 29}, {2508, 31, 16}, {2571, 23, 11}, {2645, 64, 30}, {2755, 41, 18},
            {2872, 70, 30}, {2998, 39, 23}, {3070, 26, 15}, {3165, 72, 25}, {3292, 35, 16}};
        double Sand = 0, Shelf = 0;
        for (const FBed& Bed : Beds)
        {
            const double Height = Stratum - Bed.Base;
            if (Height < -8) break;
            if (Height > Bed.Thickness + 13) continue;
            Sand = Site::Ease(-8, 8, Height) * (1.0 - Site::Ease(Bed.Thickness - 9, Bed.Thickness + 13, Height));
            Shelf = Bed.Projection * Sand * Site::Mix(0.44, 1.0, Site::Ease(-0.78, 0.65,
                Site::Noise(Run / 188, Bed.Base / 86 + Bank * 3.3)));
            break;
        }

        const double Lamination = Site::Noise(Run / 104 + Bank * 3.7, Stratum / 23);
        const double Erosion = Site::Noise(Run / 221, Z / 302 + Bank * 7.3);
        const double JointAxis = Run + 0.29 * Z + 23 * Site::Noise(Run / 224 + Bank * 8.7, Z / 134);
        const double JointSlab = FMath::FloorToDouble(JointAxis / 148);
        const double Crack = 74 + 49 * Site::Noise(JointSlab, Bank * 4.3);
        const double Joint = (1.0 - Site::Ease(3, 21, FMath::Abs(JointAxis - 148 * JointSlab - Crack)))
            * Site::Ease(-0.42, 0.48, Site::Noise(JointSlab, Z / 184));
        const double Projection = 0.82 * Shelf + (4 + 3.5 * Sand) * Lamination + 16 * Erosion - (11 + 7 * Sand) * Joint;
        const double Tone = FMath::Clamp(0.80 + 0.11 * Lamination + 0.13 * Erosion + 0.14 * Sand - 0.18 * Joint, 0.0, 1.0);
        return {Projection, 0.05 + Sand * (0.54 + 0.21 * Erosion), Tone};
    }

    double SlotHalfWidth(double Run, double Z, double Bank, const FFlysch& Bed)
    {
        const double Widen = 235.0 * Site::Ease(210, 1010, Run);
        const double Scour = 37 * Site::Noise(Run / 282, Z / 378 + Bank * 5.3)
            + 21 * Site::Noise(Run / 491 + Bank * 8.7, Z / 465);
        // Keep the throat clear below the bridge bearings, where the wall meets the bank skirts.
        const double Bearing = Site::Ease(2180, 2400, Z) * (1.0 - Site::Ease(98, 315, FMath::Abs(Run)));
        return Site::BridgeLength * 0.5 + Widen + FMath::Max(Site::Mix(-28.0, 19.0, Bearing), 24.0 + Scour - Bed.Projection);
    }

    struct FMesh
    {
        TArray<FVector> Vertices;
        TArray<int32> Indices;
        TArray<FVector2D> UV;
        TArray<FLinearColor> Colors;

        int32 Vertex(const FVector& P, const FLinearColor& Color, const FVector2D& TexCoord)
        {
            UV.Add(TexCoord);
            Colors.Add(Color);
            return Vertices.Add(P);
        }

        void Quad(int32 A, int32 B, int32 C, int32 D, const FVector& Facing)
        {
            const FVector Normal = FVector::CrossProduct(Vertices[C] - Vertices[A], Vertices[B] - Vertices[A]);
            if (FVector::DotProduct(Normal, Facing) < 0) Swap(B, D);
            Indices.Append({A, B, C, A, C, D});
        }

        void Finish(UProceduralMeshComponent& Component, int32 Section, bool bCollision) const
        {
            if (Indices.IsEmpty()) return;
            TArray<FVector> Normals;
            Normals.Init(FVector::ZeroVector, Vertices.Num());
            for (int32 I = 0; I < Indices.Num(); I += 3)
            {
                const int32 A = Indices[I], B = Indices[I + 1], C = Indices[I + 2];
                const FVector Normal = FVector::CrossProduct(Vertices[C] - Vertices[A], Vertices[B] - Vertices[A]);
                Normals[A] += Normal;
                Normals[B] += Normal;
                Normals[C] += Normal;
            }
            for (FVector& Normal : Normals) Normal = Normal.GetSafeNormal();
            if (bCollision)
            {
                Component.SetCollisionEnabled(ECollisionEnabled::QueryOnly);
                Component.SetCollisionResponseToAllChannels(ECR_Block);
            }
            Component.CreateMeshSection_LinearColor(Section, Vertices, Indices, Normals, UV, Colors, {}, bCollision);
        }
    };

    // Circular steel straps, ladder rungs and lashing. The running safety cable is built by the shared ferrata solver.
    void AddTube(FMesh& Mesh, const FVector& A, const FVector& B, double Radius,
        const FLinearColor& Color, int32 Sides = 10)
    {
        const FVector Axis = (B - A).GetSafeNormal();
        if (Axis.IsNearlyZero()) return;
        FVector First, Second;
        Axis.FindBestAxisVectors(First, Second);
        const int32 Base = Mesh.Vertices.Num();
        for (int32 I = 0; I < Sides; ++I)
        {
            const double Turn = 2.0 * UE_DOUBLE_PI * I / Sides;
            const FVector Offset = (First * FMath::Cos(Turn) + Second * FMath::Sin(Turn)) * Radius;
            Mesh.Vertex(A + Offset, Color, FVector2D(0, static_cast<double>(I) / Sides));
            Mesh.Vertex(B + Offset, Color, FVector2D(FVector::Distance(A, B) / 30.0, static_cast<double>(I) / Sides));
        }
        for (int32 I = 0; I < Sides; ++I)
        {
            const int32 K = Base + I * 2, Next = Base + ((I + 1) % Sides) * 2;
            Mesh.Quad(K, Next, Next + 1, K + 1, Mesh.Vertices[K] + Mesh.Vertices[Next] - 2.0 * A);
        }
    }

    void AddRail(FMesh& Mesh, const FVector& A, const FVector& B, const FVector& Side, double Width, double Depth,
        const FLinearColor& Color)
    {
        const FVector Axis = (B - A).GetSafeNormal();
        if (Axis.IsNearlyZero()) return;
        const FVector Face = FVector::CrossProduct(Side, Axis).GetSafeNormal();
        const FVector Edges[] = {Side * Width + Face * Depth, -Side * Width + Face * Depth,
            -Side * Width - Face * Depth, Side * Width - Face * Depth};
        for (int32 I = 0; I < 4; ++I)
        {
            const FVector& P = Edges[I];
            const FVector& Q = Edges[(I + 1) % 4];
            const int32 K = Mesh.Vertex(A + P, Color, FVector2D(0, 0));
            Mesh.Vertex(A + Q, Color, FVector2D(1, 0));
            Mesh.Vertex(B + Q, Color, FVector2D(1, (B - A).Size() / 40));
            Mesh.Vertex(B + P, Color, FVector2D(0, (B - A).Size() / 40));
            Mesh.Quad(K, K + 1, K + 2, K + 3, P + Q);
        }
        for (const auto& End : {A, B})
        {
            const int32 Base = Mesh.Vertices.Num();
            for (const auto& Edge : Edges) Mesh.Vertex(End + Edge, Color, FVector2D::ZeroVector);
            Mesh.Quad(Base, Base + 1, Base + 2, Base + 3, End.Equals(A) ? -Axis : Axis);
        }
    }

    void BuildLadders(FMesh& Steel)
    {
        const FLinearColor Rail(0.39f, 0.43f, 0.45f), Rung(0.46f, 0.49f, 0.49f), Mount(0.34f, 0.35f, 0.35f);
        constexpr double RailOffset = Site::LadderRungWidth * 0.5 + 2.25;
        for (int32 Bank = 0; Bank < static_cast<int32>(Site::LadderBanks.size()); ++Bank)
        {
            const FVector First = ToUnrealVector(Site::LadderRung(Bank, -0.36));
            const FVector Last = ToUnrealVector(Site::LadderRung(Bank, Site::RungsPerBank - 0.54));
            for (const double Side : {-RailOffset, RailOffset})
            {
                const FVector Offset(0, Side, 0);
                AddRail(Steel, First + Offset, Last + Offset, FVector::RightVector, 1.95, 2.0, Rail);
                for (const int32 At : {1, 6, 11})
                {
                    const FVector PointOnRail = ToUnrealVector(Site::LadderRung(Bank, At)) + Offset;
                    const FVector Rock(Site::FaceX(PointOnRail.Y, PointOnRail.Z) + 4.5, PointOnRail.Y, PointOnRail.Z);
                    AddRail(Steel, PointOnRail, Rock, FVector::RightVector, 1.5, 1.35, Mount);
                    const FVector Plate = Rock - FVector(7, 0, 0);
                    const FVector SideTangent(Site::FaceX(Plate.Y + 4, Plate.Z) - Site::FaceX(Plate.Y - 4, Plate.Z), 8, 0);
                    const FVector UpTangent(Site::FaceX(Plate.Y, Plate.Z + 4) - Site::FaceX(Plate.Y, Plate.Z - 4), 0, 8);
                    const FVector Up = UpTangent.GetSafeNormal();
                    const FVector Across = FVector::VectorPlaneProject(SideTangent, Up).GetSafeNormal();
                    const FVector Normal = FVector::CrossProduct(Up, Across).GetSafeNormal();
                    AddRail(Steel, Plate - Up * 4.7, Plate + Up * 4.7, Across, 3.4, 0.85, Mount);
                    for (const double Level : {-3.0, 3.0})
                    {
                        const FVector Bolt = Plate + Up * Level;
                        AddTube(Steel, Bolt, Bolt + Normal * 1.75, 1.19, Rail, 6);
                    }
                }
            }
            for (int32 Row = 0; Row < Site::RungsPerBank; ++Row)
            {
                const FVector Center = ToUnrealVector(Site::LadderRung(Bank, Row));
                const FVector Half(0, RailOffset, 0);
                AddTube(Steel, Center - Half, Center + Half, 1.18, Rung, 12);
                for (double Side : {-RailOffset + 1.6, RailOffset - 1.6})
                    AddTube(Steel, Center + FVector(0, Side - 0.8, 0), Center + FVector(0, Side + 0.8, 0), 1.46, Mount, 12);
            }
        }
    }

    const FVector2D Bore[] = {{-92, 0}, {-54, 0}, {-39, -5}, {16, -5}, {23, 0}, {89, 0},
        {95, 28}, {95, 86}, {94, 145}, {86, 177}, {63, 202}, {29, 221}, {-13, 222}, {-48, 217},
        {-77, 197}, {-92, 160}, {-97, 106}, {-96, 47}};

    FVector BorePoint(double T, int32 Side, bool bExterior)
    {
        double Across = Bore[Side].X;
        double Height = Bore[Side].Y;
        const double Relief = Site::Noise(T * 33, Side * 0.39);
        // Leave the cut floor and the contact-height walls closely fitted to their recorded landmarks.
        if (Height > 28) Across += (Height > 115 && Height < 167 ? 1.2 : 4.3) * Relief;
        Height += Site::Ease(165, 216, Height) * Relief * 7.0;
        if (bExterior)
        {
            const double Mass = 64 + 45 * Site::Noise(T * 4.7, 1.9 + Side * 0.56);
            Across *= 1.0 + Mass / 100;
            Height += Site::Ease(20, 201, Height) * (61 + Mass * 1.55) - 73 * (1.0 - Site::Ease(8, 97, Height));
        }
        return ToUnrealVector(Site::TunnelSection(T, Across, Height));
    }

    void BuildBore(FMesh& Rock)
    {
        constexpr int32 Rings = 126;
        constexpr int32 Sides = UE_ARRAY_COUNT(Bore);
        for (bool bExterior : {false, true})
        {
            const int32 Offset = Rock.Vertices.Num();
            for (int32 I = 0; I <= Rings; ++I)
            {
                const double T = static_cast<double>(I) / Rings;
                for (int32 J = 0; J < Sides; ++J)
                {
                    const FVector P = BorePoint(T, J, bExterior);
                    const double LightAtGate = 0.31 * (1.0 - Site::Ease(0, 0.17, FMath::Min(T, 1 - T)));
                    Rock.Vertex(P, RockColor(P, bExterior ? 0.21 : 0.83 - LightAtGate), FVector2D(T * 13, J / 8.0));
                }
            }
            for (int32 I = 0; I < Rings; ++I)
            {
                const FVector Middle = ToUnrealVector(Site::TunnelCenter((I + 0.5) / Rings)) + FVector::UpVector * 108.0;
                for (int32 J = 0; J < Sides; ++J)
                {
                    const int32 A = Offset + I * Sides + J;
                    const int32 B = Offset + I * Sides + (J + 1) % Sides;
                    const FVector Direction = Middle - (Rock.Vertices[A] + Rock.Vertices[B]) * 0.5;
                    Rock.Quad(A, B, B + Sides, A + Sides, bExterior ? -Direction : Direction);
                }
            }
            if (!bExterior) continue;
            const int32 Half = (Rings + 1) * Sides;
            for (const int32 Row : {0, Rings})
            {
                const FVector Facing = ToUnrealVector(Site::TunnelCenter(Row == 0 ? 0.0 : 1.0))
                    - ToUnrealVector(Site::TunnelCenter(Row == 0 ? 0.01 : 0.99));
                for (int32 J = 0; J < Sides; ++J)
                {
                    const int32 A = Offset + Row * Sides + J;
                    const int32 B = Offset + Row * Sides + (J + 1) % Sides;
                    Rock.Quad(A, B, B - Half, A - Half, Facing);
                }
            }
        }
    }

    void BuildStarterLedge(FMesh& Rock)
    {
        // The authored first foothold starts on a projecting sandstone bed.
        // Its toe covers the original stance and its broken back edges enter the flysch wall.
        const FVector2D Outline[] = {{-142, -39}, {-115, -72}, {-70, -80}, {-32, -60}, {39, 31},
            {79, 76}, {-23, 93}, {-86, 82}, {-135, 52}};
        constexpr int32 Count = UE_ARRAY_COUNT(Outline);
        constexpr double Levels[] = {0, -23, -51, -111, -184};
        constexpr int32 Beds = UE_ARRAY_COUNT(Levels);
        const FVector Center(-46, 0, -149.0);
        const int32 Tip = Rock.Vertex(Center, RockColor(Center, 0.17), FVector2D(0, 0));
        for (int32 Bed = 0; Bed < Beds; ++Bed)
        {
            const int32 First = Rock.Vertices.Num();
            const double Scale = Bed == 0 ? 1 : Bed == 1 ? 0.93 : Bed == 2 ? 1.03 : 1.16;
            for (int32 I = 0; I < Count; ++I)
            {
                const double Edge = Site::Noise(I * 0.57, Bed * 1.19);
                const FVector P(Center.X + (Outline[I].X - Center.X) * Scale + Edge * (Bed == 0 ? 2.0 : 7.5),
                    Outline[I].Y * Scale, Center.Z + Levels[Bed] + Edge * 5.0 - (Bed == 0 ? 3.5 : 0));
                Rock.Vertex(P, RockColor(P, 0.19), FVector2D(P.X / 105, P.Y / 105));
            }
            for (int32 I = 0; I < Count; ++I)
            {
                const int32 A = First + I, B = First + (I + 1) % Count;
                if (Bed == 0)
                    Rock.Indices.Append({Tip, B, A});
                else
                    Rock.Quad(A - Count, B - Count, B, A, (Rock.Vertices[A] + Rock.Vertices[B] - 2.0 * Center).GetSafeNormal2D());
            }
        }
    }

    using FloorCurve = vf::Vec3 (*)(double);

    // Keep the foot strip and handrail backing fitted. Continue the exposed rock below and above them.
    void BuildLedge(FMesh& Rock, FMesh& Steel, FloorCurve Curve, double Begin, double End, int32 Segments,
        double Wetness)
    {
        constexpr double Width[] = {-103, -87, -52, 0, 37, 55, 60, 69, 86};
        constexpr double Lift[] = {-232, -25, 1.5, 0, 0.3, 1.5, 50, 128, 246};
        constexpr int32 FirstContact = 1, LastContact = 7;
        const bool bRefine = Curve != Site::LandingCenter;
        const int32 CutSteps = bRefine ? 18 : 1;
        const int32 Across = 2 * CutSteps + LastContact - FirstContact + 1;
        const int32 Offset = Rock.Vertices.Num();
        FVector PreviousRail;
        for (int32 I = 0; I <= Segments; ++I)
        {
            const double T = Site::Mix(Begin, End, static_cast<double>(I) / Segments);
            const double Weathered = Site::Ease(Begin, Begin + 0.055, T) * (1.0 - Site::Ease(End - 0.055, End, T));
            const FVector Center = ToUnrealVector(Curve(T));
            const FVector Tangent = (ToUnrealVector(Curve(T + 0.001)) - ToUnrealVector(Curve(T - 0.001))).GetSafeNormal2D();
            const FVector Right(Tangent.Y, -Tangent.X, 0);
            const auto FittedPoint = [&](int32 Column)
            {
                const double Rough = Site::Noise(T * 19, Column * 0.76 + Wetness);
                const double Relief = Column <= 1 || Column >= 7 ? 12.0 : 1.3;
                return Center + Right * (Width[Column] + Rough * Relief * 0.52)
                    + FVector::UpVector * (Lift[Column] + Rough * Relief);
            };
            for (int32 J = 0; J < Across; ++J)
            {
                const int32 Column = J - CutSteps + FirstContact;
                const bool bBack = Column > LastContact;
                const int32 Edge = bRefine ? FMath::Clamp(Column, FirstContact, LastContact) : Column;
                FVector P = FittedPoint(Edge);
                FLinearColor Color = RockColor(P, Wetness);
                double BedUV = Column;
                if (Column != Edge)
                {
                    const double Fraction = FMath::Abs(Column - Edge) / static_cast<double>(CutSteps);
                    const int32 Outer = bBack ? LastContact + 1 : FirstContact - 1;
                    P = FMath::Lerp(P, FittedPoint(Outer), Fraction);
                    BedUV = Site::Mix(Edge, Outer, Fraction);
                    const double Run = FVector::DotProduct(P - SlotOrigin, SlotDownstream);
                    const double Bank = FVector::DotProduct(P - SlotOrigin, SlotAcross) > 0 ? 1.0 : -1.0;
                    const FFlysch Bed = SlotFlysch(Run, P.Z, Bank);
                    const double Flank = 24 * Site::Noise(T * 7.2, P.Z / 117 + Wetness * 12);
                    const double Shoulder = bBack ? 61 * Site::Ease(0.67, 1.0, Fraction) : -10 * Fraction;
                    const double Weathering = Weathered * Site::Ease(0.0, 0.30, Fraction);
                    const double Shift = Weathering * (Shoulder + Flank - 0.70 * Bed.Projection);
                    const double Setback = 57.0 - FVector::DotProduct(P - Center, Right);
                    P += Right * (bBack ? FMath::Max(Setback, Shift) : Shift);
                    Color = FMath::Lerp(RockColor(P, Wetness), Bed.Color(Wetness),
                        Site::Ease(0.0, 0.36, Fraction));
                }
                Rock.Vertex(P, Color, FVector2D(T * 7, BedUV / 5.0));
                if (I == 0 || J == 0) continue;
                const int32 K = Offset + I * Across + J;
                const FVector Facing = (bRefine && Column <= FirstContact) || Column >= 6 ? -Right : FVector::UpVector;
                Rock.Quad(K - Across - 1, K - Across, K, K - 1, Facing);
            }
            const FVector Rail = Center + Right * 56.0 + FVector::UpVector * 130.0;
            if (I > 0)
            {
                const FLinearColor Finish(0.35f, 0.37f, 0.39f);
                AddTube(Steel, PreviousRail, Rail, 0.83, Finish);
                if (I % 5 == 0)
                    AddTube(Steel, Rail, Rail + Right * 22.0 - FVector::UpVector * 5.0, 1.18, Finish);
            }
            PreviousRail = Rail;
        }
    }

    void BuildGorge(FMesh& Rock)
    {
        constexpr int32 Stations = 132, Levels = 156, ShoulderSteps = 6;
        constexpr int32 Columns = Levels + ShoulderSteps + 1;
        for (double Bank : {-1., 1.})
        {
            const int32 Offset = Rock.Vertices.Num();
            for (int32 I = 0; I <= Stations; ++I)
            {
                const double Run = Site::Mix(-536.0, 1080.0, static_cast<double>(I) / Stations);
                const double Bottom = Site::Mix(2080.0, 1230.0, Site::Ease(-25, 1050, Run));
                const double Crest = Site::Ease(83, 417, FMath::Abs(Run));
                const double Top = Site::Mix(SlotOrigin.Z - 41.0, 3055.0, Crest)
                    + Site::Mix(12.0, 71.0, Crest) * Site::Noise(Run / 140, Bank * 9.4);
                const double CrestRoll = 22.0 * Site::Ease(115, 245, FMath::Abs(Run));
                const double TopWidth = SlotHalfWidth(Run, Top, Bank, SlotFlysch(Run, Top, Bank)) + CrestRoll;
                for (int32 J = 0; J < Columns; ++J)
                {
                    const double T = FMath::Min(J / static_cast<double>(Levels), 1.0);
                    const double Shoulder = FMath::Max(0.0, (J - Levels) / static_cast<double>(ShoulderSteps));
                    const double Z = Site::Mix(Bottom - 72, Top, T)
                        + Shoulder * (Site::Mix(8.0, 36.0, Crest) + 19 * Site::Noise(Run / 79, Bank * 4.7));
                    const FFlysch Bed = SlotFlysch(Run, Z, Bank);
                    const double Width = J <= Levels ? SlotHalfWidth(Run, Z, Bank, Bed) + CrestRoll * Site::Ease(0.89, 1.0, T)
                        : TopWidth + Shoulder * (Site::Mix(46.0, 68.0, Crest) + 18 * Site::Noise(Run / 127, Bank * 6.6));
                    FVector P = SlotOrigin + SlotDownstream * Run + SlotAcross * (Bank * Width);
                    P.Z = Z;
                    const double Damp = 0.77 - 0.54 * T + 0.12 * Site::Noise(Run / 162, Z / 281 + Bank * 2.1);
                    Rock.Vertex(P, Bed.Color(Damp), FVector2D(Run / 140, Z / 145));
                    if (I == 0 || J == 0) continue;
                    const int32 K = Offset + I * Columns + J;
                    Rock.Quad(K - Columns - 1, K - Columns, K, K - 1,
                        J <= Levels ? SlotAcross * -Bank : FVector::UpVector);
                }
            }
        }
    }

    struct FBridgeBank
    {
        FVector Foot, Handlines[2], Lifeline;
    };

    FBridgeBank BuildBridgeBank(FMesh& Rock, bool bFar)
    {
        // A thick stack of beds continues below each ledge. Wrap the exposed end
        // into the slot wall so the receiver for the foot cable reads as solid rock.
        using namespace Site;
        const FloorCurve Curve = bFar ? ExitCenter : WindowCenter;
        constexpr int32 Rows = BridgeBankRows, Columns = BridgeBankColumns;
        const int32 Base = Rock.Vertices.Num();
        const double Bank = bFar ? 1.0 : -1.0;
        for (int32 Row = 0; Row <= Rows; ++Row)
        {
            for (int32 Col = 0; Col <= Columns; ++Col)
            {
                const FVector P = ToUnrealVector(BridgeBankSurface(bFar, Row, Col));
                const double Run = FVector::DotProduct(P - SlotOrigin, SlotDownstream);
                Rock.Vertex(P, SlotFlysch(Run, P.Z, Bank).Color(0.32), FVector2D(P.X / 150, P.Y / 150));
                if (Row == 0 || Col == 0) continue;
                const int32 K = Base + Row * (Columns + 1) + Col;
                Rock.Quad(K - Columns - 2, K - Columns - 1, K, K - 1, FVector::UpVector);
            }
        }

        TArray<int32> Rim;
        for (int32 Col = 0; Col <= Columns; ++Col) Rim.Add(Base + Col);
        for (int32 Row = 1; Row <= Rows; ++Row) Rim.Add(Base + Row * (Columns + 1) + Columns);
        for (int32 Col = Columns - 1; Col >= 0; --Col) Rim.Add(Base + Rows * (Columns + 1) + Col);
        for (int32 Row = Rows - 1; Row > 0; --Row) Rim.Add(Base + Row * (Columns + 1));

        const FVector Middle = ToUnrealVector(Curve(bFar ? 0.15 : 0.90));
        const double Layers[] = {7, 17, 29, 44, 60, 75, 91, 109, 127, 144, 164, 184, 206,
            229, 254, 282, 313, 351, 393, 441, 495, 550};
        const TArray<int32> SurfaceRim = Rim;
        TArray<int32> Below;
        Below.Reserve(Rim.Num());
        for (const double Drop : Layers)
        {
            Below.Reset();
            for (int32 I = 0; I < Rim.Num(); ++I)
            {
                const FVector RimPoint = Rock.Vertices[SurfaceRim[I]];
                const FVector Out = (RimPoint - Middle).GetSafeNormal2D();
                const double Run = FVector::DotProduct(RimPoint - SlotOrigin, SlotDownstream);
                const double Z = RimPoint.Z - Drop;
                const FFlysch Bed = SlotFlysch(Run, Z, Bank);
                const double Fracture = 7 * Noise(Run / 61, Z / 57 + Bank * 5.1) + 0.64 * Bed.Projection - 10;
                const FVector Face = RimPoint - FVector::UpVector * Drop + Out * (Fracture * Ease(4, 54, Drop));
                const double Across = FVector::DotProduct(Face - SlotOrigin, SlotAcross) * Bank;
                // Ease the deep skirt into solid rock independently of the shallower bed relief.
                const double BehindWall = BridgeLength * 0.5 + 88 + 235 * Ease(210, 1010, Run);
                const double Buried = FMath::Max(0.0, BehindWall - Across) * 0.80 * Ease(36, 300, Drop);
                const FVector P = Face + SlotAcross * (Bank * Buried);
                Below.Add(Rock.Vertex(P, Bed.Color(Site::Mix(0.32, 0.64, Ease(10, 290, Drop))),
                    FVector2D(I * 0.17, P.Z / 110)));
            }
            for (int32 I = 0; I < Rim.Num(); ++I)
            {
                const int32 Next = (I + 1) % Rim.Num();
                const FVector Edge = Rock.Vertices[SurfaceRim[Next]] - Rock.Vertices[SurfaceRim[I]];
                const FVector Facing = FVector::CrossProduct(Edge, FVector::UpVector) * Bank;
                Rock.Quad(Rim[I], Rim[Next], Below[Next], Below[I], Facing);
            }
            Swap(Rim, Below);
        }
        // Seat every anchor on a vertex of the same stone surface that supports the climber.
        const auto Seat = [&](int32 Row, int32 Column)
        {
            return Rock.Vertices[Base + Row * (Columns + 1) + Column];
        };
        return {Seat(2, 13), {Seat(6, 7), Seat(6, 19)}, Seat(BridgeLifelineRow, BridgeLifelineColumn)};
    }

    void AddBridgeTerminal(FMesh& Steel, const FVector& CableEnd, const FVector& Seat, double Radius)
    {
        const FLinearColor Zinc(0.45f, 0.47f, 0.48f), Clamp(0.31f, 0.34f, 0.35f);
        const FVector Up = FVector::UpVector;
        const FVector Eye = Seat + Up * Site::BridgeEyeHeight;
        const FVector TowardSpan = (CableEnd - Eye).GetSafeNormal();
        const FVector Along = TowardSpan.GetSafeNormal2D();
        constexpr double EyeRadius = 2.7;
        const FVector Thimble = Eye + TowardSpan * EyeRadius;
        AddTube(Steel, CableEnd, Thimble, Radius, Zinc, 10);
        AddTube(Steel, Thimble, Thimble + TowardSpan * 5.2, Radius + 0.58, Clamp, 8);
        AddTube(Steel, Seat - Up * 12.0, Seat + Up * 1.27, 1.10, Zinc, 10);
        AddTube(Steel, Seat - Up * 0.65, Seat + Up * 0.72, 2.42, Clamp, 8);
        for (int32 I = 0; I < 18; ++I)
        {
            const auto Loop = [&](int32 Step)
            {
                const double Turn = UE_DOUBLE_TWO_PI * Step / 18.0;
                return Eye + (Along * FMath::Cos(Turn) + Up * FMath::Sin(Turn)) * EyeRadius;
            };
            AddTube(Steel, Loop(I), Loop(I + 1), 0.88, Zinc, 8);
        }
    }

    void BuildBridge(FMesh& Steel, FMesh& Foot, const FBridgeBank (&Banks)[2])
    {
        constexpr int32 Segments = 88;
        const FLinearColor OldSteel(0.41f, 0.44f, 0.45f), Hardware(0.33f, 0.35f, 0.37f);
        const FVector Along = (ToUnrealVector(Site::BridgeFar) - ToUnrealVector(Site::BridgeNear)).GetSafeNormal2D();
        const FVector Side = ToUnrealVector(Site::BridgeRight);
        for (int32 I = 0; I < Segments; ++I)
        {
            const double A = static_cast<double>(I) / Segments, B = static_cast<double>(I + 1) / Segments;
            const FVector Start = ToUnrealVector(Site::BridgeDeck(A)), End = ToUnrealVector(Site::BridgeDeck(B));
            AddTube(Foot, Start, End, Site::BridgeFootRadius, OldSteel, 12);
            for (const double Offset : {-Site::BridgeRailOffset, Site::BridgeRailOffset})
            {
                const FVector Rail = Side * Offset + FVector::UpVector * Site::BridgeRailHeight;
                AddTube(Steel, Start + Rail, End + Rail, 0.62, OldSteel, 10);
            }
        }
        for (int32 End = 0; End < 2; ++End)
        {
            const double IntoBank = End == 0 ? -1.0 : 1.0;
            const FVector At = ToUnrealVector(Site::BridgeDeck(End));
            const FVector Up = FVector::UpVector;
            const FBridgeBank& Bank = Banks[End];
            const FVector Safety = At + Side * Site::BridgeWireOffset + Up * Site::BridgeWireHeight;
            AddBridgeTerminal(Steel, At, Bank.Foot, Site::BridgeFootRadius);
            for (int32 RailIndex = 0; RailIndex < 2; ++RailIndex)
            {
                const double Across = RailIndex == 0 ? -Site::BridgeRailOffset : Site::BridgeRailOffset;
                const FVector Rail = At + Side * Across + Up * Site::BridgeRailHeight;
                const FVector Sole = ToUnrealVector(Site::BridgeBankSurface(End != 0, 2, RailIndex == 0 ? 7 : 20));
                const FVector Cap = (RailIndex == 0 ? Rail : Safety) + Up * 1.8;
                // Carry the vertical load where the handlines turn down to their rock eyes.
                AddTube(Steel, Sole - Up * 9, Cap, 2.2, Hardware, 12);
                AddRail(Steel, Sole - Along * 5.3, Sole + Along * 5.3, Side, 4.2, 0.7, Hardware);
                for (double AlongBolt : {-3.6, 3.6})
                    for (double SideBolt : {-2.9, 2.9})
                    {
                        const FVector Bolt = Sole + Along * AlongBolt + Side * SideBolt;
                        AddTube(Steel, Bolt - Up, Bolt + Up * 1.5, 0.67, OldSteel, 6);
                    }
                const double AtHandline = (Rail.Z - Sole.Z) / (Cap.Z - Sole.Z);
                const FVector Collar = FMath::Lerp(Sole, Cap, AtHandline);
                AddTube(Steel, Collar, Rail, 1.55, Hardware, 10);
                AddTube(Steel, Rail - Along * 2.1, Rail + Along * 2.1, 1.17, Hardware, 10);
                AddBridgeTerminal(Steel, Rail, Bank.Handlines[RailIndex], 0.62);
            }
            AddBridgeTerminal(Steel, Safety, Bank.Lifeline, FFerrataCableSpan::OuterRadiusCm);
            AddTube(Steel, Safety - Along * 1.7, Safety + Along * 1.7, 1.22, Hardware, 10);
            const FVector FootPlate = At + Along * (IntoBank * 11) - FVector::UpVector * 1.7;
            AddRail(Foot, FootPlate - Along * 19, FootPlate + Along * 19, Side, 24.0, 1.4, Hardware);
        }
    }
}

FFerrataFittedCourse FerrataSorrosal::MakeCourse()
{
    FFerrataFittedCourse Stage;
    Stage.Profile = Site::MakeProfile();
    const int32 Rows = static_cast<int32>(Stage.Profile.holds.size());
    Stage.Stances.Reserve(Rows);
    Stage.RockContacts.SetNum(Rows);
    for (const vf::Hold& Hold : Stage.Profile.holds)
    {
        Stage.Stances.Add(ToUnrealVector(Site::StandingPosition(Hold)));
        if (Hold.kind == vf::HoldKind::Rock)
        {
            for (int32 Side = 0; Side < 2; ++Side)
                Stage.RockContacts[Hold.row][Side] = ToUnrealVector(Site::IsWalking(Hold.row)
                    ? Site::WalkingContact(Hold.row, Side) : Site::RockGrip(Site::WallHolds[Hold.row], Side));
        }
        else if (Site::IsLadder(Hold.row))
        {
            Stage.Hardware.Staples.Add(Hold.row, {ToUnrealVector(Hold.position), 0.0, Site::LadderRungWidth, 0.0, 0.0, false});
        }
        else
        {
            const Site::Staple Fitted = Site::FitStaple(Site::WallHolds[Hold.row]);
            Stage.Hardware.Staples.Add(Hold.row, {ToUnrealVector(Fitted.grip), Fitted.yaw, Fitted.width, Fitted.leftDepth, Fitted.rightDepth});
        }
    }
    const auto Anchors = Site::FitAnchors();
    for (std::size_t I = 0; I < Anchors.size(); ++I)
        Stage.Hardware.Anchors.Add(Site::AnchorRows[I], {ToUnrealVector(Anchors[I].cable), ToUnrealVector(Anchors[I].mount)});
    return Stage;
}

FTransform FerrataSorrosal::SectionToGeography()
{
    return FTransform(FRotator(0.0, 180.0, 0.0), FVector(0.0, 0.0, 150.0));
}

bool FerrataSorrosal::SampleFaceX(double Y, double Z, float& X)
{
    double Depth = 0.0;
    if (!Site::SampleFaceX(Y, Z, Depth)) return false;
    X = static_cast<float>(Depth);
    return true;
}

void FerrataSorrosal::BuildFace(UProceduralMeshComponent& Component)
{
    FMesh Wall;
    Wall.Vertices.Reserve(Site::Across * Site::Up);
    Wall.Indices.Reserve((Site::Across - 1) * (Site::Up - 1) * 6);
    for (int32 Row = 0; Row < Site::Up; ++Row)
    {
        for (int32 Col = 0; Col < Site::Across; ++Col)
        {
            const double Y = Site::MinY + Col * Site::GridStep, Z = Site::MinZ + Row * Site::GridStep;
            const FVector P(Site::FaceGrid()[Row * Site::Across + Col], Y, Z);
            const int32 Id = Wall.Vertex(P, RockColor(P, 0.13 + 0.24 * Site::Ease(1290, 1960, Y)), FVector2D(Y / 150, Z / 150));
            if (Row == 0 || Col == 0) continue;
            Wall.Quad(Id - Site::Across - 1, Id - 1, Id, Id - Site::Across, -FVector::ForwardVector);
        }
    }
    Wall.Finish(Component, 0, true);
}

void FerrataSorrosal::BuildStructures(UProceduralMeshComponent& Rock, UProceduralMeshComponent& Steel,
    UProceduralMeshComponent& Bridge)
{
    FMesh BoreAndBanks, Fixtures, Foot;
    BuildLadders(Fixtures);
    BuildStarterLedge(BoreAndBanks);
    BuildBore(BoreAndBanks);
    BuildLedge(BoreAndBanks, Fixtures, Site::LandingCenter, 0.0, 0.998, 78, 0.30);
    BuildLedge(BoreAndBanks, Fixtures, Site::WindowCenter, 0.002, 0.982, 106, 0.59);
    BuildLedge(BoreAndBanks, Fixtures, Site::ExitCenter, 0.012, 1.07, 69, 0.26);
    BuildGorge(BoreAndBanks);
    const FBridgeBank Banks[] = {BuildBridgeBank(BoreAndBanks, false), BuildBridgeBank(BoreAndBanks, true)};
    BuildBridge(Fixtures, Foot, Banks);
    BoreAndBanks.Finish(Rock, 0, true);
    Fixtures.Finish(Steel, 0, true);
    Foot.Finish(Bridge, 0, true);
}
