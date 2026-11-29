#include "FerrataValdeonBridges.h"

#include "FerrataCoordinates.h"
#include "FerrataValdeonBridgeLayout.h"
#include "GameFramework/Actor.h"
#include "Materials/MaterialInterface.h"
#include "ProceduralMeshComponent.h"

namespace ValdeonBridgeMesh
{
    namespace Site = vf::valdeon;

    const FLinearColor Zinc(0.44f, 0.47f, 0.48f, 0.43f);
    const FLinearColor DarkZinc(0.27f, 0.30f, 0.31f, 0.53f);
    const FLinearColor WornZinc(0.51f, 0.53f, 0.53f, 0.35f);
    const FLinearColor RopeZinc(0.37f, 0.40f, 0.42f, 0.44f);

    struct FMesh
    {
        TArray<FVector> Vertices;
        TArray<int32> Indices;
        TArray<FVector> Normals;
        TArray<FVector2D> UV;
        TArray<FLinearColor> Colors;
        TArray<FProcMeshTangent> Tangents;
        TArray<float> Weights;

        int32 Vertex(const FVector& P, const FVector& N, const FVector& Tangent,
            const FVector2D& TexCoord, const FLinearColor& Color, double Weight)
        {
            Normals.Add(N);
            Tangents.Emplace(Tangent, false);
            UV.Add(TexCoord);
            Colors.Add(Color);
            Weights.Add(static_cast<float>(Weight));
            return Vertices.Add(P);
        }

        void Quad(int32 A, int32 B, int32 C, int32 D, const FVector& Facing)
        {
            const FVector Normal = FVector::CrossProduct(Vertices[C] - Vertices[A], Vertices[B] - Vertices[A]);
            if (FVector::DotProduct(Normal, Facing) < 0) Swap(B, D);
            Indices.Append({A, B, C, A, C, D});
        }

        void Face(const FVector& A, const FVector& B, const FVector& C, const FVector& D,
            const FVector& Facing, const FLinearColor& Color, double Weight)
        {
            const FVector Tangent = (B - A).GetSafeNormal();
            const int32 Index = Vertex(A, Facing, Tangent, {0, 0}, Color, Weight);
            Vertex(B, Facing, Tangent, {1, 0}, Color, Weight);
            Vertex(C, Facing, Tangent, {1, 1}, Color, Weight);
            Vertex(D, Facing, Tangent, {0, 1}, Color, Weight);
            Quad(Index, Index + 1, Index + 2, Index + 3, Facing);
        }

        void Install(UProceduralMeshComponent& Component, bool bCollision) const
        {
            Component.CreateMeshSection_LinearColor(0, Vertices, Indices, Normals, UV, Colors, Tangents, bCollision);
        }
    };

    void AddBox(FMesh& Mesh, const FVector& Center, const FVector& Axis, const FVector& Across,
        double HalfLength, double HalfWidth, double HalfHeight, const FLinearColor& Color, double Weight = 0)
    {
        const FVector Up = FVector::CrossProduct(Axis, Across).GetSafeNormal();
        const FVector U = Up * HalfHeight, X = Axis * HalfLength, Y = Across * HalfWidth;
        const FVector Top = Center + U, Bottom = Center - U;
        Mesh.Face(Top - X - Y, Top + X - Y, Top + X + Y, Top - X + Y, Up, Color, Weight);
        Mesh.Face(Bottom - X - Y, Bottom + X - Y, Bottom + X + Y, Bottom - X + Y, -Up, Color, Weight);
        Mesh.Face(Bottom + X - Y, Bottom + X + Y, Top + X + Y, Top + X - Y, Axis, Color, Weight);
        Mesh.Face(Bottom - X - Y, Bottom - X + Y, Top - X + Y, Top - X - Y, -Axis, Color, Weight);
        Mesh.Face(Bottom - X + Y, Bottom + X + Y, Top + X + Y, Top - X + Y, Across, Color, Weight);
        Mesh.Face(Bottom - X - Y, Bottom + X - Y, Top + X - Y, Top - X - Y, -Across, Color, Weight);
    }

    void AddBeam(FMesh& Mesh, const FVector& A, const FVector& B, const FVector& Across,
        double HalfWidth, double HalfDepth, const FLinearColor& Color)
    {
        const FVector Axis = (B - A).GetSafeNormal();
        const FVector Side = FVector::VectorPlaneProject(Across, Axis).GetSafeNormal();
        AddBox(Mesh, (A + B) * 0.5, Axis, Side, FVector::Distance(A, B) * 0.5, HalfWidth, HalfDepth, Color);
    }

