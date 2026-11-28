#include "FerrataPandillo.h"

#include "FerrataPandilloLayout.h"
#include "ProceduralMeshComponent.h"

namespace
{
    FVector Point(const vf::Vec3& P)
    {
        return FVector(P.x, P.y, P.z);
    }
}

FFerrataFittedCourse FerrataPandillo::MakeCourse()
{
    namespace Layout = vf::pandillo;
    FFerrataFittedCourse Course;
    Course.Profile = Layout::MakeProfile();
    Course.Stances.Reserve(Layout::Holds.size());
    Course.RockContacts.SetNum(Layout::Holds.size());
    for (const auto& Hold : Course.Profile.holds)
    {
        Course.Stances.Add(Point(Layout::StandingPosition(Hold)));
        const auto& Position = Layout::Holds[Hold.row];
        if (Hold.kind == vf::HoldKind::Rock)
        {
            for (int32 Side = 0; Side < 2; ++Side)
                Course.RockContacts[Hold.row][Side] = Point(Layout::RockGrip(Position, Side));
            continue;
        }
        const auto Staple = Layout::FitStaple(Position);
        Course.Hardware.Staples.Add(Hold.row,
            FFerrataStaplePlacement{Point(Staple.grip), Staple.yaw, Staple.width, Staple.leftDepth, Staple.rightDepth});
    }
    const auto Anchors = Layout::FitAnchors();
    for (std::size_t I = 0; I < Anchors.size(); ++I)
    {
        const auto& Anchor = Anchors[I];
        Course.Hardware.Anchors.Add(Layout::AnchorRows[I], FFerrataAnchorPlacement{Point(Anchor.cable), Point(Anchor.rockMount)});
    }
    return Course;
}

FTransform FerrataPandillo::SectionToGeography()
{
    return FTransform(FRotator(0, -90, 0), FVector(-900, -1250, 2050));
}

bool FerrataPandillo::SampleFaceX(double Y, double Z, float& X)
{
    double Depth = 0;
    if (!vf::pandillo::SampleFaceX(Y, Z, Depth)) return false;
    X = static_cast<float>(Depth);
    return true;
}

void FerrataPandillo::BuildFace(UProceduralMeshComponent& Mesh)
{
    namespace Layout = vf::pandillo;
    constexpr int32 Across = Layout::Across;
    constexpr int32 Up = Layout::Up;
    constexpr int32 Count = Across * Up;
    constexpr double Step = Layout::GridStep;
    const auto& Depth = Layout::FaceGrid();
    TArray<FVector> Positions, Normals;
    TArray<int32> Triangles;
    TArray<FVector2D> UV;
    TArray<FLinearColor> Colours;
    TArray<FProcMeshTangent> Tangents;
    Positions.Reserve(Count);
    Triangles.Reserve((Across - 1) * (Up - 1) * 6);
    UV.Reserve(Count);
    for (int32 Row = 0; Row < Up; ++Row)
    {
        for (int32 Col = 0; Col < Across; ++Col)
        {
            const int32 A = Row * Across + Col;
            const double Y = Layout::MinY + Col * Step;
            const double Z = Layout::MinZ + Row * Step;
            Positions.Emplace(Depth[A], Y, Z);
            // Lay the vertical coordinate along the surface so the shelf's shallow top keeps rock-scale detail.
            const double V = Row == 0 ? 0.0
                : UV[A - Across].Y + FVector::Distance(Positions[A], Positions[A - Across]) / 178.0;
            UV.Emplace(Y / 167.0, V);
            if (Row + 1 < Up && Col + 1 < Across)
                Triangles.Append({A, A + Across + 1, A + Across, A, A + 1, A + Across + 1});
        }
    }

    Normals.Reserve(Count);
    Tangents.Reserve(Count);
    Colours.Reserve(Count);
    for (int32 Row = 0; Row < Up; ++Row)
    {
        for (int32 Col = 0; Col < Across; ++Col)
        {
            const int32 A = Row * Across + Col;
            const int32 Left = Col == 0 ? A : A - 1;
            const int32 Right = Col + 1 == Across ? A : A + 1;
            const int32 Below = Row == 0 ? A : A - Across;
            const int32 Above = Row + 1 == Up ? A : A + Across;
            const FVector Along = Positions[Right] - Positions[Left];
            const FVector Rise = Positions[Above] - Positions[Below];
            const FVector Normal = FVector::CrossProduct(Rise, Along).GetSafeNormal();
            const FVector TextureTangent = (Along - Rise * ((UV[Right].Y - UV[Left].Y)
                / (UV[Above].Y - UV[Below].Y))).GetSafeNormal();
            Normals.Add(Normal);
            Tangents.Emplace(TextureTangent, true);

            const auto& P = Positions[A];
            // Red is the stone fraction in the terrain material. Grass gathers on the shelf and the return shoulder.
            const double Turf = FMath::Max(Layout::Shelf(P.Y, P.Z) * FMath::Clamp(Normal.Z, 0.0, 1.0) * 0.65,
                Layout::Shoulder(P.Y, P.Z) * (0.66 + 0.32 * Layout::RockNoise(P.Y / 87, P.Z / 76)));
            const double Light = 0.86 + 0.12 * Layout::RockNoise(P.Y / 127, (P.Z + 0.18 * P.Y) / 97);
            Colours.Emplace(1.0 - Turf, Light, 0.82, 1.0);
        }
    }
    Mesh.SetCollisionEnabled(ECollisionEnabled::QueryOnly);
    Mesh.SetCollisionResponseToAllChannels(ECR_Block);
    Mesh.CreateMeshSection_LinearColor(0, Positions, Triangles, Normals, UV, Colours, Tangents, true);
}