    void AddPeakedHeader(FMesh& Mesh, const FVector& Peak, const FVector& Across, const FVector& Forward,
        double HalfSpan, double Rise)
    {
        const FVector Up = FVector::UpVector;
        const FVector Ends[] = {Peak - Across * HalfSpan - Up * Rise, Peak, Peak + Across * HalfSpan - Up * Rise};
        const FVector Depth = Forward * 4.2;
        const FVector Height = Up * (4.3 * FMath::Sqrt(1.0 + FMath::Square(Rise / HalfSpan)));
        for (int32 Half = 0; Half < 2; ++Half)
        {
            const FVector A = Ends[Half], B = Ends[Half + 1];
            const FVector Crown = FVector::CrossProduct(Forward, (B - A).GetSafeNormal());
            for (const double Side : {-1.0, 1.0})
            {
                const FVector Face = Depth * Side;
                Mesh.Face(A + Face + Height, B + Face + Height, B + Face - Height, A + Face - Height,
                    Forward * Side, WornZinc, 0);
                const FVector Edge = Height * Side;
                Mesh.Face(A - Depth + Edge, B - Depth + Edge, B + Depth + Edge, A + Depth + Edge,
                    Crown * Side, Zinc, 0);
            }
        }
        for (int32 End = 0; End <= 2; End += 2)
        {
            const FVector A = Ends[End];
            Mesh.Face(A - Depth + Height, A + Depth + Height, A + Depth - Height, A - Depth - Height,
                Across * (End == 0 ? -1 : 1), DarkZinc, 0);
        }
        for (const double Side : {-1.0, 1.0})
        {
            const FVector Plate = Peak + Forward * (4.53 * Side) - Up * 0.65;
            AddBox(Mesh, Plate, Forward, Across, 0.36, 5.7, 3.05, Zinc);
            for (const double Bolt : {-3.65, 3.65})
                AddBox(Mesh, Plate + Across * Bolt + Forward * (0.65 * Side),
                    Forward, Across, 0.32, 0.64, 0.64, WornZinc);
        }
    }

    struct FLinePoint
    {
        FVector Position;
        double Weight = 0;
    };

    void AddLine(FMesh& Mesh, TFunctionRef<FLinePoint(double)> Sample, double Radius, int32 Steps,
        int32 Sides, const FLinearColor& Color)
    {
        const int32 Base = Mesh.Vertices.Num();
        const double Length = FVector::Distance(Sample(0).Position, Sample(1).Position);
        for (int32 Step = 0; Step <= Steps; ++Step)
        {
            const double T = static_cast<double>(Step) / Steps;
            const FLinePoint P = Sample(T);
            const FVector Axis = (Sample(FMath::Min(1.0, T + 0.001)).Position
                - Sample(FMath::Max(0.0, T - 0.001)).Position).GetSafeNormal();
            FVector Across, Up;
            Axis.FindBestAxisVectors(Across, Up);
            for (int32 Side = 0; Side < Sides; ++Side)
            {
                const double Angle = UE_DOUBLE_TWO_PI * Side / Sides;
                const FVector Normal = Across * FMath::Cos(Angle) + Up * FMath::Sin(Angle);
                Mesh.Vertex(P.Position + Normal * Radius, Normal, Axis,
                    {T * Length / 35.0, static_cast<double>(Side) / Sides}, Color, P.Weight);
            }
        }
        for (int32 Step = 0; Step < Steps; ++Step)
        {
            for (int32 Side = 0; Side < Sides; ++Side)
            {
                const int32 A = Base + Step * Sides + Side;
                const int32 B = Base + Step * Sides + (Side + 1) % Sides;
                Mesh.Quad(A, B, B + Sides, A + Sides, Mesh.Normals[A] + Mesh.Normals[B]);
            }
        }
    }

    void AddPipe(FMesh& Mesh, const FLinePoint& A, const FLinePoint& B, double Radius,
        const FLinearColor& Color, int32 Sides = 6)
    {
        AddLine(Mesh, [&](double T)
        {
            return FLinePoint{FMath::Lerp(A.Position, B.Position, T), FMath::Lerp(A.Weight, B.Weight, T)};
        }, Radius, 1, Sides, Color);
    }

    void AddEye(FMesh& Mesh, const FVector& Connection, const FVector& Inward, double Radius)
    {
        const FVector Center = Connection - Inward * Radius;
        AddLine(Mesh, [&](double T)
        {
            const double Angle = T * UE_DOUBLE_TWO_PI;
            return FLinePoint{Center + Radius * (Inward * FMath::Cos(Angle) + FVector::UpVector * FMath::Sin(Angle))};
        }, 0.68, 16, 7, WornZinc);
    }

    void AddSupportedEye(FMesh& Mesh, const FVector& CableEnd, const FVector& Receiver,
        const FVector& Inward, double Radius)
    {
        AddEye(Mesh, CableEnd, Inward, Radius);
        AddPipe(Mesh, {CableEnd - Inward * (Radius * 1.85)}, {Receiver}, 1.34, Zinc, 8);
        AddPipe(Mesh, {CableEnd - Inward * 0.65}, {CableEnd + Inward * 1.65}, 1.23, DarkZinc, 8);
    }

    FVector TreadForward(int32 Index, double T)
    {
        const auto& Span = Site::Bridge(Index);
        FVector Axis = ToUnrealVector(Site::BridgeForward(Index));
        Axis.Z = (Span.far.z - Span.near.z - 4.0 * Span.deck_sag * (1.0 - 2.0 * T)) / Site::BridgeLength(Index);
        return Axis.GetSafeNormal();
    }

    void BuildTimber(FMesh& Deck)
    {
        constexpr int32 Index = 0;
        const auto& Span = Site::Bridge(Index);
        const FVector Across = ToUnrealVector(Site::BridgeAcross(Index));
        constexpr double Bevel = 0.42;
        const double Length = Span.tread_depth * 0.5, Width = Span.half_width;
        const double Levels[] = {0, -Bevel, -Span.tread_thickness + Bevel, -Span.tread_thickness};
        const double Insets[] = {Bevel, 0, 0, Bevel};
        const FVector2D Corners[] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
        for (int32 Tread = 0; Tread < Span.tread_count; ++Tread)
        {
            const double T = Site::BridgeTreadT(Index, Tread);
            const double Weight = Site::BridgeSagWeight(T);
            const FVector Center = ToUnrealVector(Site::BridgeDeck(Index, T));
            const FVector Forward = TreadForward(Index, T);
            const FVector Up = FVector::CrossProduct(Forward, Across);
            const float Seed = static_cast<float>(FMath::Frac((Tread + 1.0) * 0.61803398875));
            FVector Sample[4][4];
            for (int32 Ring = 0; Ring < 4; ++Ring)
            {
                for (int32 Corner = 0; Corner < 4; ++Corner)
                {
                    Sample[Ring][Corner] = Center + Up * Levels[Ring]
                        + Forward * (Corners[Corner].X * (Length - Insets[Ring]))
                        + Across * (Corners[Corner].Y * (Width - Insets[Ring]));
                }
            }
            const auto AddPlankFace = [&](const FVector& A, const FVector& B, const FVector& C, const FVector& D,
                const FVector& Normal)
            {
                const FVector Grain = FVector::VectorPlaneProject(Across, Normal).GetSafeNormal(UE_DOUBLE_SMALL_NUMBER, Forward);
                const auto EndGrain = static_cast<float>(FMath::Abs(FVector::DotProduct(Normal, Across)));
                const auto TopFace = static_cast<float>(FMath::Max(0.0, FVector::DotProduct(Normal, Up)));
                const FLinearColor Color(Seed, EndGrain, TopFace, 1);
                const int32 First = Deck.Vertices.Num();
                for (const FVector& V : {A, B, C, D})
                {
                    const FVector Local = V - Center;
                    const double U = FVector::DotProduct(Local, Across) / 76.0 + 0.5;
                    const double VCoord = FVector::DotProduct(Local, Forward - Up * 0.7) / 19.0 + 0.5;
                    Deck.Vertex(V, Normal, Grain, {U, VCoord}, Color, Weight);
                }
                Deck.Quad(First, First + 1, First + 2, First + 3, Normal);
            };
            AddPlankFace(Sample[0][0], Sample[0][1], Sample[0][2], Sample[0][3], Up);
            AddPlankFace(Sample[3][0], Sample[3][1], Sample[3][2], Sample[3][3], -Up);
            for (int32 Ring = 0; Ring < 3; ++Ring)
            {
                for (int32 Corner = 0; Corner < 4; ++Corner)
                {
                    const int32 Next = (Corner + 1) % 4;
                    const auto& A = Sample[Ring][Corner];
                    const auto& B = Sample[Ring][Next];
                    const auto& C = Sample[Ring + 1][Next];
                    const auto& D = Sample[Ring + 1][Corner];
                    AddPlankFace(A, B, C, D, FVector::CrossProduct(D - A, B - A).GetSafeNormal());
                }
            }
        }
    }

    void BuildGrating(FMesh& Deck)
    {
        constexpr int32 Index = 1;
        const auto& Span = Site::Bridge(Index);
        const FVector Across = ToUnrealVector(Site::BridgeAcross(Index));
        const double Length = Span.tread_depth * 0.5, Width = Span.half_width;
        const double Depth = Span.tread_thickness * 0.5;
        for (int32 Tread = 0; Tread < Span.tread_count; ++Tread)
        {
            const double T = Site::BridgeTreadT(Index, Tread);
            const double Weight = Site::BridgeSagWeight(T);
            const FVector Forward = TreadForward(Index, T);
            const FVector Up = FVector::CrossProduct(Forward, Across);
            const FVector Center = ToUnrealVector(Site::BridgeDeck(Index, T)) - Up * Depth;
            for (double Side : {-1.0, 1.0})
            {
                AddBox(Deck, Center + Across * (Side * (Width - 0.62)), Forward, Across,
                    Length, 0.62, Depth, DarkZinc, Weight);
                AddBox(Deck, Center + Forward * (Side * (Length - 0.60)), Forward, Across,
                    0.60, Width - 1.24, Depth, Zinc, Weight);
            }
            for (int32 Bearing = -4; Bearing <= 4; ++Bearing)
                AddBox(Deck, Center + Across * (5.65 * Bearing), Forward, Across,
                    Length - 1.20, 0.48, Depth, WornZinc, Weight);
            for (int32 Tie = -1; Tie <= 1; ++Tie)
                AddBox(Deck, Center + Forward * (5.1 * Tie) + Up * 0.43, Forward, Across,
                    0.37, Width - 1.24, 0.68, Zinc, Weight);
        }
    }

    double SupportOffset(int32 Index)
    {
        return Site::Bridge(Index).half_width - 6.0;
    }

    FLinePoint SupportPoint(int32 Index, double T, int32 Side)
    {
        const auto& Span = Site::Bridge(Index);
        const FVector Deck = ToUnrealVector(Site::BridgeDeck(Index, T, Side * SupportOffset(Index)));
        return {Deck - FVector::UpVector * (Span.tread_thickness + 0.73), Site::BridgeSagWeight(T)};
    }

    FLinePoint RailPoint(int32 Index, double T, int32 Side)
    {
        return {ToUnrealVector(Site::BridgeRail(Index, T, Side)), Site::BridgeRailDeflectionRatio * Site::BridgeSagWeight(T)};
    }

    void BuildSuspension(FMesh& Mesh, int32 Index)
    {
        const auto& Span = Site::Bridge(Index);
        const bool bTimber = Index == 0;
        const FVector Across = ToUnrealVector(Site::BridgeAcross(Index));
        const int32 Steps = Span.tread_count + 8;
        for (const int32 Side : {-1, 1})
        {
            AddLine(Mesh, [&](double T) { return SupportPoint(Index, T, Side); }, bTimber ? 0.96 : 0.74, Steps, 8, RopeZinc);
            AddLine(Mesh, [&](double T) { return RailPoint(Index, T, Side); }, bTimber ? 0.86 : 0.67, Steps, 8, RopeZinc);
            const int32 Spacing = bTimber ? 3 : 2;
            for (int32 Tread = 1; Tread < Span.tread_count; Tread += Spacing)
            {
                const double T = Site::BridgeTreadT(Index, Tread);
                const FLinePoint Bottom = SupportPoint(Index, T, Side);
                const double HalfStay = (bTimber ? 0.97 : 0.74) / Span.tread_count;
                const FLinePoint Left = RailPoint(Index, FMath::Max(0.0, T - HalfStay), Side);
                const FLinePoint Right = RailPoint(Index, FMath::Min(1.0, T + HalfStay), Side);
                AddPipe(Mesh, Bottom, Left, bTimber ? 0.33 : 0.26, DarkZinc);
                AddPipe(Mesh, Bottom, Right, bTimber ? 0.33 : 0.26, DarkZinc);
            }
            for (int32 Tread = 0; Tread < Span.tread_count; ++Tread)
            {
                const double T = Site::BridgeTreadT(Index, Tread);
                const FLinePoint Bottom = SupportPoint(Index, T, Side);
                const FVector Axis = TreadForward(Index, T);
                AddBox(Mesh, Bottom.Position, Axis, Across, bTimber ? 2.0 : 1.45,
                    bTimber ? 1.65 : 1.30, 0.89, DarkZinc, Bottom.Weight);
                if (bTimber)
                {
                    const FVector Head = ToUnrealVector(Site::BridgeDeck(Index, T, Side * SupportOffset(Index)));
                    AddPipe(Mesh, {Head - FVector::UpVector * 0.18, Bottom.Weight},
                        {Head + FVector::UpVector * 0.13, Bottom.Weight}, 0.58, WornZinc, 8);
                }
            }
        }
    }

    void BuildPortals(FMesh& Mesh, int32 Index)
    {
        const bool bTimber = Index == 0;
        const FVector Across = ToUnrealVector(Site::BridgeAcross(Index));
        const FVector Forward = ToUnrealVector(Site::BridgeForward(Index));
        const FVector Up = FVector::UpVector;
        const double CoveredWidth = bTimber ? 67.0 : Site::Bridge(Index).rail_offset;
        for (const double T : {0.0, 1.0})
        {
            const FVector Inward = Forward * (T == 0 ? 1 : -1);
            const FVector Deck = ToUnrealVector(Site::BridgeDeck(Index, T));
            const FVector Safety = ToUnrealVector(Site::BridgeSafety(Index, T));
            const double SillDepth = Site::Bridge(Index).tread_thickness + 0.73;
            const FVector Sill = Deck - Inward * 7.0 - Up * SillDepth;
            AddBox(Mesh, Sill, Forward, Across, 4.0, CoveredWidth + 4.1, 2.7, DarkZinc);
            for (const int32 Side : {-1, 1})
            {
                const FVector Foot = Deck + Across * (CoveredWidth * Side) - Inward * 7.0;
                const double Height = bTimber ? 174.0 : (Side > 0 ? 154.0 : 114.0);
                const FVector Top = Foot + Up * Height;
                AddBeam(Mesh, Foot - Up * 18.0, Top, Across, bTimber ? 4.5 : 3.9, 4.2, Zinc);
                AddBox(Mesh, Foot - Up * 2.8, Forward, Across, 12, 10.2, 1.15, DarkZinc);
                for (const double Front : {-5.0, 5.0})
                    for (const double SideOfPlate : {-7.2, 7.2})
                    {
                        const FVector Bolt = Foot + Forward * Front + Across * SideOfPlate - Up * 1.65;
                        AddPipe(Mesh, {Bolt - Up * 12.0}, {Bolt}, 0.53, Zinc, 8);
                        AddBox(Mesh, Bolt + Up * 0.38, Forward, Across, 0.85, 0.85, 0.42, WornZinc);
                    }
                if (bTimber)
                    AddBox(Mesh, Top - Up * 1.45, Forward, Across, 4.35, 4.9, 3.55, Zinc);
                if (!bTimber && Side > 0)
                    AddBeam(Mesh, Top, Safety - Inward * 7.0, Forward, 3.15, 2.9, WornZinc);

                const FVector Rail = RailPoint(Index, T, Side).Position;
                const FVector RailReceiver = Foot + Up * (Rail.Z - Deck.Z);
                AddSupportedEye(Mesh, Rail, RailReceiver, Inward, 2.6);
                const FVector Base = SupportPoint(Index, T, Side).Position;
                AddSupportedEye(Mesh, Base, Sill + Across * (SupportOffset(Index) * Side), Inward, 2.3);
            }
            if (bTimber)
            {
                AddPeakedHeader(Mesh, Safety - Inward * 7.0 + Up * 7.0, Across, Forward, CoveredWidth, 31.0);
                AddPipe(Mesh, {Safety - Inward * 7.0}, {Safety - Inward * 7.0 + Up * 4.0}, 1.62, WornZinc, 8);
            }
            AddSupportedEye(Mesh, Safety, Safety - Inward * 7.0, Inward, 3.0);
        }
    }

    UProceduralMeshComponent* Install(AActor& Owner, const TCHAR* Name, UMaterialInterface& Material,
        const FMesh& Mesh, bool bCollision)
    {
        auto* Component = NewObject<UProceduralMeshComponent>(&Owner, FName(Name));
        Component->SetupAttachment(Owner.GetRootComponent());
        Component->SetMobility(EComponentMobility::Movable);
        Component->SetCanEverAffectNavigation(false);
        Component->SetMaterial(0, &Material);
        Component->bUseComplexAsSimpleCollision = bCollision;
        Component->SetCollisionEnabled(bCollision ? ECollisionEnabled::QueryOnly : ECollisionEnabled::NoCollision);
        if (bCollision)
            Component->SetCollisionResponseToAllChannels(ECR_Block);
        Mesh.Install(*Component, bCollision);
        Owner.AddInstanceComponent(Component);
        Component->RegisterComponent();
        return Component;
    }

    void Displace(UProceduralMeshComponent& Component, const TArray<FVector>& Rest, const TArray<float>& Weights,
        TArray<FVector>& Scratch, double Displacement)
    {
        Scratch.SetNumUninitialized(Rest.Num());
        for (int32 I = 0; I < Rest.Num(); ++I)
        {
            Scratch[I] = Rest[I];
            Scratch[I].Z -= Weights[I] * Displacement;
        }
        Component.UpdateMeshSection_LinearColor(0, Scratch, {}, {}, {}, {});
    }
}

bool FerrataValdeonBridges::Build(AActor& Owner, UMaterialInterface& SteelMaterial, FSpan (&Spans)[2])
{
    namespace Geometry = ValdeonBridgeMesh;
    if (Spans[0].Deck && Spans[1].Deck) return true;
    auto* TimberMaterial = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Materials/M_ValdeonBridgeTimber.M_ValdeonBridgeTimber"));
    if (!TimberMaterial || !Owner.GetRootComponent()) return false;

    const TCHAR* DeckNames[] = {TEXT("ValdeonTimberBridge"), TEXT("ValdeonGratingBridge")};
    const TCHAR* SuspensionNames[] = {TEXT("ValdeonTimberSuspension"), TEXT("ValdeonGratingSuspension")};
    Geometry::FMesh Portals;
    for (int32 Index = 0; Index < 2; ++Index)
    {
        Geometry::FMesh Deck, Suspension;
        if (Index == 0)
            Geometry::BuildTimber(Deck);
        else
            Geometry::BuildGrating(Deck);
        Geometry::BuildSuspension(Suspension, Index);
        Geometry::BuildPortals(Portals, Index);

        FSpan& Span = Spans[Index];
        Span.Index = Index;
        Span.Deck = Geometry::Install(Owner, DeckNames[Index], Index == 0 ? *TimberMaterial : SteelMaterial, Deck, true);
        Span.Suspension = Geometry::Install(Owner, SuspensionNames[Index], SteelMaterial, Suspension, false);
        Span.DeckRest = MoveTemp(Deck.Vertices);
        Span.SuspensionRest = MoveTemp(Suspension.Vertices);
        Span.DeckWeights = MoveTemp(Deck.Weights);
        Span.SuspensionWeights = MoveTemp(Suspension.Weights);
    }
    Geometry::Install(Owner, TEXT("ValdeonBridgePortals"), SteelMaterial, Portals, false);
    return true;
}

double FerrataValdeonBridges::SetDeflection(FSpan& Span, double DisplacementCm)
{
    if (!Span.Deck || !Span.Suspension || !FMath::IsFinite(DisplacementCm)) return Span.DeflectionCm;
    const double Displacement = vf::valdeon::BridgeDeflection(Span.Index, DisplacementCm);
    if (FMath::Abs(Span.DeflectionCm - Displacement) < 0.08 && Displacement != 0) return Span.DeflectionCm;
    if (Span.DeflectionCm == Displacement) return Displacement;

    ValdeonBridgeMesh::Displace(*Span.Deck, Span.DeckRest, Span.DeckWeights, Span.Scratch, Displacement);
    ValdeonBridgeMesh::Displace(*Span.Suspension, Span.SuspensionRest, Span.SuspensionWeights, Span.Scratch, Displacement);
    Span.DeflectionCm = Displacement;
    return Displacement;
}
