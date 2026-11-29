#include "FerrataPawn.h"
#include "FerrataCarabiner.h"
#include "FerrataCoordinates.h"
#include "FerrataClimberArms.h"
#include "FerrataEnvironment.h"
#include "FerrataHarness.h"
#include "FerrataPandillo.h"
#include "FerrataScannedCliff.h"
#include "FerrataSocueva.h"
#include "FerrataSocuevaLayout.h"
#include "FerrataPenarruscos.h"
#include "FerrataPenarruscosLayout.h"
#include "FerrataSorrosal.h"
#include "FerrataSorrosalLayout.h"
#include "FerrataSorrosalWater.h"
#include "FerrataValdeon.h"
#include "FerrataValdeonLayout.h"
#include "FerrataProgress.h"
#include "FerrataPlaytest.h"
#include "Camera/CameraComponent.h"
#include "Components/AudioComponent.h"
#include "Components/InputComponent.h"
#include "Components/SpotLightComponent.h"
#include "ProceduralMeshComponent.h"
#include "Materials/MaterialInterface.h"
#include "Sound/SoundWaveProcedural.h"
#include "Kismet/GameplayStatics.h"
#include "Kismet/KismetSystemLibrary.h"
#include "GameFramework/PlayerController.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Misc/CommandLine.h"
#include "Misc/PackageName.h"
#include "Misc/Parse.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "Rendering/SkeletalMeshRenderData.h"

namespace
{
const FVector ClimbingEyeOffset(-70, 0, 24);
const FVector EyeToFeet(0, 0, 150+ClimbingEyeOffset.Z);
constexpr double HarnessForward = 40 + UFerrataHarness::OutletForwardCm;
constexpr double HarnessBelowHold = 50;
constexpr double HarnessSide = 3;
constexpr double HarnessClearance = 10;
constexpr float BaseViewFov=78;
constexpr float GearViewFov = 68;

bool GearRayHitsTriangle(const FVector& From, const FVector& To, const FBox& Range,
    const FVector& A, const FVector& B, const FVector& C, bool bTwoSided = true)
{
    for (int32 Axis = 0; Axis < 3; ++Axis)
    {
        if (FMath::Max3(A[Axis], B[Axis], C[Axis]) < Range.Min[Axis]
            || FMath::Min3(A[Axis], B[Axis], C[Axis]) > Range.Max[Axis]) return false;
    }
    FVector Hit, Normal;
    return FMath::SegmentTriangleIntersection(From, To, A, B, C, Hit, Normal)
        && (bTwoSided || FVector::DotProduct(Normal, To - From) < 0);
}

bool GearRayHitsClothes(UProceduralMeshComponent* Mesh, const FVector& Start, const FVector& End)
{
    if (!Mesh || !Mesh->IsVisible()) return false;
    const FTransform& Frame = Mesh->GetComponentTransform();
    const FVector From = Frame.InverseTransformPosition(Start);
    const FVector To = Frame.InverseTransformPosition(End);
    const FBox Range = FBox(From, From) + To;
    for (int32 SectionIndex = 0; SectionIndex < Mesh->GetNumSections(); ++SectionIndex)
    {
        const FProcMeshSection* Section = Mesh->GetProcMeshSection(SectionIndex);
        if (!Section || !Section->bSectionVisible
            || !FMath::LineBoxIntersection(Section->SectionLocalBox, From, To, To - From)) continue;
        const auto& Vertices = Section->ProcVertexBuffer;
        const auto& Indices = Section->ProcIndexBuffer;
        for (int32 I = 0; I < Indices.Num(); I += 3)
        {
            if (GearRayHitsTriangle(From, To, Range, Vertices[Indices[I]].Position,
                Vertices[Indices[I+1]].Position, Vertices[Indices[I+2]].Position)) return true;
        }
    }
    return false;
}

struct FGearArmSurface
{
    bool Read(UFerrataClimberArms& Arms)
    {
        const FSkeletalMeshRenderData* Data = Arms.GetSkeletalMeshRenderData();
        FSkinWeightVertexBuffer* Weights = Arms.GetSkinWeightBuffer(0);
        if (!Arms.IsVisible() || Arms.IsFirstPersonRelevant() || !Data || Data->LODRenderData.Num() != 1
            || !Weights || !Weights->GetNeedsCPUAccess() || !Weights->GetDataVertexBuffer()->GetWeightData()
            || (Weights->GetVariableBonesPerVertex() && !Weights->GetLookupVertexBuffer()->GetLookupData())) return false;
        const FSkeletalMeshLODRenderData& LOD = Data->LODRenderData[0];
        Indices = LOD.MultiSizeIndexContainer.GetIndexBuffer();
        if (!Indices || !Indices->GetNeedsCPUAccess() || Indices->GetResourceDataSize() == 0
            || !LOD.StaticVertexBuffers.PositionVertexBuffer.GetVertexData()
            || Weights->GetNumVertices() != LOD.GetNumVertices()) return false;
        for (const FSkelMeshRenderSection& Section : LOD.RenderSections)
        {
            if (Section.bDisabled || !Arms.IsMaterialSectionShown(Section.MaterialIndex, 0)) continue;
            const UMaterialInterface* Material = Arms.GetMaterial(Section.MaterialIndex);
            if (!Material || Material->GetBlendMode() != BLEND_Opaque || Section.ClothingData.IsValid()) return false;
            Sections.Add({Section.BaseIndex, Section.BaseIndex + 3 * Section.NumTriangles, Material->IsTwoSided()});
        }
        Frame = Arms.GetComponentTransform();
        TArray<FMatrix44f> Matrices;
        // The live sleeve can occlude the clip independently of the procedural clothes.
        Arms.GetCurrentRefToLocalMatrices(Matrices, 0);
        USkinnedMeshComponent::ComputeSkinnedPositions(&Arms, Vertices, Matrices, LOD, *Weights);
        return !Sections.IsEmpty() && !Vertices.IsEmpty();
    }

    bool Blocks(const FVector& Start, const FVector& End) const
    {
        const FVector From = Frame.InverseTransformPosition(Start);
        const FVector To = Frame.InverseTransformPosition(End);
        const FBox Range = FBox(From, From) + To;
        for (const FSection& Section : Sections)
        {
            for (uint32 I = Section.First; I < Section.End; I += 3)
            {
                if (GearRayHitsTriangle(From, To, Range, FVector(Vertices[Indices->Get(I)]),
                    FVector(Vertices[Indices->Get(I+1)]), FVector(Vertices[Indices->Get(I+2)]), Section.bTwoSided)) return true;
            }
        }
        return false;
    }

private:
    struct FSection { uint32 First, End; bool bTwoSided; };
    const FRawStaticIndexBuffer16or32Interface* Indices = nullptr;
    TArray<FSection, TInlineAllocator<4>> Sections;
    TArray<FVector3f> Vertices;
    FTransform Frame;
};

vf::AttemptCondition ConditionForAttempt(int32 Course)
{
    using Condition = vf::AttemptCondition;
    FString Scenario;
    if (FParse::Value(FCommandLine::Get(), TEXT("VFAutoPlay="), Scenario))
    {
        if (Scenario.Equals(TEXT("wind"), ESearchCase::IgnoreCase)) return Condition::Wind;
        if (Scenario.Equals(TEXT("rockfall"), ESearchCase::IgnoreCase)) return Condition::Rockfall;
        if (Scenario.Equals(TEXT("insects"), ESearchCase::IgnoreCase)) return Condition::Insects;
        if (Scenario.Equals(TEXT("wet"), ESearchCase::IgnoreCase)) return Condition::Wet;
        if (Course == FerrataCourses::Sorrosal && Scenario.Equals(TEXT("sorrosal-section"), ESearchCase::IgnoreCase)
            && FParse::Param(FCommandLine::Get(), TEXT("VFSorrosalWet"))) return Condition::Wet;
        if (Scenario.Equals(TEXT("tremor"), ESearchCase::IgnoreCase)) return Condition::Tremor;
        if (Course == FerrataCourses::Sorrosal && (Scenario.Equals(TEXT("sorrosal"), ESearchCase::IgnoreCase)
            || Scenario.Equals(TEXT("valdeon"), ESearchCase::IgnoreCase)
            || Scenario.Equals(TEXT("campaign"), ESearchCase::IgnoreCase))) return Condition::Wind;
        if ((Course == FerrataCourses::Valdeon && Scenario.Equals(TEXT("valdeon-falls"), ESearchCase::IgnoreCase))
            || (Course == FerrataCourses::Socueva && Scenario.Equals(TEXT("socueva-wet"), ESearchCase::IgnoreCase))
            || (Course == FerrataCourses::Penarruscos && Scenario.Equals(TEXT("penarruscos-wet"), ESearchCase::IgnoreCase)))
            return Condition::Wet;
        return Condition::Calm;
    }
    return vf::ClimbSimulation::SelectCondition(static_cast<std::uint32_t>(FMath::Rand()));
}

enum class EGearProfile { Round, Basket, Webbing };
enum ECarabinerSection : int32
{
    BasketSection, GateEndsSection, ThumbPadSection, LinkagesSection, CaptiveEyeSection, RivetsSection, HingeSupportSection
};
constexpr int32 GearTubeSides = 10;

void Tube(UProceduralMeshComponent* Mesh, const TArray<FVector>& Points, float Radius, int32 Section = 0,
          EGearProfile Profile = EGearProfile::Round)
{
    if (Points.Num() < 2) return;
    constexpr int32 Sides = GearTubeSides;
    const int32 VertexCount=Points.Num()*Sides;
    const FProcMeshSection* Existing=Mesh->GetProcMeshSection(Section);
    const bool bUpdate=Existing && Existing->ProcVertexBuffer.Num()==VertexCount;
    TArray<FVector> Vertices, Normals;
    TArray<int32> Indices;
    TArray<FVector2D> UV;
    TArray<FProcMeshTangent> Tangents;
    Vertices.Reserve(VertexCount);
    Normals.Reserve(VertexCount);
    UV.Reserve(VertexCount);
    Tangents.Reserve(VertexCount);
    if (!bUpdate) Indices.Reserve((Points.Num()-1)*Sides*6);
    float Length = 0;
    FVector U = FVector::ZeroVector;
    if (Profile == EGearProfile::Basket) U = FVector::ForwardVector;
    if (Profile == EGearProfile::Webbing) U = FVector::RightVector;
    for (int32 I = 0; I < Points.Num(); ++I)
    {
        const FVector Tangent=(Points[FMath::Min(I+1,Points.Num()-1)]-Points[FMath::Max(0,I-1)]).GetSafeNormal(UE_SMALL_NUMBER,FVector::UpVector);
        U=(U-FVector::DotProduct(U,Tangent)*Tangent).GetSafeNormal();
        if (U.IsNearlyZero()) U=FVector::CrossProduct(Tangent,FMath::Abs(Tangent.Z)>0.9?FVector::RightVector:FVector::UpVector).GetSafeNormal();
        const FVector V = FVector::CrossProduct(Tangent, U).GetSafeNormal();
        if (I > 0) Length += FVector::Distance(Points[I], Points[I-1]);
        const bool bBasket = Profile == EGearProfile::Basket && Section == BasketSection;
        const double Shoulder = bBasket ? FMath::SmoothStep(0.0, 5.0, static_cast<double>(I))
            * (1.0 - FMath::SmoothStep(16.0, 21.0, static_cast<double>(I))) : 0.0;
        for (int32 J = 0; J < Sides; ++J)
        {
            const float Angle = UE_TWO_PI * J / Sides;
            const double Cos = FMath::Cos(Angle), Sin = FMath::Sin(Angle);
            double Width = 1.0, Depth = 1.0;
            if (Profile == EGearProfile::Basket) Width = 0.82 + 0.17 * Shoulder;
            // Flare the outside face and keep the inward bearing surface at the cable.
            if (bBasket && Sin > 0.0) Depth += 0.58 * Shoulder;
            if (Profile == EGearProfile::Webbing) Depth = 0.39;
            const FVector CrossSection = U * (Cos * Width) + V * (Sin * Depth);
            Vertices.Add(Points[I] + CrossSection * Radius);
            Normals.Add((U * (Cos / Width) + V * (Sin / Depth)).GetSafeNormal());
            UV.Add(FVector2D(static_cast<float>(J)/Sides, Length/12));
            Tangents.Add(FProcMeshTangent(Tangent,false));
            if (!bUpdate && I + 1 < Points.Num())
            {
                const int32 A=I*Sides+J, B=I*Sides+(J+1)%Sides;
                Indices.Append({A,A+Sides,B,B,A+Sides,B+Sides});
            }
        }
    }
    if (!bUpdate && Profile == EGearProfile::Basket)
    {
        const int32 End = VertexCount - Sides;
        for (int32 J = 1; J < Sides - 1; ++J)
            Indices.Append({0,J,J+1,End,End+J+1,End+J});
    }
    if (bUpdate) Mesh->UpdateMeshSection_LinearColor(Section,Vertices,Normals,UV,{},Tangents);
    else Mesh->CreateMeshSection_LinearColor(Section,Vertices,Indices,Normals,UV,{},Tangents,false);
}

struct FCarabinerMesh
{
    TArray<FVector> Vertices, Normals;
    TArray<int32> Indices;

    void Quad(const FVector& A, const FVector& B, const FVector& C, const FVector& D, const FVector& Out)
    {
        const int32 Base = Vertices.Num();
        const FVector Normal = FVector::CrossProduct(C - A, B - A).GetSafeNormal();
        const bool bOutward = FVector::DotProduct(Normal, Out) > 0.0;
        const FVector Facing = bOutward ? Normal : -Normal;
        Vertices.Append({A, B, C, D});
        Normals.Append({Facing, Facing, Facing, Facing});
        if (bOutward) Indices.Append({Base,Base+1,Base+2,Base,Base+2,Base+3});
        else Indices.Append({Base,Base+2,Base+1,Base,Base+3,Base+2});
    }

    void AppendPose(const FCarabinerMesh& Part, const FVector& Pivot, double Degrees)
    {
        const int32 Base = Vertices.Num();
        const FQuat Turn(FVector::ForwardVector, FMath::DegreesToRadians(Degrees));
        for (const FVector& Point : Part.Vertices) Vertices.Add(Pivot + Turn.RotateVector(Point - Pivot));
        for (const FVector& Normal : Part.Normals) Normals.Add(Turn.RotateVector(Normal));
        for (int32 Index : Part.Indices) Indices.Add(Base + Index);
    }

    void Submit(UProceduralMeshComponent* Mesh, ECarabinerSection Section) const
    {
        const FProcMeshSection* Existing = Mesh->GetProcMeshSection(Section);
        if (Existing && Existing->ProcVertexBuffer.Num() == Vertices.Num())
            Mesh->UpdateMeshSection_LinearColor(Section, Vertices, Normals, {}, {}, {});
        else
            Mesh->CreateMeshSection_LinearColor(Section, Vertices, Indices, Normals, {}, {}, {}, false);
    }
};

TArray<FVector> RoundedContour(TConstArrayView<FVector> Corners)
{
    TArray<FVector> Contour;
    const int32 Count = Corners.Num();
    for (int32 I = 0; I < Count; ++I)
    {
        const FVector& Corner = Corners[I];
        const FVector Start = FMath::Lerp(Corner, Corners[(I+Count-1)%Count], 0.23);
        const FVector End = FMath::Lerp(Corner, Corners[(I+1)%Count], 0.23);
        for (double T : {0.0, 0.25, 0.5, 0.75, 1.0})
            Contour.Add(FMath::Lerp(FMath::Lerp(Start, Corner, T), FMath::Lerp(Corner, End, T), T));
    }
    return Contour;
}

FCarabinerMesh PerforatedPlate(TConstArrayView<FVector> OuterCorners, TConstArrayView<FVector> HoleCorners,
                             double Bevel, TFunctionRef<double(const FVector&)> HalfDepth)
{
    FCarabinerMesh Plate;
    const TArray<FVector> Outer = RoundedContour(OuterCorners);
    const TArray<FVector> Hole = RoundedContour(HoleCorners);
    const auto Inset = [Bevel](const FVector& Point, const FVector& Toward) {
        return Point + (Toward - Point).GetSafeNormal() * Bevel;
    };
    const auto Edge = [&](const FVector& Point, double Sign) {
        return Point + FVector::ForwardVector * (Sign * (HalfDepth(Point) - Bevel));
    };
    const auto FacePoint = [&](const FVector& Point, double Sign) {
        return Point + FVector::ForwardVector * (Sign * HalfDepth(Point));
    };
    for (int32 I = 0; I < Outer.Num(); ++I)
    {
        const int32 J = (I + 1) % Outer.Num();
        const FVector Away = (Outer[I] + Outer[J] - Hole[I] - Hole[J]).GetSafeNormal();
        Plate.Quad(Edge(Outer[I], -1.0), Edge(Outer[J], -1.0), Edge(Outer[J], 1.0), Edge(Outer[I], 1.0), Away);
        Plate.Quad(Edge(Hole[I], -1.0), Edge(Hole[J], -1.0), Edge(Hole[J], 1.0), Edge(Hole[I], 1.0), -Away);
        for (double Sign : {-1.0, 1.0})
        {
            const FVector Face = FVector::ForwardVector * Sign;
            const FVector A = FacePoint(Inset(Outer[I], Hole[I]), Sign);
            const FVector B = FacePoint(Inset(Outer[J], Hole[J]), Sign);
            const FVector C = FacePoint(Inset(Hole[J], Outer[J]), Sign);
            const FVector D = FacePoint(Inset(Hole[I], Outer[I]), Sign);
            Plate.Quad(A, B, C, D, Face);
            Plate.Quad(Edge(Outer[I], Sign), Edge(Outer[J], Sign), B, A, Away + Face);
            Plate.Quad(Edge(Hole[I], Sign), Edge(Hole[J], Sign), C, D, -Away + Face);
        }
    }
    return Plate;
}

const FVector ReleasePivot(0, -2.03, -5.10);
constexpr double GateHalfDepth = 0.34;

double ReleaseLeverHalfDepth(const FVector& Point)
{
    // Recess the upper inner face where the index finger wraps the spine.
    const double Relief = FMath::SmoothStep(-2.55, -1.90, Point.Y) * FMath::SmoothStep(-3.84, -3.42, Point.Z);
    return FMath::Lerp(0.59, 0.20, Relief);
}

struct FCarabinerLinkages
{
    FCarabinerMesh Ends, GateFrame, Release, GateRivets, ReleaseRivets;

    FCarabinerLinkages()
    {
        const auto Gate = FerrataCarabiner::GetGate(0.0);
        const FVector Axis = (Gate.Tip - Gate.Hinge).GetSafeNormal();
        const FVector Across = FVector::CrossProduct(Axis, FVector::ForwardVector);
        // The closure probe reads the centers of these two machined end faces.
        for (int32 End = 0; End < 2; ++End)
        {
            const FVector Center = End == 0 ? Gate.Hinge : Gate.Tip;
            for (int32 I = 0; I < GearTubeSides; ++I)
            {
                const double Angle = UE_TWO_PI * I / GearTubeSides;
                Ends.Vertices.Add(Center + FVector::ForwardVector * (GateHalfDepth * FMath::Cos(Angle))
                    + Across * (0.40 * FMath::Sin(Angle)));
                Ends.Normals.Add(End == 0 ? -Axis : Axis);
            }
            const int32 Base = End * GearTubeSides;
            for (int32 I = 1; I < GearTubeSides - 1; ++I)
            {
                if (End == 0) Ends.Indices.Append({Base, Base+I, Base+I+1});
                else Ends.Indices.Append({Base, Base+I+1, Base+I});
            }
        }

        // A continuous tapered plate, with slots through the metal on either side of the thumb pad.
        struct FStation
        {
            double Along;
            double Edges[4];
            bool bSlot = false;
        };
        const FStation Stations[] = {
            {0.000, {-0.40, -0.11, 0.11, 0.40}},
            {0.064, {-0.54, -0.13, 0.10, 0.43}, true},
            {0.086, {-0.64, -0.28, 0.20, 0.45}, true},
            {0.149, {-0.76, -0.29, 0.21, 0.46}, true},
            {0.170, {-0.80, -0.17, 0.09, 0.48}},
            {0.202, {-0.86, -0.21, 0.11, 0.51}, true},
            {0.226, {-0.90, -0.40, 0.22, 0.53}, true},
            {0.304, {-0.83, -0.40, 0.23, 0.55}, true},
            {0.327, {-0.76, -0.24, 0.13, 0.57}},
            {0.386, {-0.70, -0.15, 0.13, 0.56}},
            {0.576, {-0.62, -0.12, 0.12, 0.51}},
            {0.705, {-0.47, -0.12, 0.12, 0.45}},
            {0.725, {-0.42, -0.11, 0.12, 0.44}, true},
            {0.744, {-0.40, -0.24, 0.23, 0.43}, true},
            {0.808, {-0.39, -0.23, 0.22, 0.42}, true},
            {0.827, {-0.39, -0.13, 0.12, 0.42}},
            {0.861, {-0.38, -0.10, 0.10, 0.42}, true},
            {0.880, {-0.38, -0.20, 0.23, 0.42}, true},
            {0.935, {-0.40, -0.16, 0.21, 0.41}, true},
            {0.953, {-0.40, -0.08, 0.13, 0.41}},
            {1.000, {-0.40, -0.11, 0.11, 0.40}}
        };
        const auto Point = [&](int32 Row, int32 Column, double Depth) {
            const FStation& Station = Stations[Row];
            return FMath::Lerp(Gate.Hinge, Gate.Tip, Station.Along) + Across * Station.Edges[Column]
                + FVector::ForwardVector * Depth;
        };
        const auto Wall = [&](int32 RowA, int32 ColA, int32 RowB, int32 ColB, const FVector& Normal) {
            GateFrame.Quad(Point(RowA, ColA, -GateHalfDepth), Point(RowB, ColB, -GateHalfDepth),
                Point(RowB, ColB, GateHalfDepth), Point(RowA, ColA, GateHalfDepth), Normal);
        };
        for (int32 Row = 0; Row + 1 < UE_ARRAY_COUNT(Stations); ++Row)
        {
            const bool bSlot = Stations[Row].bSlot;
            for (int32 Col = 0; Col < 3; ++Col)
            {
                if (bSlot && Col == 1) continue;
                for (double Sign : {-1.0, 1.0})
                {
                    const double Depth = Sign * GateHalfDepth;
                    GateFrame.Quad(Point(Row, Col, Depth), Point(Row+1, Col, Depth),
                        Point(Row+1, Col+1, Depth), Point(Row, Col+1, Depth), FVector::ForwardVector * Sign);
                }
            }
            Wall(Row, 0, Row+1, 0, -Across);
            Wall(Row, 3, Row+1, 3, Across);
            if (bSlot)
            {
                Wall(Row, 1, Row+1, 1, Across);
                Wall(Row, 2, Row+1, 2, -Across);
            }
            if (bSlot != Stations[Row+1].bSlot)
                Wall(Row+1, 1, Row+1, 2, bSlot ? -Axis : Axis);
        }

        const FVector LeverOuter[] = {FVector(0,-2.26,-5.45), FVector(0,-3.63,-0.61),
            FVector(0,-2.85,-1.51), FVector(0,-1.04,-2.95), FVector(0,-1.78,-3.59), FVector(0,-1.70,-5.20)};
        const FVector LeverHole[] = {FVector(0,-2.35,-4.01), FVector(0,-2.87,-2.21),
            FVector(0,-2.60,-2.28), FVector(0,-1.78,-2.94), FVector(0,-2.08,-3.19), FVector(0,-2.23,-3.81)};
        Release = PerforatedPlate(LeverOuter, LeverHole, 0.08, ReleaseLeverHalfDepth);

        const auto Rivet = [](FCarabinerMesh& Part, const FVector& Center, double Depth, double Radius) {
            for (double Sign : {-1.0, 1.0})
            {
                const FVector Face = FVector::ForwardVector * Sign;
                const FVector Cap = Center + Face * Depth;
                for (int32 I = 0; I < 10; ++I)
                {
                    const double A = UE_TWO_PI * I / 10, B = UE_TWO_PI * (I+1) / 10;
                    const FVector P(0, FMath::Cos(A), FMath::Sin(A)), Q(0, FMath::Cos(B), FMath::Sin(B));
                    Part.Quad(Cap + P*Radius*0.78, Cap + Q*Radius*0.78,
                        Cap + Q*Radius*0.50, Cap + P*Radius*0.50, Face);
                    const FVector Shoulder = Cap - Face * 0.09;
                    Part.Quad(Shoulder + P*Radius, Shoulder + Q*Radius,
                        Cap + Q*Radius*0.78, Cap + P*Radius*0.78, Face + P + Q);
                    const int32 Base = Part.Vertices.Num();
                    Part.Vertices.Append({Cap,Cap + P*Radius*0.50,Cap + Q*Radius*0.50});
                    Part.Normals.Append({Face,Face,Face});
                    if (Sign > 0.0) Part.Indices.Append({Base,Base+2,Base+1});
                    else Part.Indices.Append({Base,Base+1,Base+2});
                }
            }
        };
        Rivet(GateRivets, Gate.Hinge + Axis * 0.22 - Across * 0.07, 0.40, 0.20);
        Rivet(ReleaseRivets, ReleasePivot, 0.65, 0.19);
        const FVector UpperReleaseRivet(0, -1.61, -2.99);
        Rivet(ReleaseRivets, UpperReleaseRivet, ReleaseLeverHalfDepth(UpperReleaseRivet) + 0.06, 0.20);
    }
};

void PoseCarabinerGate(UProceduralMeshComponent* Mesh, double OpenDegrees)
{
    static const FCarabinerLinkages Parts;
    const auto Gate = FerrataCarabiner::GetGate(OpenDegrees);
    const FProcMeshSection* Existing = Mesh->GetProcMeshSection(GateEndsSection);
    if (Existing && Existing->ProcVertexBuffer.Num() == 2 * GearTubeSides
        && Existing->ProcVertexBuffer[GearTubeSides].Position.Equals(Gate.Tip + FVector(GateHalfDepth,0,0), 1.e-8))
        return;
    FCarabinerMesh Ends, Linkages, Rivets;
    const double ReleaseDegrees = -OpenDegrees * 0.24;
    Ends.AppendPose(Parts.Ends, Gate.Hinge, OpenDegrees);
    Linkages.AppendPose(Parts.GateFrame, Gate.Hinge, OpenDegrees);
    Linkages.AppendPose(Parts.Release, ReleasePivot, ReleaseDegrees);
    Rivets.AppendPose(Parts.GateRivets, Gate.Hinge, OpenDegrees);
    Rivets.AppendPose(Parts.ReleaseRivets, ReleasePivot, ReleaseDegrees);
    Ends.Submit(Mesh, GateEndsSection);
    Tube(Mesh, {Gate.SleeveStart, Gate.SleeveEnd}, FerrataCarabiner::SleeveRadius, ThumbPadSection);
    Linkages.Submit(Mesh, LinkagesSection);
    Rivets.Submit(Mesh, RivetsSection);
}

void MakeCarabiner(UProceduralMeshComponent* Mesh)
{
    TArray<FVector> Basket;
    for (int32 I = 0; I <= 24; ++I) Basket.Add(FerrataCarabiner::BodyPoint(I));
    Tube(Mesh, Basket, FerrataCarabiner::BodyRadius, BasketSection, EGearProfile::Basket);
    Tube(Mesh, {FerrataCarabiner::BodyPoint(36), FerrataCarabiner::BodyPoint(37), FerrataCarabiner::BodyPoint(38)},
        FerrataCarabiner::BodyRadius, HingeSupportSection, EGearProfile::Basket);
    const FVector EyeOuter[] = {FVector(0,-2.00,-3.24), FVector(0,2.44,-3.25), FVector(0,2.16,-5.20),
        FVector(0,1.38,-6.29), FVector(0,-1.29,-6.29), FVector(0,-1.90,-5.39)};
    const FVector EyeHole[] = {FVector(0,-1.04,-3.90), FVector(0,1.04,-3.90), FVector(0,1.12,-4.88),
        FVector(0,0.85,-5.53), FVector(0,-0.84,-5.53), FVector(0,-1.15,-4.93)};
    PerforatedPlate(EyeOuter, EyeHole, 0.13, [](const FVector& Point) {
        // Fit the upper cheeks under the fingers and keep the lower webbing bearing full width.
        return FMath::Lerp(0.46, 0.17, FMath::SmoothStep(-5.45, -4.72, Point.Z));
    }).Submit(Mesh, CaptiveEyeSection);
    PoseCarabinerGate(Mesh, 0);
}

FTransform CarryToGate(const FTransform& From, const FTransform& To, const FVector& WirePoint, const FVector& Axis,
                       double T, bool bFromHand)
{
    // Turn the closed clip outside its full radius before presenting the open gate.
    const FVector A = From.GetLocation() - WirePoint, B = To.GetLocation() - WirePoint;
    const FVector RadialA = FVector::VectorPlaneProject(A, Axis), RadialB = FVector::VectorPlaneProject(B, Axis);
    const double RadiusA = RadialA.Size(), RadiusB = RadialB.Size();
    const FVector OutB = RadialB.GetSafeNormal();
    const FVector OutA = RadialA.GetSafeNormal(UE_SMALL_NUMBER, OutB);
    const double TurningRadius = bFromHand ? 18.0 : 9.0;
    const double SafeA = FMath::Max(RadiusA, TurningRadius), SafeB = FMath::Max(RadiusB, TurningRadius);
    const double AlongA = FVector::DotProduct(A, Axis), AlongB = FVector::DotProduct(B, Axis);
    if (T < 0.2)
    {
        const double Radius = FMath::Lerp(RadiusA, SafeA, FMath::SmoothStep(0., 0.2, T));
        return FTransform(From.GetRotation(), WirePoint + Axis * AlongA + OutA * Radius);
    }
    if (T > 0.8)
    {
        const double Radius = FMath::Lerp(SafeB, RadiusB, FMath::SmoothStep(0.8, 1., T));
        return FTransform(To.GetRotation(), WirePoint + Axis * AlongB + OutB * Radius);
    }
    const double Blend = FMath::SmoothStep(0.2, 0.8, T);
    const double Turn = FMath::Atan2(FVector::DotProduct(FVector::CrossProduct(OutA, OutB), Axis), FVector::DotProduct(OutA, OutB));
    const FVector Radial = FQuat(Axis, Turn * Blend).RotateVector(OutA) * FMath::Lerp(SafeA, SafeB, Blend);
    const FVector Origin = WirePoint + Axis * FMath::Lerp(AlongA, AlongB, Blend) + Radial;
    return FTransform(FQuat::Slerp(From.GetRotation(), To.GetRotation(), Blend).GetNormalized(), Origin);
}

FVector ClipHandArc(const FTransform& Clip, int32 Side, double SpineClearance)
{
    // The hands approach from opposite faces and curve around the spine above the tether.
    return Clip.TransformVectorNoScale(FVector(Side == 0 ? -15.0 : 15.0, -SpineClearance, 7.0));
}

float SeatedWireGrip(const FTransform& Clip, const FVector& Tangent, int32 Hand)
{
    FVector Wire = Clip.InverseTransformVectorNoScale(Tangent).GetSafeNormal();
    if (Wire.X < 0) Wire = -Wire;
    const double TiltTowardFingers = Wire.Z * (Hand == 0 ? 1.0 : -1.0);
    return static_cast<float>(FMath::SmoothStep(0.37, 0.62, TiltTowardFingers));
}

FVector FollowClipHandArc(const FVector& From, const FVector& To, const FVector& Arc, double Blend, double ArcBlend,
                          const FVector& IntoWall, const AFerrataEnvironment* Environment,
                          const FVector& ExtraClearance = FVector::ZeroVector)
{
    const double ArcWeight = FMath::Sin(UE_DOUBLE_PI * ArcBlend);
    const FVector Offset = Arc * ArcWeight + ExtraClearance;
    const FVector Target = FMath::Lerp(From, To, Blend) + Offset;
    const double WallwardOffset = FVector::DotProduct(Offset, IntoWall);
    if (WallwardOffset <= UE_DOUBLE_KINDA_SMALL_NUMBER) return Target;

    // Preserve room for the glove and the small clearance adjustments around the hardware.
    constexpr double PalmClearance = 8.0;
    double FaceDistance;
    const double AvailableOffset = Environment && Environment->SampleClimbingSurface(Target, IntoWall, FaceDistance)
        ? FMath::Max(0.0, WallwardOffset + FaceDistance - PalmClearance)
        : 5.0 * ArcWeight;
    return Target - IntoWall * FMath::Max(0.0, WallwardOffset - AvailableOffset);
}


}

AFerrataPawn::AFerrataPawn()
{
    PrimaryActorTick.bCanEverTick = true;
    AutoPossessPlayer = EAutoReceiveInput::Player0;
    EnvironmentClass = AFerrataEnvironment::StaticClass();
    RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
    Camera = CreateDefaultSubobject<UCameraComponent>(TEXT("ClimberCamera"));
    Camera->SetupAttachment(RootComponent);
    Camera->SetFieldOfView(BaseViewFov);
    // RouteView computes a horizontal FOV for the current viewport aspect.
    Camera->bOverrideAspectRatioAxisConstraint = true;
    Camera->SetAspectRatioAxisConstraint(EAspectRatioAxisConstraint::AspectRatio_MaintainXFOV);
    Camera->SetRelativeLocation(ClimbingEyeOffset);
    TunnelLamp = CreateDefaultSubobject<USpotLightComponent>(TEXT("TunnelHeadlamp"));
    TunnelLamp->SetupAttachment(Camera);
    TunnelLamp->SetRelativeLocation(FVector(7, 0, 8));
    TunnelLamp->SetMobility(EComponentMobility::Movable);
    TunnelLamp->SetIntensityUnits(ELightUnits::Lumens);
    TunnelLamp->SetIntensity(0);
    TunnelLamp->SetAttenuationRadius(620);
    TunnelLamp->SetInnerConeAngle(11);
    TunnelLamp->SetOuterConeAngle(24);
    TunnelLamp->SetLightColor(FLinearColor(1.0f, 0.985f, 0.945f));
    TunnelLamp->SetVisibility(false);
    ClimberArms = CreateDefaultSubobject<UFerrataClimberArms>(TEXT("ClimberArms"));
    ClimberArms->SetupAttachment(RootComponent);
    Harness = CreateDefaultSubobject<UFerrataHarness>(TEXT("ClimberHarness"));
    Harness->SetupAttachment(RootComponent);
    for(int32 I=0;I<2;++I)
    {
        auto* ClipMesh = CreateDefaultSubobject<UProceduralMeshComponent>(*FString::Printf(TEXT("Carabiner%d"),I));
        ClipMesh->SetupAttachment(RootComponent);
        ClipMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Gear.Add(ClipMesh);
        auto* Rope = CreateDefaultSubobject<UProceduralMeshComponent>(*FString::Printf(TEXT("Lanyard%d"),I));
        Rope->SetupAttachment(RootComponent);
        Rope->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Tethers.Add(Rope);
    }
    WindAudio = CreateDefaultSubobject<UAudioComponent>(TEXT("WindAudio"));
    WindAudio->SetupAttachment(RootComponent);
    WindAudio->bAutoActivate = false;
}

void AFerrataPawn::BeginPlay()
{
    Super::BeginPlay();
    FString TestScenario;
    bPlaytest=FParse::Value(FCommandLine::Get(),TEXT("VFAutoPlay="),TestScenario);
    const FString Level = UGameplayStatics::GetCurrentLevelName(this);
    for (int32 Index = 0; Index < FerrataCourses::Count; ++Index)
    {
        const TCHAR* Path = FerrataCourses::Get(Index).MapPath;
        if (Path && Level == FPackageName::GetShortName(Path)) ActiveCourse = Index;
    }
    SelectedCourse = ActiveCourse;
    if (UGameInstance* Instance = GetGameInstance()) Progress = Instance->GetSubsystem<UFerrataProgress>();
    RefreshProgress();
    bCourseReady = BuildCourse();
    if(auto* PC=Cast<APlayerController>(GetController()))
    {
        PC->SetInputMode(FInputModeGameOnly());
        PC->bShowMouseCursor=false;
    }
    CameraPosition = ClimbingEyeOffset;
    CreateGear();
    WindWave = NewObject<USoundWaveProcedural>(this);
    WindWave->SetSampleRate(24000);
    WindWave->NumChannels = 1;
    WindWave->Duration = INDEFINITELY_LOOPING_DURATION;
    WindWave->bLooping = false;
    WindWave->SoundGroup = SOUNDGROUP_Effects;
    WindAudio->SetSound(WindWave);
    WindAudio->SetVolumeMultiplier(0.f);
    InitializeAmbience();
    TickSound();
    WindAudio->Play();
    if (bCourseReady && GetWorld()->URL.HasOption(TEXT("VFEnterCourse")) && Progress && Progress->CanEnter(ActiveCourse))
        StartClimb();
    if(bPlaytest) GetWorld()->SpawnActor<AFerrataPlaytest>();
}

void AFerrataPawn::RefreshProgress()
{
    bCamalenoCompleted = Progress && Progress->IsCompleted(FerrataCourses::Camaleno);
    BestSeconds = Progress ? Progress->GetBestSeconds(ActiveCourse) : 0.f;
}

bool AFerrataPawn::BuildCourse()
{
    if (ActiveCourse != FerrataCourses::Camaleno)
    {
        FFerrataFittedCourse Course;
        FTransform SectionToGeography;
        switch (ActiveCourse)
        {
        case FerrataCourses::Pandillo:
            Course = FerrataPandillo::MakeCourse();
            SectionToGeography = FerrataPandillo::SectionToGeography();
            break;
        case FerrataCourses::Sorrosal:
            Course = FerrataSorrosal::MakeCourse();
            SectionToGeography = FerrataSorrosal::SectionToGeography();
            break;
        case FerrataCourses::Valdeon:
            Course = FerrataValdeon::MakeCourse();
            SectionToGeography = FerrataValdeon::SectionToGeography();
            break;
        case FerrataCourses::Socueva:
            Course = FerrataSocueva::MakeCourse();
            SectionToGeography = FerrataSocueva::SectionToGeography();
            break;
        case FerrataCourses::Penarruscos:
            Course = FerrataPenarruscos::MakeCourse();
            SectionToGeography = FerrataPenarruscos::SectionToGeography();
            break;
        default:
            return false;
        }
        if (!Climb.SetCourse(MoveTemp(Course.Profile)))
        {
            UE_LOG(LogTemp, Error, TEXT("%s course failed route validation"), FerrataCourses::Get(ActiveCourse).Title);
            return false;
        }
        FittedHardware = MoveTemp(Course.Hardware);
        FittedStances = MoveTemp(Course.Stances);
        RockGripContacts = MoveTemp(Course.RockContacts);
        Environment = GetWorld()->SpawnActorDeferred<AFerrataEnvironment>(EnvironmentClass, FTransform::Identity, this);
        if (Environment)
        {
            Environment->ConfigureFittedCourse(ActiveCourse, SectionToGeography);
            Environment->FinishSpawning(FTransform::Identity);
        }
    }
    else
    {
        FitCamalenoCliff();
        Environment = GetWorld()->SpawnActor<AFerrataEnvironment>(EnvironmentClass);
    }
    if (!Environment) return false;
    if (ActiveCourse != FerrataCourses::Camaleno && !Environment->IsFittedSceneReady())
    {
        UE_LOG(LogTemp, Error, TEXT("%s fitted scene failed to load"), FerrataCourses::Get(ActiveCourse).Title);
        return false;
    }

    TArray<FVector> Positions;
    TArray<int32> Kinds, Anchors;
    for (const auto& Hold : Climb.Route())
    {
        Positions.Add(ToUnrealVector(Hold.position));
        Kinds.Add(static_cast<int32>(Hold.kind));
    }
    for (const int32 Index : Climb.Anchors()) Anchors.Add(Index);
    TArray<double> SpanSag;
    for (const double Sag : Climb.AnchorSag()) SpanSag.Add(Sag);
    Environment->BuildPlacedRoute(Positions, Kinds, Anchors, FittedHardware.Staples.IsEmpty() ? nullptr : &FittedHardware, SpanSag);
    return true;
}

void AFerrataPawn::FitCamalenoCliff()
{
    ScannedCliff=GetWorld()->SpawnActor<AFerrataScannedCliff>();
    RockGripContacts.SetNum(Climb.Route().size());
    if (ScannedCliff)
    {
        AFerrataScannedCliff* Cliff=ScannedCliff.Get();
        if (Cliff->IsAvailable())
        {
            int32 Fitted = 0;
            int32 NaturalContacts=0;
            for (const auto& Hold : Climb.Route())
            {
                float Nearest = TNumericLimits<float>::Max();
                bool bCovered = true;
                // Both feet of each rung, plus the adjacent cable, must clear the real surface.
                for (const double OffsetY : {-23.0, 23.0, AFerrataEnvironment::CableOffset().Y})
                {
                    float SurfaceX = 0;
                    if (!Cliff->SampleRockX(Hold.position.y + OffsetY, Hold.position.z, SurfaceX))
                    {
                        bCovered = false;
                        break;
                    }
                    Nearest = FMath::Min(Nearest, SurfaceX);
                }
                if (bCovered && Climb.SetHoldDepth(Hold.row, Nearest - 45.f)) ++Fitted;
                if (Hold.kind==vf::HoldKind::Rock)
                    for (int32 Side=0; Side<2; ++Side)
                    {
                        const double Y=Hold.position.y+(Side==0?-11.0:11.0);
                        float SurfaceX=0;
                        if (Cliff->SampleRockX(Y,Hold.position.z,SurfaceX))
                        {
                            RockGripContacts[Hold.row][Side]=FVector(SurfaceX-2.5,Y,Hold.position.z);
                            ++NaturalContacts;
                        }
                        else
                        {
                            RockGripContacts[Hold.row][Side]=FVector(Hold.position.x+38,Y,Hold.position.z);
                            UE_LOG(LogTemp,Warning,TEXT("Natural grip %d side %d missed scanned rock"),Hold.row,Side);
                        }
                    }
            }
            ensureMsgf(Fitted == static_cast<int32>(Climb.Route().size()),
                TEXT("Scanned cliff only covers %d of %d route holds"), Fitted, static_cast<int32>(Climb.Route().size()));
            UE_LOG(LogTemp, Display, TEXT("VIA FERRATA: fitted %d route points and %d natural palm contacts to scanned cliff"), Fitted,NaturalContacts);
            ApplyHardwarePlacement();
        }
    }
}

void AFerrataPawn::SetupPlayerInputComponent(UInputComponent* Input)
{
    Super::SetupPlayerInputComponent(Input);
    Input->BindAction(TEXT("ClimbUp"),IE_Pressed,this,&AFerrataPawn::BeginForwardInput);
    Input->BindAction(TEXT("ClimbUp"),IE_Released,this,&AFerrataPawn::EndForwardInput);
    Input->BindAction(TEXT("ClimbDown"),IE_Pressed,this,&AFerrataPawn::BeginBackwardInput);
    Input->BindAction(TEXT("ClimbDown"),IE_Released,this,&AFerrataPawn::EndBackwardInput);
    Input->BindAction(TEXT("ClimbLeft"),IE_Pressed,this,&AFerrataPawn::MoveLeft);
    Input->BindAction(TEXT("ClimbRight"),IE_Pressed,this,&AFerrataPawn::MoveRight);
    Input->BindAction(TEXT("ClipLeft"),IE_Pressed,this,&AFerrataPawn::ToggleLeftClip);
    Input->BindAction(TEXT("ClipRight"),IE_Pressed,this,&AFerrataPawn::ToggleRightClip);
    Input->BindAction(TEXT("Brace"),IE_Pressed,this,&AFerrataPawn::Brace);
    Input->BindAction(TEXT("Recover"),IE_Pressed,this,&AFerrataPawn::Recover);
    Input->BindAction(TEXT("Release"),IE_Pressed,this,&AFerrataPawn::ReleaseHold);
    Input->BindAction(TEXT("Restart"),IE_Pressed,this,&AFerrataPawn::Confirm);
    Input->BindAction(TEXT("Menu"),IE_Pressed,this,&AFerrataPawn::Back);
    Input->BindAction(TEXT("QuitGame"),IE_Pressed,this,&AFerrataPawn::QuitFromMenu);
    Input->BindAction(TEXT("InspectGear"),IE_Pressed,this,&AFerrataPawn::InspectGear);
    Input->BindAction(TEXT("ViewVista"),IE_Pressed,this,&AFerrataPawn::ViewVista);
    Input->BindAxis(TEXT("LookYaw"),this,&AFerrataPawn::LookHorizontal);
    Input->BindAxis(TEXT("LookPitch"),this,&AFerrataPawn::LookVertical);
    Input->BindAxis(TEXT("LookYawRate"),this,&AFerrataPawn::LookStickHorizontal);
    Input->BindAxis(TEXT("LookPitchRate"),this,&AFerrataPawn::LookStickVertical);
}

void AFerrataPawn::MoveUp()
{
    if (Screen == EFerrataScreen::Courses)
    {
        SelectedCourse = (SelectedCourse + FerrataCourses::Count - 1) % FerrataCourses::Count;
        MenuMessage.Reset();
    }
    else
    {
        const vf::MoveDirection Direction = IsWalkingSection() ? Climb.NextDirection(1) : vf::MoveDirection{1, 0};
        Move(Direction.vertical, Direction.lateral);
    }
}
void AFerrataPawn::BeginForwardInput()
{
    HeldWalkDirection = 1;
    WalkRepeatSeconds = .35f;
    MoveUp();
}

void AFerrataPawn::EndForwardInput()
{
    if (HeldWalkDirection > 0) HeldWalkDirection = 0;
}

void AFerrataPawn::BeginBackwardInput()
{
    HeldWalkDirection = -1;
    WalkRepeatSeconds = .35f;
    MoveDown();
}

void AFerrataPawn::EndBackwardInput()
{
    if (HeldWalkDirection < 0) HeldWalkDirection = 0;
}

void AFerrataPawn::MoveDown()
{
    if (Screen == EFerrataScreen::Courses)
    {
        SelectedCourse = (SelectedCourse + 1) % FerrataCourses::Count;
        MenuMessage.Reset();
    }
    else
    {
        const vf::MoveDirection Direction = IsWalkingSection() ? Climb.NextDirection(-1) : vf::MoveDirection{-1, 0};
        Move(Direction.vertical, Direction.lateral);
    }
}
void AFerrataPawn::MoveLeft() { Move(0,-1); }
void AFerrataPawn::MoveRight() { Move(0,1); }
void AFerrataPawn::Move(int Vertical,int Lateral)
{
    const auto& Previous = Climb.State();
    const int32 PreviousRow = Previous.row;
    const int32 PreviousLean = Previous.lean;
    const bool bReclipping = ClipTransfer.Hand != INDEX_NONE && ClipTransfer.bAttaching
        && !ClipTransfer.bCommitted && ClipTransfer.Phase == EClipPhase::Carry;
    // Hold the stance briefly while the wire is passing through the gate.
    if (bReclipping && ClipTransfer.Time >= ClipTransfer.ApproachSeconds) return;
    if(Screen==EFerrataScreen::Climbing && Climb.Step(Vertical,Lateral))
    {
        StepAnimation=1;
        if(bInspectGear)
        {
            bInspectGear=false;
            bFollowRouteView=true;
        }
        const auto& State=Climb.State();
        if (bReclipping && (State.row != PreviousRow || State.lean != PreviousLean))
        {
            // The closed clip stays in the glove. Recompute its wire approach from the new stance.
            const int32 Hand = ClipTransfer.Hand;
            AbortClipTransfer();
            if (State.phase == vf::ClimbPhase::Climbing) QueuedClips.Insert(Hand, 0);
        }
        if(State.row!=PreviousRow) BeginHandReach(*Climb.GetHold(State.row));
        if(bFollowRouteView) FocusRoute();
    }
}
void AFerrataPawn::ToggleLeftClip() { Clip(0); }
void AFerrataPawn::ToggleRightClip() { Clip(1); }
FTransform AFerrataPawn::GetClipWorldPose(int32 Index) const
{
    return Gear[FMath::Clamp(Index,0,1)]->GetComponentTransform();
}
bool AFerrataPawn::IsClipTransferPending(int32 Side) const
{
    return Side >= 0 && (ClipTransfer.Hand == Side || QueuedClips.Contains(Side));
}

bool AFerrataPawn::IsClipInHand(int32 Side) const
{
    return Side >= 0 && Side < 2 && Climb.State().clips[Side] < 0
        && (HeldClips[Side].IsSet() || (ClipTransfer.Hand == Side && ClipTransfer.Phase == EClipPhase::Carry));
}

int32 AFerrataPawn::GetClipTransferSpan(int32 Side) const
{
    return Side >= 0 && ClipTransfer.Hand == Side ? ClipTransfer.Span : INDEX_NONE;
}

void AFerrataPawn::Clip(int Index)
{
    if (Screen == EFerrataScreen::Climbing && Climb.State().phase == vf::ClimbPhase::Climbing && QueuedClips.Num() < 4)
        QueuedClips.Add(Index);
}

void AFerrataPawn::StartQueuedClip()
{
    if (ClipTransfer.Hand != INDEX_NONE || QueuedClips.IsEmpty()) return;
    const int32 Hand = QueuedClips[0];
    const int32 ReachingHand = HandReachPhase == 1 ? HandReachLead : HandReachPhase == 2 ? 1 - HandReachLead : INDEX_NONE;
    if (ReachingHand == 1 - Hand) return;
    // Let the held clip pull clear of the departing span and supporting webbing before reversing direction.
    constexpr float HeldClearanceSeconds = 0.20f;
    if (HeldClips[Hand].IsSet()
        && (ClipGateAngles[Hand] > KINDA_SMALL_NUMBER || HeldClips[Hand]->ElapsedSeconds < HeldClearanceSeconds)) return;

    QueuedClips.RemoveAt(0);
    const auto& State = Climb.State();
    const bool bAttaching = State.clips[Hand] < 0;
    const int32 Span = bAttaching ? State.clipTargetSegment : State.clips[Hand];
    if (!Environment || !Environment->GetCableSpan(Span) || !Climb.CanCommitClip(Hand, bAttaching ? Span : -1)) return;
    ClipTransfer.Hand = Hand;
    ClipTransfer.Span = Span;
    ClipTransfer.bAttaching = bAttaching;
    ClipTransfer.HandStart = HandPoseTargets[Hand];
}

void AFerrataPawn::AbortClipTransfer()
{
    const int32 Hand = ClipTransfer.Hand;
    if (Hand != INDEX_NONE && ClipTransfer.Phase == EClipPhase::Carry && Climb.State().clips[Hand] < 0)
    {
        const FTransform Pose = GetClipWorldPose(Hand);
        const bool bDetached = Environment && !ClipTransfer.bAttaching;
        if (bDetached)
            Lanyards[Hand].ReleaseHook(Pose, GetHarnessPin(Hand), FVector::ZeroVector,
                Environment->GetCableSpan(ClipTransfer.Span - 1), Environment->GetCableSpan(ClipTransfer.Span + 1));
        if (Climb.State().phase != vf::ClimbPhase::Dead)
            HoldDetachedClip(Hand, Pose, ClipGateAngles[Hand]);
    }
    ClipTransfer = {};
}

void AFerrataPawn::HoldDetachedClip(int32 Hand, const FTransform& Pose, float GateAngle)
{
    const FTransform Body(BodyFacing, CameraPosition);
    HeldClips[Hand] = FHeldClip{Pose.GetRelativeTransform(Body), 0.f, GateAngle};
}

FTransform AFerrataPawn::PoseHeldClip(int32 Hand, float Dt)
{
    FHeldClip& Held = HeldClips[Hand].GetValue();
    // Draw the clip toward the chest, with each hand outside its own harness pin.
    const FVector RestPosition(29.0, Hand == 0 ? -32.0 : 32.0, -50.0);
    const FVector Travel = RestPosition - Held.InitialBodyPose.GetLocation();
    const float SettleSeconds = static_cast<float>(FMath::Clamp(0.27 + Travel.Size() / 280.0, 0.4, 0.68));
    Held.ElapsedSeconds = FMath::Min(Held.ElapsedSeconds + FMath::Min(Dt, 1.f / 30.f), SettleSeconds);
    const double Settle = FMath::SmoothStep(0.f, SettleSeconds, Held.ElapsedSeconds);
    // Continue clearing the gate side of the wire before retracting the forearm.
    const double ArcCm = FMath::Clamp(0.21 * Travel.Size(), 6.0, 16.0) * FMath::Sin(UE_DOUBLE_PI * Settle);
    const FVector Arc = Held.InitialBodyPose.TransformVectorNoScale(FVector(0, -ArcCm, 0));
    // Lift over the neighboring cable before resting the clip against the chest.
    const double LiftCm = 9.0 * FMath::Sin(UE_DOUBLE_PI * Settle) * FMath::SmoothStep(0.32, 0.62, Settle);
    const FTransform Body(BodyFacing, CameraPosition);
    FVector Location = Body.TransformPosition(Held.InitialBodyPose.GetLocation() + Travel * Settle + Arc + FVector(0, 0, LiftCm));
    double WallDistance;
    const FVector IntoWall = BodyFacing.GetForwardVector();
    constexpr double WallClearanceCm = 14.0;
    if (Environment && Environment->SampleClimbingSurface(Location, IntoWall, WallDistance))
        Location -= IntoWall * (FMath::SmoothStep(0.f, 0.12f, Held.ElapsedSeconds)
            * FMath::Max(0.0, WallClearanceCm - WallDistance));
    ClipGateAngles[Hand] = Held.InitialGateDegrees * (1.f - FMath::SmoothStep(0.13f, 0.25f, Held.ElapsedSeconds));
    return FTransform(BodyFacing * Held.InitialBodyPose.GetRotation(), Location);
}
void AFerrataPawn::Brace() { if(Screen==EFerrataScreen::Climbing) Climb.Brace(); }
void AFerrataPawn::Recover()
{
    if(Screen==EFerrataScreen::Climbing && Climb.Recover() && bFollowRouteView) FocusRoute();
}
void AFerrataPawn::ReleaseHold() { if(Screen==EFerrataScreen::Climbing) Climb.ForceFall(); }
void AFerrataPawn::Confirm()
{
    if (bCourseTravelPending) return;
    if(Screen==EFerrataScreen::Region) Screen=EFerrataScreen::Courses;
    else if(Screen==EFerrataScreen::Courses)
    {
        const TCHAR* Map = FerrataCourses::Get(SelectedCourse).MapPath;
        if (!Map) MenuMessage = TEXT("This course is in development.");
        else if (!Progress || !Progress->CanEnter(SelectedCourse))
            MenuMessage = FString::Printf(TEXT("Finish %s to unlock %s."), FerrataCourses::Get(SelectedCourse - 1).Title,
                FerrataCourses::Get(SelectedCourse).Title);
        else if (SelectedCourse == ActiveCourse) StartClimb();
        else if (FPackageName::DoesPackageExist(Map))
        {
            bCourseTravelPending = true;
            UGameplayStatics::OpenLevel(this, FName(Map), true, TEXT("VFEnterCourse"));
        }
        else MenuMessage = TEXT("This course map is missing from the build.");
    }
    else if(Screen==EFerrataScreen::Paused) Screen=EFerrataScreen::Climbing;
    else if(Screen==EFerrataScreen::Result) StartClimb();
}
void AFerrataPawn::Back()
{
    if(Screen==EFerrataScreen::Climbing) Screen=EFerrataScreen::Paused;
    else if(Screen==EFerrataScreen::Paused || Screen==EFerrataScreen::Result) { Screen=EFerrataScreen::Courses; MenuMessage.Empty(); }
    else if(Screen==EFerrataScreen::Courses) Screen=EFerrataScreen::Region;
}

void AFerrataPawn::QuitFromMenu()
{
    if (Screen != EFerrataScreen::Climbing)
        UKismetSystemLibrary::QuitGame(this, Cast<APlayerController>(GetController()), EQuitPreference::Quit, false);
}

void AFerrataPawn::StartClimb()
{
    if (!bCourseReady) { MenuMessage = TEXT("The climbing environment could not be loaded."); return; }
    Climb.Restart(ConditionForAttempt(ActiveCourse));
    Screen=EFerrataScreen::Climbing;
    ClimbSeconds=0;
    PendingStickLook=FVector2D::ZeroVector;
    bBlendLookPreset=false;
    bRecordedCompletion=false;
    bRockfallVisualTriggered=false;
    if (Environment) Environment->ResetRockfall();
    bInspectGear=false; bViewVista=false;
    PreviousPhase=vf::ClimbPhase::Climbing;
    TraverseLean=0;
    HeadPeek=FVector::ZeroVector;
    BodyFacing = FacingAt(0);
    HeldWalkDirection = 0;
    CameraPosition = EyeForHold(*Climb.GetHold(0));
    if (!FittedStances.IsEmpty()) CameraPosition = KeepHarnessClear(CameraPosition);
    FocusRoute(false);
    Camera->SetWorldLocationAndRotation(CameraPosition, FRotator(LookPitch, LookYaw, 0));
    ResetHandReach(*Climb.GetHold(0));
    ClimberArms->ResetCamalenoFooting();
    HandAnimationPhase=vf::ClimbPhase::Climbing;
    ClipTransfer = {};
    QueuedClips.Reset();
    for (TOptional<FHeldClip>& Held : HeldClips) Held.Reset();
    for (int32 Side = 0; Side < 2; ++Side)
    {
        Lanyards[Side].Reset();
        RenderedTetherPoints[Side].Reset();
    }
    StepAnimation=FaceTuck=0;
    MenuMessage.Empty();
    UpdateGear(0);
}
void AFerrataPawn::LookHorizontal(float Value)
{
    if((!bPlaytest || bReplayLookInput) && Screen==EFerrataScreen::Climbing && !FMath::IsNearlyZero(Value))
    {
        if(bBlendLookPreset || bInspectGear) { LookYaw=Camera->GetComponentRotation().Yaw; LookPitch=FMath::Clamp(Camera->GetComponentRotation().Pitch+12.f*FaceTuck,-80.f,80.f); }
        bBlendLookPreset=false; bInspectGear=false; bViewVista=false;
        bFollowRouteView=false;
        const float UnboundedYaw = LookYaw + Value * LookSensitivity;
        LookYaw = ActiveCourse >= FerrataCourses::Valdeon ? FMath::UnwindDegrees(UnboundedYaw)
            : FMath::Clamp(UnboundedYaw, -165.0f, 165.0f);
    }
}
void AFerrataPawn::SetLookPreset(float Yaw,float Pitch)
{
    LookYaw=Yaw; LookPitch=Pitch;
    bBlendLookPreset=true;
}

FVector AFerrataPawn::GripContactForHold(const vf::Hold& Hold,int32 Side,double StapleOffset) const
{
    if (Hold.kind==vf::HoldKind::Rock)
    {
        if (ActiveCourse != FerrataCourses::Camaleno || (ScannedCliff && ScannedCliff->IsAvailable()))
            return RockGripContacts[Hold.row][Side];
        return ToUnrealVector(Hold.position)+FVector(38,Side==0?-11:11,0);
    }
    if (const auto* Staple = FittedHardware.Staples.Find(Hold.row))
    {
        const double CenterRange = Staple->GripWidthCm * 0.5 - 4.5;
        const double Offset = FMath::Clamp(StapleOffset, -CenterRange, CenterRange);
        return Staple->GripCenter + Staple->GripRotation().RotateVector(FVector(0, Offset, 0));
    }
    return ToUnrealVector(Hold.position)+FVector(0,StapleOffset,0);
}

void AFerrataPawn::ApplyHardwarePlacement()
{
    FFerrataHardwarePlacement Candidate;
    if (!Candidate.LoadCamaleno(Climb, *ScannedCliff)) return;
    std::vector<vf::Vec3> Positions;
    std::vector<double> AnchorHeights;
    Positions.reserve(Climb.Route().size());
    AnchorHeights.reserve(Climb.Anchors().size());
    for (const vf::Hold& Hold : Climb.Route())
    {
        const auto* Staple = Candidate.Staples.Find(Hold.row);
        FVector Position = Staple ? Staple->GripCenter : ToUnrealVector(Hold.position);
        if (Hold.kind == vf::HoldKind::Rock)
            Position.X = (RockGripContacts[Hold.row][0].X + RockGripContacts[Hold.row][1].X) * 0.5;
        Positions.push_back({Position.X, Position.Y, Position.Z});
    }
    for (const int32 Row : Climb.Anchors()) AnchorHeights.push_back(Candidate.Anchors.FindChecked(Row).CablePoint.Z);
    if (!Climb.SetFittedPositions(Positions, AnchorHeights))
    {
        UE_LOG(LogTemp, Warning, TEXT("Camaleno hardware fit does not preserve valid movement directions"));
        return;
    }
    FittedHardware = MoveTemp(Candidate);
    FittedStances.Reserve(Climb.Route().size());
    for (const vf::Hold& Hold : Climb.Route())
    {
        FVector Stance = ToUnrealVector(Hold.position);
        if (Hold.kind == vf::HoldKind::Rock) Stance.X -= 19;
        // Preserve room for the harness at the lower part of the climber,
        // including when the wall protrudes beneath a fitted handhold.
        for (const double Lean : {-vf::ClimbSimulation::LeanOffset, 0., vf::ClimbSimulation::LeanOffset})
        {
            const FVector Eye = Stance + ClimbingEyeOffset + FVector(0, Lean, 0);
            Stance.X = KeepHarnessClear(Eye).X - ClimbingEyeOffset.X;
        }
        FittedStances.Add(Stance);
    }
    UE_LOG(LogTemp, Display, TEXT("VIA FERRATA: %d surface-fitted staples and %d independently fitted cable anchors"),
           FittedHardware.Staples.Num(), FittedHardware.Anchors.Num());
}

FVector AFerrataPawn::HoldStance(const vf::Hold& Hold) const
{
    return FittedStances.IsValidIndex(Hold.row) ? FittedStances[Hold.row]
        : ToUnrealVector(Hold.position) + (Hold.kind == vf::HoldKind::Rock ? FVector(26, 0, 0) : FVector::ZeroVector);
}

FQuat AFerrataPawn::FacingAt(int32 Row) const
{
    if (ActiveCourse == FerrataCourses::Valdeon) return ToUnrealVector(vf::valdeon::Forward(Row)).ToOrientationQuat();
    if (ActiveCourse == FerrataCourses::Socueva) return ToUnrealVector(vf::socueva::Forward(Row)).ToOrientationQuat();
    if (ActiveCourse == FerrataCourses::Penarruscos) return ToUnrealVector(vf::penarruscos::Forward(Row)).ToOrientationQuat();
    return FQuat::Identity;
}

double AFerrataPawn::BridgeDisplacement(int32 Row) const
{
    if (ActiveCourse != FerrataCourses::Valdeon || !Environment) return 0.0;
    const int32 Bridge = vf::valdeon::BridgeIndex(Row);
    if (Bridge < 0) return 0.0;
    return vf::valdeon::BridgeSagWeight(vf::valdeon::BridgeT(Row)) * Environment->GetBridgeDeflection(Bridge);
}

FVector AFerrataPawn::EyeForHold(const vf::Hold& Hold) const
{
    if (ActiveCourse == FerrataCourses::Valdeon && Climb.IsWalking(Hold.row))
        return ToUnrealVector(vf::valdeon::WalkingFloor(Hold.row)) + EyeToFeet - FVector(0, 0, BridgeDisplacement(Hold.row));
    if (ActiveCourse == FerrataCourses::Socueva && Climb.IsWalking(Hold.row))
        return ToUnrealVector(vf::socueva::WalkingFloor(Hold.row)) + EyeToFeet;
    if (ActiveCourse == FerrataCourses::Penarruscos && Climb.IsWalking(Hold.row))
        return ToUnrealVector(vf::penarruscos::WalkingFloor(Hold.row)) + EyeToFeet;
    return HoldStance(Hold) + FacingAt(Hold.row).RotateVector(ClimbingEyeOffset);
}

FVector AFerrataPawn::KeepHarnessClear(FVector Eye) const
{
    if (Climb.IsWalking(Climb.State().row)) return Eye;
    const FQuat Facing = FacingAt(Climb.State().row);
    const FVector Forward = Facing.GetForwardVector();
    double Retreat = 0.0;
    for (const double Side : {-HarnessSide, HarnessSide})
    {
        const FVector Pin = Eye + Facing.RotateVector(FVector(HarnessForward, Side, -HarnessBelowHold - ClimbingEyeOffset.Z));
        if (Environment)
        {
            double Distance = 0.0;
            if (Environment->SampleClimbingSurface(Pin, Forward, Distance))
                Retreat = FMath::Max(Retreat, HarnessClearance - Distance);
        }
        else if (ScannedCliff)
        {
            float FaceX = 0;
            if (ScannedCliff->SampleRockX(Pin.Y, Pin.Z, FaceX))
                Retreat = FMath::Max(Retreat, HarnessClearance - (FaceX - Pin.X));
        }
    }
    return Eye - Forward * Retreat;
}

float AFerrataPawn::GripYawForRow(int32 Row) const
{
    const auto* Staple = FittedHardware.Staples.Find(Row);
    return Staple ? static_cast<float>(Staple->YawDegrees) : FacingAt(Row).Rotator().Yaw;
}

bool AFerrataPawn::IsWalkingSection() const
{
    return Climb.IsWalking(Climb.State().row)
        || (ActiveCourse == FerrataCourses::Sorrosal && vf::sorrosal::IsWalking(Climb.State().row));
}

float AFerrataPawn::GetTraverseLean() const
{
    const auto& State=Climb.State();
    if (IsWalkingSection()) return 0;
    return State.phase==vf::ClimbPhase::Climbing && Climb.GetHold(State.row)->kind==vf::HoldKind::Rock
        && Climb.NextDirection(1).lateral!=0?26.f:0.f;
}

FRotator AFerrataPawn::RouteView(float* RequiredFov, const FVector& EyeOffset) const
{
    const auto& State=Climb.State();
    if (IsWalkingSection())
    {
        if (RequiredFov) *RequiredFov = BaseViewFov;
        const FVector Forward = Climb.IsWalking(State.row) ? FacingAt(State.row).GetForwardVector()
            : ToUnrealVector(vf::sorrosal::WalkForward(State.row));
        double Pitch = -8.0;
        if (ActiveCourse == FerrataCourses::Socueva || ActiveCourse == FerrataCourses::Penarruscos)
        {
            const int32 Ahead = FMath::Min(State.row + 4, Climb.FinishPoint());
            if (Climb.IsWalking(Ahead))
            {
                const FVector Rise = EyeForHold(*Climb.GetHold(Ahead)) - EyeForHold(*Climb.GetHold(State.row));
                Pitch = FMath::Clamp(Rise.Rotation().Pitch * 0.82 - 9.0, -22.0, 16.0);
            }
        }
        return FRotator(Pitch, Forward.Rotation().Yaw, 0);
    }
    const vf::Hold& Hold=*Climb.GetHold(State.row);
    const FVector Eye = EyeForHold(Hold)
        + FacingAt(State.row).RotateVector(FVector(GetTraverseLean(), State.lean * vf::ClimbSimulation::LeanOffset, 0))
        + EyeOffset;
    const vf::Hold* Next=Climb.GetHold(State.row+1);
    if (Next && Next->kind==vf::HoldKind::Missing) Next=Climb.GetHold(State.row+2);
    const auto AimPoint=[this](const vf::Hold& Target)
    {
        return (GripContactForHold(Target,0,0)+GripContactForHold(Target,1,0))*0.5;
    };
    const FVector CurrentRay=(AimPoint(Hold)-Eye).GetSafeNormal();
    const FVector NextRay=Next?(AimPoint(*Next)-Eye).GetSafeNormal():CurrentRay;
    const FRotator View=(CurrentRay+NextRay).Rotation();
    if (RequiredFov)
    {
        int32 Width=0,Height=0;
        if (const auto* Player=Cast<APlayerController>(GetController())) Player->GetViewportSize(Width,Height);
        const double Aspect=Width>0 && Height>0?static_cast<double>(Width)/Height:Camera->AspectRatio;
        double Extent=0;
        for (const FVector& Ray : {CurrentRay,NextRay})
        {
            const FVector Local=View.UnrotateVector(Ray);
            Extent=FMath::Max(Extent,FMath::Max(FMath::Abs(Local.Y),Aspect*FMath::Abs(Local.Z))/FMath::Max(0.1,Local.X));
        }
        *RequiredFov=FMath::Clamp(static_cast<float>(2*FMath::RadiansToDegrees(FMath::Atan(Extent/0.87))),BaseViewFov,112.f);
    }
    return View;
}

void AFerrataPawn::FocusRoute(bool bBlend)
{
    const FRotator Focus=RouteView(&RouteFov);
    bFollowRouteView=true;
    LookYaw=Focus.Yaw;
    LookPitch=Focus.Pitch;
    bBlendLookPreset=bBlend;
    if (!bBlend) Camera->SetFieldOfView(RouteFov);
}
void AFerrataPawn::InspectGear()
{
    if(Screen!=EFerrataScreen::Climbing) return;
    bInspectGear=!bInspectGear; bViewVista=false;
    if (bInspectGear) bFollowRouteView=false;
    else FocusRoute();
}

FVector AFerrataPawn::GearFocus(int32 LooseSide) const
{
    const FVector Left = Gear[0]->GetComponentLocation();
    const FVector Right = Gear[1]->GetComponentLocation();
    const FVector Midpoint = (Left + Right) * 0.5;
    if (LooseSide != INDEX_NONE)
        return FMath::Lerp(Gear[1 - LooseSide]->GetComponentLocation(), Gear[LooseSide]->GetComponentLocation(), 0.83);
    return ClipTransfer.Hand == INDEX_NONE ? Midpoint
        : FMath::Lerp(Midpoint, Gear[ClipTransfer.Hand]->GetComponentLocation(), 0.75);
}

FVector AFerrataPawn::GearHeadPeek(const FVector& Eye, const FVector& Focus) const
{
    const FVector LocalFocus = BodyFacing.UnrotateVector(Focus - Eye);
    const FVector Default(25, FMath::Clamp(LocalFocus.Y * 0.55, -18.0, 18.0), 0);
    FVector Joints[2][3];
    if (ClipTransfer.Hand == INDEX_NONE || !ClimberArms->ReadArmJoints(Joints)) return BodyFacing.RotateVector(Default);

    const FTransform Clip = GetClipWorldPose(ClipTransfer.Hand);
    const FVector Mouth = Clip.TransformPosition((FerrataCarabiner::GetGate(0).Hinge + FerrataCarabiner::BodyPoint(0)) * 0.5);
    const FVector Choices[] = {Default, FVector(32, -16, 4), FVector(32, 16, 4), FVector(30, -28, 4), FVector(30, 28, 4),
        FVector(18, -26, 4), FVector(18, 26, 4)};
    FVector Best = Default;
    double BestScore = -TNumericLimits<double>::Max();
    for (const FVector& Local : Choices)
    {
        const FVector Peek = BodyFacing.RotateVector(Local);
        const FVector CandidateEye = Eye + Peek;
        // Leave the last few centimetres to the glove holding the gate.
        const FVector End = Mouth + (CandidateEye - Mouth).GetSafeNormal() * 5.0;
        double Clearance = 12.0;
        for (const auto& Arm : Joints)
        {
            for (int32 Segment = 0; Segment < 2; ++Segment)
            {
                FVector OnView, OnArm;
                FMath::SegmentDistToSegmentSafe(CandidateEye, End, Arm[Segment], Arm[Segment + 1], OnView, OnArm);
                Clearance = FMath::Min(Clearance, FVector::Distance(OnView, OnArm) - (Segment == 0 ? 8.0 : 6.0));
            }
        }
        const double Score = Clearance - 0.09 * FVector::Distance(Local, Default) - 0.045 * FVector::Distance(Peek, HeadPeek);
        if (Score > BestScore)
        {
            BestScore = Score;
            Best = Peek;
        }
    }
    return Best;
}

FVector AFerrataPawn::LooseGearHeadPeek(const FVector& Eye, const FVector& Focus, int32 Side) const
{
    TRACE_CPUPROFILER_EVENT_SCOPE(Ferrata_LooseGearSightlines);
    const FVector LocalFocus = BodyFacing.UnrotateVector(Focus - Eye);
    const FVector Default(25, FMath::Clamp(LocalFocus.Y * 0.55, -18.0, 18.0), 0);
    FGearArmSurface ArmSurface;
    if (!ArmSurface.Read(*ClimberArms)) return Default;

    const FTransform Clip = GetClipWorldPose(Side);
    const FVector Eyelet = Clip.TransformPosition(FFerrataLanyard::HookEye());
    const FVector Targets[] = {Clip.GetLocation(), Clip.GetLocation() + Clip.GetUnitAxis(EAxis::Z) * 4.5,
        Eyelet + (GetHarnessPin(Side) - Eyelet).GetSafeNormal() * 12.0};
    const double Outboard = Side == 0 ? -34.0 : 34.0;
    const FVector Choices[] = {LooseGearPeekLocal, Default, FVector(34, 0, 0), FVector(44, 0, 0),
        FVector(44, Outboard, 0), FVector(44, -Outboard, 0), FVector(44, Outboard, 8), FVector(44, -Outboard, 8)};
    const FCollisionQueryParams Query(SCENE_QUERY_STAT(FerrataLooseGearPeek), true, this);
    const FCollisionShape Head = FCollisionShape::MakeSphere(10);
    const double Horizontal = FMath::Tan(FMath::DegreesToRadians(GearViewFov * 0.5));
    double Aspect = Camera->AspectRatio;
    if (const auto* Controller = Cast<APlayerController>(GetController()))
    {
        int32 Width = 0, Height = 0;
        Controller->GetViewportSize(Width, Height);
        if (!Camera->bConstrainAspectRatio && Width > 0 && Height > 0) Aspect = static_cast<double>(Width) / Height;
    }
    const double Vertical = Horizontal / FMath::Max(Aspect, 0.1);
    FVector Best = Default;
    int32 BestVisible = -1;
    for (const FVector& Local : Choices)
    {
        if (Local.IsNearlyZero()) continue;
        const FVector Candidate = Eye + BodyFacing.RotateVector(Local);
        if (GetWorld()->SweepTestByChannel(Eye, Candidate, FQuat::Identity, ECC_Visibility, Head, Query)) continue;
        FRotator View = (Focus - Candidate).Rotation();
        View.Pitch = FMath::Clamp(View.Pitch, -80.0, 80.0);
        int32 Visible = 0;
        for (const FVector& Target : Targets)
        {
            const FVector LocalTarget = View.UnrotateVector(Target - Candidate);
            if (LocalTarget.X <= GNearClippingPlane || FMath::Abs(LocalTarget.Y) > LocalTarget.X * Horizontal
                || FMath::Abs(LocalTarget.Z) > LocalTarget.X * Vertical) continue;
            const FVector Near = FMath::Lerp(Candidate, Target, GNearClippingPlane / LocalTarget.X);
            if (GetWorld()->LineTraceTestByChannel(Candidate, Target, ECC_Visibility, Query)
                || GearRayHitsClothes(ClimberArms->GetClothesMesh(), Candidate, Target)
                || GearRayHitsClothes(Harness, Candidate, Target) || ArmSurface.Blocks(Near, Target)) continue;
            ++Visible;
        }
        if (Visible <= BestVisible) continue;
        Best = Local;
        BestVisible = Visible;
        if (Visible == UE_ARRAY_COUNT(Targets)) break;
    }
    return Best;
}

void AFerrataPawn::ViewVista()
{
    if(Screen!=EFerrataScreen::Climbing) return;
    bViewVista=!bViewVista; bInspectGear=false;
    if (bViewVista)
    {
        bFollowRouteView=false;
        const FRotator View = VistaView();
        SetLookPreset(View.Yaw, View.Pitch);
    }
    else FocusRoute();
}

FRotator AFerrataPawn::VistaView() const
{
    if (ActiveCourse == FerrataCourses::Pandillo)
        return Climb.GetHold(Climb.State().row)->position.z >= 850 ? FRotator(9, 82, 0) : FRotator(-8, -140, 0);
    if (ActiveCourse == FerrataCourses::Sorrosal)
    {
        // The upper path faces out over Broto and the Ara valley to the east.
        if (Climb.State().row >= Climb.FinishPoint() - 3) return FRotator(-8, -174, 0);
        if (vf::sorrosal::IsTunnel(Climb.State().row)) return RouteView();
        const FSorrosalWaterLayout Water = FerrataSorrosalWater::MakeLayout();
        const FVector Curtain = Water.Upper.CenterAt(0.64);
        return (Curtain - CameraPosition).Rotation();
    }
    if (ActiveCourse == FerrataCourses::Valdeon)
    {
        const int32 Row = Climb.State().row;
        const int32 Bridge = vf::valdeon::BridgeIndex(Row);
        const double RouteYaw = FacingAt(Row).Rotator().Yaw;
        if (Bridge == 0) return (FVector(1130, -1460, -2800) - CameraPosition).Rotation();
        if (Bridge == 1) return FRotator(-51, RouteYaw + 24.0, 0);
        return FRotator(-6, Row < vf::valdeon::CrestRow() ? -126 : -148, 0);
    }
    if (ActiveCourse == FerrataCourses::Socueva)
    {
        // Look across the Asón to Peña Rocías from the pale limestone and upper meadows.
        const int32 Row = Climb.State().row;
        if (Row == vf::socueva::ForkRow())
            return (ToUnrealVector(vf::socueva::AlternateAnchors()[1].cable) - CameraPosition).Rotation();
        return Row < vf::socueva::ForkRow() ? FRotator(-4, 35, 0) : FRotator(-6, 26, 0);
    }
    if (ActiveCourse == FerrataCourses::Penarruscos)
        return Climb.State().row >= vf::penarruscos::SaddleRow()
            ? FRotator(-10, 23, 0) : FRotator(-32, 49, 0);
    return FRotator(13, -110, 0);
}
void AFerrataPawn::LookVertical(float Value)
{
    if((!bPlaytest || bReplayLookInput) && Screen==EFerrataScreen::Climbing && !FMath::IsNearlyZero(Value))
    {
        if(bBlendLookPreset || bInspectGear) { LookYaw=Camera->GetComponentRotation().Yaw; LookPitch=FMath::Clamp(Camera->GetComponentRotation().Pitch+12.f*FaceTuck,-80.f,80.f); }
        bBlendLookPreset=false; bInspectGear=false; bViewVista=false;
        bFollowRouteView=false;
        LookPitch=FMath::Clamp(LookPitch-Value*LookSensitivity,-80.0f,80.0f);
    }
}

void AFerrataPawn::LookStickHorizontal(float Value) { PendingStickLook.X=Value; }
void AFerrataPawn::LookStickVertical(float Value) { PendingStickLook.Y=Value; }

void AFerrataPawn::Tick(float Dt)
{
    Super::Tick(Dt);
    // Mouse callbacks contain deltas; gamepad callbacks contain held rates.
    // Consume this frame's post-deadzone stick values, so blocked input cannot
    // leave a stale rate turning the camera after pause/focus changes.
    const FVector2D StickLook=PendingStickLook;
    PendingStickLook=FVector2D::ZeroVector;
    LookHorizontal(StickLook.X*StickLookUnitsPerSecond*Dt);
    LookVertical(StickLook.Y*StickLookUnitsPerSecond*Dt);
    if(Screen==EFerrataScreen::Climbing)
    {
        Climb.Tick(Dt, Environment != nullptr);
        ClimbSeconds=static_cast<float>(Climb.State().elapsed);
        if (HeldWalkDirection != 0)
        {
            const auto& State = Climb.State();
            const int32 Next = State.row + HeldWalkDirection;
            if (State.phase != vf::ClimbPhase::Climbing || !Climb.IsWalking(State.row) || !Climb.IsWalking(Next))
                HeldWalkDirection = 0;
            else if (!State.braced && (WalkRepeatSeconds -= Dt) <= 0)
            {
                WalkRepeatSeconds = .35f;
                if (HeldWalkDirection > 0) MoveUp();
                else MoveDown();
            }
        }
        const auto& S=Climb.State();
        if(S.phase!=PreviousPhase)
        {
            OnClimbPhaseChanged(static_cast<int32>(S.phase));
            PreviousPhase=S.phase;
        }
        if(S.phase==vf::ClimbPhase::Complete || S.phase==vf::ClimbPhase::Dead)
        {
            Screen=EFerrataScreen::Result;
            if(S.phase==vf::ClimbPhase::Complete && !bRecordedCompletion)
            {
                const FRotator View = VistaView();
                LookYaw = View.Yaw;
                LookPitch = View.Pitch;
                bRecordedCompletion=true;
                if (!Progress || !Progress->RecordCompletion(ActiveCourse, ClimbSeconds))
                    MenuMessage=TEXT("Section finished. Progress could not be saved.");
                RefreshProgress();
            }
        }
    }
    const auto& S=Climb.State();
    const auto* Hold=Climb.GetHold(S.row);
    const FVector Position = ToUnrealVector(Hold->position);
    bool bMenu=Screen==EFerrataScreen::Region || Screen==EFerrataScreen::Courses;
    const bool bPaused=Screen==EFerrataScreen::Paused;
    if (Screen != EFerrataScreen::Climbing) HeldWalkDirection = 0;
    const double Tremor = !bMenu ? Climb.TremorStrength() : 0.0;
    if(!bPaused)
    {
        const FQuat Facing = FacingAt(S.row);
        BodyFacing = FQuat::Slerp(BodyFacing, Facing, FMath::Clamp(Dt * 7.0f, 0.f, 1.f)).GetNormalized();
        const int32 Bridge = ActiveCourse == FerrataCourses::Valdeon ? vf::valdeon::BridgeIndex(S.row) : INDEX_NONE;
        if (ActiveCourse == FerrataCourses::Valdeon && Environment)
        {
            const double Gust = S.hazard == vf::HazardKind::Wind ? FMath::Sin(S.elapsed * 5.1) : 0.14 * FMath::Sin(S.elapsed * 2.1);
            const int32 LoadedBridge = Screen == EFerrataScreen::Climbing && S.phase == vf::ClimbPhase::Climbing ? Bridge : INDEX_NONE;
            Environment->UpdateBridgeLoad(LoadedBridge, LoadedBridge >= 0 ? vf::valdeon::BridgeT(S.row) : 0.0, Gust, Dt);
        }
        const FVector StanceEye = EyeForHold(*Hold);
        const bool bHanging = S.phase == vf::ClimbPhase::Falling || S.phase == vf::ClimbPhase::Arrested;
        const bool bBridgeFall = bHanging && Bridge >= 0 && Hold->narrowFooting;
        FVector Target = StanceEye + Facing.RotateVector(FVector(0, S.lean * vf::ClimbSimulation::LeanOffset, -S.fallDistance));
        if (bBridgeFall)
        {
            const double Side = S.lean < 0 ? -1.0 : 1.0;
            const double Clearance = vf::valdeon::Bridge(Bridge).half_width + 36.0;
            const double Slip = FMath::SmoothStep(0.0, 38.0, S.fallDistance);
            const double Across = FMath::Lerp(S.lean * vf::ClimbSimulation::LeanOffset, Side * Clearance, Slip);
            Target = StanceEye + Facing.RotateVector(FVector(0, Across, -S.fallDistance));
        }
        else if (bHanging) Target -= Facing.GetForwardVector() * 38.0;
        if(bMenu) Target=FVector(-250,-380,650);
        if (S.phase == vf::ClimbPhase::Falling)
        {
            FHitResult Impact;
            FCollisionQueryParams Query(SCENE_QUERY_STAT(FerrataFallImpact), true, this);
            if (bBridgeFall && S.fallDistance < 100.0)
                Query.AddIgnoredComponent(Environment->GetBridgeDeck(Bridge));
            if (GetWorld()->LineTraceSingleByChannel(Impact, CameraPosition-EyeToFeet,
                Target-EyeToFeet, ECC_Visibility, Query))
            {
                Climb.ReportGroundImpact(FMath::Max(0.0, StanceEye.Z - EyeToFeet.Z - Impact.ImpactPoint.Z));
                Target.Z = Impact.ImpactPoint.Z+EyeToFeet.Z;
                CameraPosition = Target;
            }
        }
        CameraPosition=FMath::VInterpTo(CameraPosition,Target,Dt,S.phase==vf::ClimbPhase::Falling?18:6);
        if (Screen == EFerrataScreen::Climbing && S.phase == vf::ClimbPhase::Climbing && !FittedStances.IsEmpty())
            CameraPosition = KeepHarnessClear(CameraPosition);
        float Sway=bCameraSway?FMath::Sin(S.elapsed*1.7)*0.15f+FMath::Sin(S.elapsed*14)*StepAnimation*0.5f:0;
        float Roll=bCameraSway && S.phase==vf::ClimbPhase::Arrested?FMath::Sin(S.elapsed*2)*2:0;
        if (bCameraSway)
        {
            Sway += Tremor * 0.85 * FMath::Sin(S.elapsed * 46);
            Roll += Tremor * 1.4 * FMath::Sin(S.elapsed * 31);
        }
        FaceTuck=FMath::FInterpTo(FaceTuck,!bMenu && S.hazard==vf::HazardKind::Insects && S.braced?1.f:0.f,Dt,8.f);
        // A climber leans chest and head toward bare rock while the harness stays at the feet's stance.
        TraverseLean=FMath::FInterpTo(TraverseLean,bMenu?0.f:GetTraverseLean(),Dt,9.f);
        const bool bGearView = Screen == EFerrataScreen::Climbing && bInspectGear
            && (S.phase == vf::ClimbPhase::Climbing || S.phase == vf::ClimbPhase::Arrested);
        const FVector UnshiftedEye = CameraPosition + BodyFacing.GetForwardVector() * TraverseLean;
        FVector Eye = UnshiftedEye;
        const int32 LooseSide = bGearView && S.phase == vf::ClimbPhase::Climbing && ClipTransfer.Hand == INDEX_NONE
            && ClipVisualPhase[0] == 0 && ClipVisualPhase[1] == 0 && Climb.AttachedCount() == 1
            ? (S.clips[0] < 0 ? 0 : 1) : INDEX_NONE;
        if (LooseSide != LooseGearSide)
        {
            LooseGearSide = LooseSide;
            LooseGearSampleDelay = 0;
            LooseGearPeekLocal = FVector::ZeroVector;
        }
        const FVector GearTarget = bGearView ? GearFocus(LooseSide) : Eye;
        const bool bRouteView = Screen == EFerrataScreen::Climbing && bFollowRouteView
            && S.phase == vf::ClimbPhase::Climbing;
        const double DownclimbPeek = bRouteView && !bGearView && !bViewVista
            && Climb.NextDirection(1).vertical < 0 && !IsWalkingSection()
            ? 44.0 * FMath::SmoothStep(20.0, 36.0, -RouteView().Pitch) : 0.0;
        FVector TargetPeek = FVector::ZeroVector;
        if (LooseSide != INDEX_NONE)
        {
            LooseGearSampleDelay -= Dt;
            if (LooseGearSampleDelay <= 0)
            {
                // Keep a clear view while the clip swings. The head sweep below still runs each frame.
                LooseGearPeekLocal = LooseGearHeadPeek(Eye, GearTarget, LooseSide);
                LooseGearSampleDelay = 0.10f;
            }
            TargetPeek = BodyFacing.RotateVector(LooseGearPeekLocal);
        }
        else if (bGearView)
        {
            TargetPeek = GearHeadPeek(Eye, GearTarget);
        }
        if (bViewVista && Bridge >= 0 && S.phase == vf::ClimbPhase::Climbing)
            TargetPeek = FRotator(0, LookYaw, 0).Vector() * 43.0 + BodyFacing.GetForwardVector() * 12.0;
        else if (bViewVista && ActiveCourse == FerrataCourses::Socueva && S.row == vf::socueva::ForkRow())
            TargetPeek = -BodyFacing.GetForwardVector() * 38.0;
        else if (DownclimbPeek > 0.0)
            // Bring the eyes in front of the chest for a clear view down the wall.
            TargetPeek = BodyFacing.GetForwardVector() * DownclimbPeek;
        HeadPeek = bMenu ? FVector::ZeroVector : FMath::VInterpTo(HeadPeek, TargetPeek, Dt, 9.f);
        if (!HeadPeek.IsNearlyZero())
        {
            FHitResult Hit;
            const FCollisionQueryParams Query(SCENE_QUERY_STAT(FerrataGearPeek), true, this);
            const bool bBlocked = GetWorld()->SweepSingleByChannel(Hit, Eye, Eye + HeadPeek,
                FQuat::Identity, ECC_Visibility, FCollisionShape::MakeSphere(10), Query);
            Eye += bBlocked ? HeadPeek.GetClampedToMaxSize(FMath::Max(0.0, Hit.Distance - 0.5)) : HeadPeek;
        }
        Camera->SetWorldLocation(Eye);
        if (bGearView)
        {
            const FRotator Focus = (GearTarget - Eye).Rotation();
            LookYaw = Focus.Yaw;
            LookPitch = Focus.Pitch;
        }
        else if (DownclimbPeek > 0.0)
        {
            const FRotator Focus = RouteView(&RouteFov, Eye - UnshiftedEye);
            LookYaw = Focus.Yaw;
            LookPitch = Focus.Pitch;
        }
        float TargetFov = BaseViewFov;
        if (bGearView) TargetFov = GearViewFov;
        else if (bRouteView) TargetFov = RouteFov;
        Camera->SetFieldOfView(FMath::FInterpTo(Camera->FieldOfView,TargetFov,Dt,9.f));
        const FRotator DesiredView=bMenu?FRotator(-7,155,0):FRotator(FMath::Clamp(LookPitch+Sway-12.f*FaceTuck,-80.f,80.f),LookYaw,Roll);
        const FRotator View=(bBlendLookPreset || bGearView) && !bMenu?FMath::RInterpTo(Camera->GetComponentRotation(),DesiredView,Dt,12):DesiredView;
        Camera->SetWorldRotation(View);
        const bool bInsideTunnel = Screen == EFerrataScreen::Climbing && S.phase != vf::ClimbPhase::Dead
            && ActiveCourse == FerrataCourses::Sorrosal && vf::sorrosal::IsTunnel(S.row);
        if (bInsideTunnel || TunnelLampBlend > 0)
        {
            TunnelLampBlend = FMath::FInterpConstantTo(TunnelLampBlend, bInsideTunnel ? 1.f : 0.f, Dt, 4.f);
            TunnelLamp->SetVisibility(TunnelLampBlend > 0);
            TunnelLamp->SetIntensity(660.f * TunnelLampBlend);
        }
        if(bBlendLookPreset && View.Equals(DesiredView,0.15f)) bBlendLookPreset=false;
        StepAnimation=FMath::Max(0.0f,StepAnimation-Dt*3);
        if(!bMenu) UpdateGear(Dt);
    }
    const bool bClimberVisible = !bMenu && S.phase != vf::ClimbPhase::Dead;
    for(const auto& M:Gear) M->SetVisibility(bClimberVisible);
    for(const auto& M:Tethers) M->SetVisibility(bClimberVisible);
    ClimberArms->SetClimberVisible(bClimberVisible);
    Harness->SetVisibility(bClimberVisible && ClimberArms->GetClothesMesh());
    if(Environment)
    {
        Environment->SetActorTickEnabled(!bPaused);
        Environment->SetInsects(!bMenu && S.hazard==vf::HazardKind::Insects,
            Camera->GetComponentLocation(), Camera->GetComponentRotation());
        const bool bWet=!bMenu && S.condition==vf::AttemptCondition::Wet;
        const bool bGust=!bMenu && S.hazard==vf::HazardKind::Wind;
        Environment->SetWeather(bWet?0.68f:0.02f,bGust?0.85f:bWet?0.35f:0.18f);
        const bool bTimedRockfall = S.hazard == vf::HazardKind::Rockfall && S.hazardSeconds <= 1.1;
        if (!bRockfallVisualTriggered && (bTimedRockfall || Tremor >= 0.72))
        {
            bRockfallVisualTriggered=true;
            FVector Origin = Position;
            if (bTimedRockfall)
            {
                Origin = ToUnrealVector(Climb.GetHold(S.rockfallOriginRow)->position);
                Origin.Y = S.rockfallCenterY;
            }
            const int32 OriginRow = bTimedRockfall ? S.rockfallOriginRow : S.row;
            Environment->TriggerRockfallFromFace(Origin, FacingAt(OriginRow).GetForwardVector());
        }
    }
    TickAmbience(Dt);
    TickSound();
}

void AFerrataPawn::CreateGear()
{
    auto* Steel=LoadObject<UMaterialInterface>(nullptr,TEXT("/Game/Materials/M_Steel.M_Steel"));
    auto* Dark=LoadObject<UMaterialInterface>(nullptr,TEXT("/Game/Materials/M_Glove.M_Glove"));
    RopeMaterial=LoadObject<UMaterialInterface>(nullptr,TEXT("/Game/Materials/M_FerrataWebbing.M_FerrataWebbing"));
    ClimberArms->InitializeArms(Environment.Get());
    if (ActiveCourse == FerrataCourses::Camaleno && !FittedStances.IsEmpty())
    {
        TArray<FVector> HarnessCenters;
        HarnessCenters.Reserve(FittedStances.Num());
        for (const FVector& Stance : FittedStances)
            HarnessCenters.Add(Stance + FVector(ClimbingEyeOffset.X + HarnessForward - UFerrataHarness::OutletForwardCm,
                0, -HarnessBelowHold));
        ClimberArms->ConfigureCamalenoFooting(HarnessCenters, FittedHardware, ScannedCliff.Get());
    }
    for(int32 I=0;I<2;++I)
    {
        MakeCarabiner(Gear[I]);
        if (Steel) Gear[I]->SetMaterial(RivetsSection, Steel);
        if (Dark)
            for (ECarabinerSection Section : {GateEndsSection, ThumbPadSection, LinkagesSection})
                Gear[I]->SetMaterial(Section, Dark);
        auto* BodyMaterial=LoadObject<UMaterialInterface>(nullptr,I==0?TEXT("/Game/Materials/M_FerrataLeftClip.M_FerrataLeftClip"):TEXT("/Game/Materials/M_FerrataRightClip.M_FerrataRightClip"));
        if (BodyMaterial)
            for (ECarabinerSection Section : {BasketSection, CaptiveEyeSection, HingeSupportSection})
                Gear[I]->SetMaterial(Section, BodyMaterial);
        if(RopeMaterial) Tethers[I]->SetMaterial(0,RopeMaterial);
    }
}

int32 AFerrataPawn::GetHandSupportRow(int32 Index) const
{
    const int32 Hand = FMath::Clamp(Index, 0, 1);
    const auto Phase = Climb.State().phase;
    if ((Phase != vf::ClimbPhase::Climbing && Phase != vf::ClimbPhase::Complete) ||
        ClipTransfer.Hand == Hand || ClipVisualPhase[Hand] != 0 || IsClipInHand(Hand))
        return INDEX_NONE;
    return HandSupportRows[Hand];
}

void AFerrataPawn::ResetHandReach(const vf::Hold& Hold)
{
    for (int32 Hand = 0; Hand < 2; ++Hand)
    {
        const FVector Contact = GripContactForHold(Hold, Hand, Hand == 0 ? -11.0 : 11.0);
        HandContacts[Hand] = HandPoseTargets[Hand] = Contact;
        HandReaches[Hand] = FHandReach{};
        HandReaches[Hand].Start = HandReaches[Hand].Goal = Contact;
        HandSupportRows[Hand] = HandReaches[Hand].Row = Hold.row;
        HandRelease[Hand] = 0;
        HandRockBlend[Hand] = Hold.kind == vf::HoldKind::Rock ? 1.0f : 0.0f;
        HandGripYaw[Hand] = GripYawForRow(Hold.row);
        ClipGripBlend[Hand] = ClipGateAngles[Hand] = 0;
        ClipVisualPhase[Hand] = 0;
    }
    HandBodyRow = Hold.row;
    HandReachElapsed = 0;
    HandReachPhase = 0;
    HandReachLead = 0;
    bHandsInitialized = true;
}

void AFerrataPawn::PlanHandReach(int32 Hand, const vf::Hold& Hold, float MaxDuration)
{
    auto& Reach = HandReaches[Hand];
    const double Side = Hand == 0 ? -1.0 : 1.0;
    Reach.Start = HandContacts[Hand];
    Reach.Goal = GripContactForHold(Hold, Hand, 11.0 * Side);
    Reach.Row = Hold.row;
    Reach.StartRelease = HandRelease[Hand];
    Reach.StartRockBlend = HandRockBlend[Hand];
    Reach.GoalRockBlend = Hold.kind == vf::HoldKind::Rock ? 1.0f : 0.0f;
    Reach.StartGripYaw = HandGripYaw[Hand];
    Reach.GoalGripYaw = GripYawForRow(Hold.row);
    const FVector Travel = Reach.Goal - Reach.Start;
    const double Distance = Travel.Size();
    // Pull the palm away from the cliff before returning to the contact surface.
    const double Clearance = FMath::Clamp(Distance * 0.22, 5.0, 14.0);
    Reach.Arc = FacingAt(Hold.row).RotateVector(FVector(-Clearance, Side * (Hand == 0 ? 1.2 : 2.7), Travel.Z >= 0 ? 3.0 : 6.0));
    const double BaseDuration = FMath::Clamp(0.139 + Distance * 0.00105 + (Travel.Z < 0 ? 0.012 : 0.0), 0.16, 0.216);
    const double Extension = FMath::Clamp((Distance - 85.0) * 0.0026, 0.0, 0.09);
    Reach.Duration = FMath::Min(static_cast<float>(BaseDuration + Extension), MaxDuration);
}

void AFerrataPawn::BeginHandReach(const vf::Hold& Hold)
{
    if (!bHandsInitialized)
    {
        ResetHandReach(Hold);
        return;
    }

    const FVector Destination = ToUnrealVector(Hold.position);
    const vf::Hold* Previous = Climb.GetHold(HandBodyRow);
    const FQuat Facing = FacingAt(Hold.row);
    const double LateralTravel = Previous ? Facing.UnrotateVector(Destination - ToUnrealVector(Previous->position)).Y : 0.0;
    const bool bCrossedGap = FMath::Abs(Hold.row - HandBodyRow) > 1;
    int32 Airborne = INDEX_NONE;
    if (HandReachPhase != 0)
        Airborne = HandReachPhase == 1 ? HandReachLead : 1 - HandReachLead;
    const auto SupportSpan = [&](int32 Hand)
    {
        const FVector Offset = Facing.UnrotateVector(HandContacts[Hand] - Destination);
        return FVector(Offset.X * 0.5, Offset.Y, Offset.Z).Size();
    };
    const auto IsClipping = [this](int32 Hand) {
        return ClipTransfer.Hand == Hand || ClipVisualPhase[Hand] != 0 || IsClipInHand(Hand);
    };
    int32 AlreadyThere = INDEX_NONE;
    for (int32 Hand = 0; Hand < 2; ++Hand)
    {
        if (IsClipInHand(Hand))
        {
            // Prepare the contact the glove can return to once this clip latches.
            HandContacts[Hand] = GripContactForHold(Hold, Hand, Hand == 0 ? -11.0 : 11.0);
            HandSupportRows[Hand] = Hold.row;
            HandRelease[Hand] = 0;
            HandRockBlend[Hand] = Hold.kind == vf::HoldKind::Rock ? 1.0f : 0.0f;
            HandGripYaw[Hand] = GripYawForRow(Hold.row);
        }
        else if (!IsClipping(Hand) && HandSupportRows[Hand] == Hold.row) AlreadyThere = Hand;
    }
    HandBodyRow = Hold.row;
    HandReachElapsed = 0;
    for (int32 Hand = 0; Hand < 2; ++Hand)
    {
        auto& Reach = HandReaches[Hand];
        Reach = FHandReach{};
        Reach.Start = Reach.Goal = HandContacts[Hand];
        Reach.Row = HandSupportRows[Hand];
    }
    if (IsClipping(0) && IsClipping(1))
    {
        HandReachPhase = 0;
        return;
    }
    if (Airborne != INDEX_NONE && IsClipping(Airborne)) Airborne = INDEX_NONE;

    // On a reversal the feet can move while both hands keep usable contacts.
    if (Airborne == INDEX_NONE && AlreadyThere != INDEX_NONE
        && (IsClipping(1 - AlreadyThere) || SupportSpan(1 - AlreadyThere) <= 76))
    {
        HandReachPhase = 0;
        return;
    }

    const auto Cost = [&](int32 Hand)
    {
        const int32 Support = 1 - Hand;
        const double Side = Hand == 0 ? -1.0 : 1.0;
        const double Travel = FVector::Distance(HandContacts[Hand], GripContactForHold(Hold, Hand, 11.0 * Side));
        const double Span = SupportSpan(Support);
        const auto* SupportHold = Climb.GetHold(HandSupportRows[Support]);
        // An easy lateral reach can reuse the same lead while a stretched stance favors moving the lower hand.
        return Travel * 0.45 + Span * 0.63 + FMath::Max(Span - 68, 0.0) * 2.4
            - Side * LateralTravel * 0.75
            + (!SupportHold || SupportHold->kind == vf::HoldKind::Loose ? 65.0 : 0.0);
    };
    // Retarget the hand already in flight to preserve the other grip and start from the displayed pose.
    if (Airborne != INDEX_NONE) HandReachLead = Airborne;
    else if (IsClipping(0) || IsClipping(1)) HandReachLead = IsClipping(0) ? 1 : 0;
    else if (AlreadyThere != INDEX_NONE) HandReachLead = 1 - AlreadyThere;
    else HandReachLead = Cost(0) <= Cost(1) ? 0 : 1;
    const int32 Support = 1 - HandReachLead;
    // Leave time to land before the next accepted step. A retarget starts in flight.
    PlanHandReach(HandReachLead, Hold, Airborne != INDEX_NONE ? 0.217f : 0.232f);
    HandSupportRows[HandReachLead] = INDEX_NONE;
    HandReachPhase = 1;
    if ((Hold.kind == vf::HoldKind::Safe || Hold.kind == vf::HoldKind::Rock) &&
        HandSupportRows[Support] != Hold.row && !IsClipping(Support) &&
        (bCrossedGap || SupportSpan(Support) > 80 || Hold.row == Climb.FinishPoint()))
        PlanHandReach(Support, Hold, 0.306f);
}

void AFerrataPawn::AdvanceHandReach(float Dt)
{
    while (Dt > 0 && HandReachPhase != 0)
    {
        const int32 Hand = HandReachPhase == 1 ? HandReachLead : 1 - HandReachLead;
        const auto& Reach = HandReaches[Hand];
        const float Remaining = Reach.Duration - HandReachElapsed;
        const bool bLanded = Dt >= Remaining;
        const float Step = bLanded ? Remaining : Dt;
        HandReachElapsed += Step;
        Dt -= Step;
        if (!bLanded)
        {
            const double T = static_cast<double>(HandReachElapsed) / Reach.Duration;
            const double Blend = FMath::SmoothStep(0.06, 1.0, T);
            HandContacts[Hand] = FMath::Lerp(Reach.Start, Reach.Goal, Blend) + Reach.Arc * FMath::Sin(Blend * UE_PI);
            const double Open = FMath::SmoothStep(0.0, 0.24, T);
            const double Close = FMath::SmoothStep(0.63, 1.0, T);
            HandRelease[Hand] = static_cast<float>(FMath::Lerp(static_cast<double>(Reach.StartRelease), 1.0, Open) * (1.0 - Close));
            HandRockBlend[Hand] = FMath::Lerp(Reach.StartRockBlend, Reach.GoalRockBlend, static_cast<float>(Blend));
            HandGripYaw[Hand] = Reach.StartGripYaw + FMath::FindDeltaAngleDegrees(Reach.StartGripYaw, Reach.GoalGripYaw) * Blend;
            break;
        }
        HandContacts[Hand] = Reach.Goal;
        HandSupportRows[Hand] = Reach.Row;
        HandRelease[Hand] = 0;
        HandRockBlend[Hand] = Reach.GoalRockBlend;
        HandGripYaw[Hand] = Reach.GoalGripYaw;
        HandReachElapsed = 0;
        const int32 Other = 1 - Hand;
        if (HandReachPhase == 1 && HandReaches[Other].Duration > 0)
        {
            if (ClipTransfer.Hand != Other && ClipVisualPhase[Other] == 0 && !IsClipInHand(Other))
            {
                HandReachPhase = 2;
                HandSupportRows[Other] = INDEX_NONE;
                continue;
            }
            HandReaches[Other] = FHandReach{};
            HandReaches[Other].Start = HandReaches[Other].Goal = HandContacts[Other];
            HandReaches[Other].Row = HandSupportRows[Other];
        }
        HandReachPhase = 0;
    }
}

FVector AFerrataPawn::GetHarnessPin(int32 Side) const
{
    return CameraPosition + BodyFacing.RotateVector(FVector(HarnessForward, Side == 0 ? -HarnessSide : HarnessSide,
        -HarnessBelowHold - ClimbingEyeOffset.Z));
}

FTransform AFerrataPawn::PoseClip(int32 Hand, float Dt, const FVector& HarnessCenter, bool bHanging, FVector& HandTarget)
{
    const FVector Pin = GetHarnessPin(Hand);
    const auto& State = Climb.State();
    const auto LiveSpan = [&]() { return Environment ? Environment->GetCableSpan(State.clips[Hand]) : nullptr; };
    const auto StepLiveHook = [&](float Seconds, TOptional<double> HandStation = {}) {
        const int32 Other = 1 - Hand;
        const int32 Index = State.clips[Hand];
        const FFerrataLanyard* Adjacent = State.clips[Other] >= 0 ? &Lanyards[Other] : nullptr;
        if (ClipTransfer.Hand == Other && ClipTransfer.Phase == EClipPhase::Carry
            && (ClipTransfer.bAttaching || !ClipTransfer.bCommitted))
            Adjacent = &ClipTransfer.ReservedSeat;
        const auto* Previous = Environment && Index >= 0 ? Environment->GetCableSpan(Index - 1) : nullptr;
        const auto* Next = Environment && Index >= 0 ? Environment->GetCableSpan(Index + 1) : nullptr;
        return Lanyards[Hand].StepHook(Seconds, Pin, HarnessCenter, Hand, LiveSpan(), bHanging, Adjacent, Previous, Next, HandStation);
    };
    const auto Spine = [](const FTransform& Pose) { return Pose.TransformPosition(FerrataCarabiner::SpinePoint()); };
    const int32 Destination = ClipTransfer.bAttaching ? ClipTransfer.Span : -1;
    if (ClipTransfer.Hand == Hand && !ClipTransfer.bCommitted && !Climb.CanCommitClip(Hand, Destination))
        AbortClipTransfer();
    if (State.phase == vf::ClimbPhase::Dead) HeldClips[Hand].Reset();
    ClipVisualPhase[Hand] = 0;
    ClipGripBlend[Hand] = ClipGateAngles[Hand] = ClipWireGrip[Hand] = 0;
    HandTarget = HandContacts[Hand];

    auto& Action = ClipTransfer;
    const auto PoseInHand = [&](float Seconds) {
        const FTransform Pose = PoseHeldClip(Hand, Seconds);
        ClipGripBlend[Hand] = 1;
        HandTarget = Spine(Pose);
        return Pose;
    };
    const auto BeginCarry = [&](const FTransform& Pose) {
        // Reserve a point on the fixed wire for the turn and gate passage.
        const FFerrataCableSpan* Span = Environment->GetCableSpan(Action.Span);
        FTransform Seat = Pose;
        if (Action.bAttaching)
        {
            const int32 Other = 1 - Hand;
            const FFerrataLanyard* Adjacent = State.clips[Other] >= 0 ? &Lanyards[Other] : nullptr;
            Seat = Action.ReservedSeat.StepHook(0, Pin, HarnessCenter, Hand, Span, false, Adjacent,
                Environment->GetCableSpan(Action.Span - 1), Environment->GetCableSpan(Action.Span + 1));
        }
        else
            Action.ReservedSeat.AdoptCableSeat(Pose, Span, Lanyards[Hand].GetCableAlpha(), Pin);
        const double Alpha = Action.ReservedSeat.GetCableAlpha();
        if (!Action.Passage.Initialize(Seat, Action.ReservedSeat.GetCablePivot(), Span->Tangent(Alpha), Span->RadiusCm))
        {
            ClipTransfer = {};
            return false;
        }
        if (HeldClips[Hand].IsSet())
        {
            const double Travel = FVector::Distance(Pose.GetLocation(), Action.Passage.Sample(1.0).Clip.GetLocation());
            Action.ApproachSeconds = static_cast<float>(FMath::Clamp(0.24 + Travel / 210.0, 0.26, 0.64));
        }
        Action.PickedUpPose = Pose;
        Action.Phase = EClipPhase::Carry;
        Action.Time = 0;
        return true;
    };
    if (HeldClips[Hand].IsSet() && (Action.Hand != Hand || Action.Phase == EClipPhase::Reach))
    {
        const FTransform Pose = PoseInHand(Dt);
        if (Action.Hand == Hand && BeginCarry(Pose)) ClipVisualPhase[Hand] = 2;
        return Pose;
    }
    if (Action.Hand != Hand) return StepLiveHook(Dt);

    // Keep the visible wire crossing and the attachment event in order after a render stall.
    constexpr float MaxClipStepSeconds = 1.0f / 30;
    Action.Time += FMath::Min(Dt, MaxClipStepSeconds);
    if (Action.Phase == EClipPhase::Reach)
    {
        constexpr float ReachSeconds = 0.18f;
        constexpr float PickupSlideStart = 0.128f;
        constexpr float PickupSlideEnd = 0.163f;
        TOptional<double> HandStation;
        const int32 Other = 1 - Hand;
        if (!Action.bAttaching && Action.Time > PickupSlideStart && State.clips[Other] == State.clips[Hand])
        {
            if (!Action.PickupStation.IsSet())
            {
                const double Station = Lanyards[Hand].GetCableDistance();
                const double FromNeighbor = Station - Lanyards[Other].GetCableDistance();
                const double Crowding = 1.0 - FMath::SmoothStep(8.0, 13.0, FMath::Abs(FromNeighbor));
                // Take the clip's weight and slide it just far enough to clear the neighboring sleeve.
                const double Direction = FMath::IsNearlyZero(FromNeighbor) ? (Hand == 0 ? -1.0 : 1.0) : FMath::Sign(FromNeighbor);
                Action.PickupStation = Station;
                Action.PickupSlide = 3.5 * Crowding * Direction;
            }
            if (!FMath::IsNearlyZero(Action.PickupSlide))
                HandStation = Action.PickupStation.GetValue()
                    + Action.PickupSlide * FMath::SmoothStep(PickupSlideStart, PickupSlideEnd, Action.Time);
        }
        const FTransform Pose = StepLiveHook(Dt, HandStation);
        const float Blend = FMath::SmoothStep(0.f, ReachSeconds, Action.Time);
        ClipVisualPhase[Hand] = 1;
        ClipGripBlend[Hand] = Blend;
        if (!Action.bAttaching)
            ClipWireGrip[Hand] = SeatedWireGrip(Pose, LiveSpan()->Tangent(Lanyards[Hand].GetCableAlpha()), Hand)
                * FMath::SmoothStep(0.78f, 0.994f, Blend);
        // Finish the approach arc as the fingers cup the spine before the hand takes control.
        const float SeatEnd = Action.bAttaching ? 1.f : static_cast<float>(FFerrataHandTransition::SeatedReachBlendEnd);
        const double SeatBlend = FMath::SmoothStep(0.92f, SeatEnd, Blend);
        // The hand approaches from outside the spine as it takes the clip's weight.
        const double GuideWeight = Action.bAttaching
            ? FMath::SmoothStep(0.82f, 0.928f, Blend) * (1.0 - FMath::SmoothStep(0.944f, 0.996f, Blend))
            : FMath::SmoothStep(0.81f, 0.926f, Blend) * (1.0 - FMath::SmoothStep(0.94f, SeatEnd, Blend));
        // A clip seated on the wire presents its spine differently from a hanging free clip.
        const double Side = Hand == 0 ? -1.0 : 1.0;
        const FVector LocalClearance = Action.bAttaching ? FVector(2.0 * Side, -2.5, -0.7) : FVector(2.1 * Side, -3.0, -0.3);
        const FVector PickupClearance = Pose.TransformVectorNoScale(LocalClearance) * GuideWeight;
        HandTarget = FollowClipHandArc(Action.HandStart, Spine(Pose), ClipHandArc(Pose, Hand, 14.0) * (1.0 - SeatBlend),
            FMath::Lerp(static_cast<double>(Blend), 1.0, SeatBlend), Blend,
            BodyFacing.GetForwardVector(), Environment, PickupClearance);
        if (Action.Time >= ReachSeconds) BeginCarry(Pose);
        return Pose;
    }
    if (Action.Phase == EClipPhase::Return)
    {
        constexpr float ReturnSeconds = 0.14f;
        constexpr float SweepClearSeconds = 0.11f;
        const FTransform Pose = StepLiveHook(Dt);
        const float Blend = FMath::SmoothStep(0.f, ReturnSeconds, Action.Time);
        // Move away from the clip first, then settle the hand back onto the staple.
        const float ArcBlend = FMath::SmoothStep(0.f, SweepClearSeconds, Action.Time);
        ClipVisualPhase[Hand] = Action.Time < ReturnSeconds ? 3 : 0;
        ClipGripBlend[Hand] = 1.f - Blend;
        // Lift over the webbing while the hand passes the harness.
        const double Lift = 2.5 * FMath::SmoothStep(0.25f, 0.54f, Blend) * (1.f - FMath::SmoothStep(0.72f, 1.f, Blend));
        HandTarget = FollowClipHandArc(Spine(Action.ReleasePose), HandContacts[Hand],
            ClipHandArc(Action.ReleasePose, Hand, 26.0), Blend, ArcBlend, BodyFacing.GetForwardVector(), Environment,
            FVector::UpVector * Lift);
        if (Action.Time >= ReturnSeconds) ClipTransfer = {};
        return Pose;
    }

    const auto* Span = Environment->GetCableSpan(Action.Span);
    const FVector WirePoint = Action.ReservedSeat.GetCablePivot();
    const double CableAlpha = Action.ReservedSeat.GetCableAlpha();
    const FVector Axis = Span->Tangent(CableAlpha);
    const FFerrataClipPassage& Passage = Action.Passage;

    constexpr float AttachPassSeconds = 0.30f;
    constexpr float DetachPassSeconds = 0.32f;
    const float ApproachSeconds = Action.ApproachSeconds;
    const float CarrySeconds = Action.bAttaching ? ApproachSeconds + AttachPassSeconds : DetachPassSeconds;
    bool bAtClearLimit = false;
    if (!Action.bAttaching && !Action.bCommitted)
    {
        // Even after a slow frame the renderer sees the wire clear the open
        // mouth before a spring-driven latch can hide the detachment.
        const double ClearProgress = FMath::Lerp(Passage.GetExitProgress(), FFerrataClipPassage::CloseOutsideProgress, 0.12);
        const float ClearSeconds = static_cast<float>(ClearProgress * DetachPassSeconds);
        bAtClearLimit = Action.Time >= ClearSeconds;
        Action.Time = FMath::Min(Action.Time, ClearSeconds);
    }
    FTransform Pose;
    if (Action.bAttaching && Action.Time < ApproachSeconds)
    {
        Pose = CarryToGate(Action.PickedUpPose, Passage.Sample(1.0).Clip, WirePoint, Axis, Action.Time / ApproachSeconds,
            HeldClips[Hand].IsSet());
    }
    else
    {
        const double PassageProgress = Action.bAttaching
            ? 1.0 - (Action.Time - ApproachSeconds) / AttachPassSeconds : Action.Time / DetachPassSeconds;
        const auto GatePose = Passage.Sample(PassageProgress, Action.bAttaching);
        Pose = GatePose.Clip;
        ClipGateAngles[Hand] = GatePose.GateAngleDegrees;
        if (!Action.bAttaching)
            // Ease out of the seated wrap as the clip turns to present its gate.
            ClipWireGrip[Hand] = SeatedWireGrip(Action.PickedUpPose, Axis, Hand)
                * (1.f - FMath::SmoothStep(0.020f, 0.125f, Action.Time));
        const bool bContact = Action.bAttaching ? GatePose.bClosedOnWire : GatePose.bWireClear;
        if (bContact && !Action.bCommitted)
        {
            // Use the real centerline on either side of the seat, including bends.
            constexpr int32 Pieces = FFerrataCableSpan::Pieces;
            const int32 SeatPiece = FMath::Min(FMath::FloorToInt32(CableAlpha * Pieces), Pieces - 1);
            double Clearance = TNumericLimits<double>::Max();
            for (int32 Piece = FMath::Max(0, SeatPiece - 1); Piece <= FMath::Min(Pieces - 1, SeatPiece + 1); ++Piece)
            {
                Clearance = FMath::Min(Clearance, FerrataCarabiner::MeasureWireGap(GatePose,
                    Span->Sample(static_cast<double>(Piece) / Pieces), Span->Sample(static_cast<double>(Piece + 1) / Pieces), Span->RadiusCm));
            }
            if (Clearance >= 0) Action.bCommitted = Climb.CommitClip(Hand, Destination);
        }
    }
    const bool bLatched = Action.bAttaching && Action.bCommitted;
    // A re-latched clip takes its own weight. After detachment the same glove keeps it.
    if (bLatched || Action.Time >= CarrySeconds || (bAtClearLimit && !Action.bCommitted))
    {
        if (!Action.bCommitted)
        {
            AbortClipTransfer();
            return HeldClips[Hand].IsSet() ? PoseInHand(0) : StepLiveHook(0);
        }
        if (Action.bAttaching)
        {
            Lanyards[Hand].AdoptCableSeat(Pose, Span, CableAlpha, Pin);
            HeldClips[Hand].Reset();
            Action.ReleasePose = Pose;
            Action.Phase = EClipPhase::Return;
            Action.Time = 0;
        }
        else
        {
            Lanyards[Hand].ReleaseHook(Pose, Pin, FVector::ZeroVector,
                Environment->GetCableSpan(Action.Span - 1), Environment->GetCableSpan(Action.Span + 1));
            HoldDetachedClip(Hand, Pose, ClipGateAngles[Hand]);
            ClipTransfer = {};
        }
    }
    ClipVisualPhase[Hand] = 2;
    ClipGripBlend[Hand] = 1;
    HandTarget = Spine(Pose);
    return Pose;
}

void AFerrataPawn::FollowBridgeHandlines(int32 Bridge)
{
    namespace Route = vf::valdeon;
    const FVector Forward = ToUnrealVector(Route::BridgeForward(Bridge));
    const FVector Near = ToUnrealVector(Route::Bridge(Bridge).near);
    const double Along = FVector::DotProduct(CameraPosition - Near, Forward);
    const double Length = Route::BridgeLength(Bridge);
    const double Yaw = Forward.Rotation().Yaw;
    HandReachPhase = 0;
    HandBodyRow = Climb.State().row;
    for (int32 Hand = 0; Hand < 2; ++Hand)
    {
        const int32 Side = Hand == 0 ? -1 : 1;
        const double Ahead = Hand == 0 ? 22.0 : 35.0;
        HandContacts[Hand] = ToUnrealVector(Route::BridgeRail(Bridge, (Along + Ahead) / Length, Side,
            Environment->GetBridgeDeflection(Bridge)));
        HandSupportRows[Hand] = HandBodyRow;
        HandRelease[Hand] = HandRockBlend[Hand] = 0;
        HandGripYaw[Hand] = static_cast<float>(Yaw + Side * 90.0);
    }
}

void AFerrataPawn::RelaxWalkingHands(float Dt)
{
    const auto& State = Climb.State();
    const double Swing = 13.0 * StepAnimation * FMath::Sin(State.elapsed * 9.0);
    HandReachPhase = 0;
    HandBodyRow = State.row;
    for (int32 Hand = 0; Hand < 2; ++Hand)
    {
        const double Side = Hand == 0 ? -1.0 : 1.0;
        const FVector AtHip(24.0 + Side * Swing, Side * 28.0, -102.0 + 0.25 * FMath::Abs(Swing));
        const FVector Target = CameraPosition + BodyFacing.RotateVector(AtHip);
        HandContacts[Hand] = FMath::VInterpTo(HandContacts[Hand], Target, Dt, 14.0);
        HandSupportRows[Hand] = INDEX_NONE;
        HandRockBlend[Hand] = 0.0f;
        HandRelease[Hand] = 0.8f;
        HandGripYaw[Hand] = static_cast<float>(BodyFacing.Rotator().Yaw + Side * 42.0);
    }
}

void AFerrataPawn::UpdateGear(float Dt)
{
    const float PoseDt = FMath::Min(Dt, 0.125f);
    const auto& State = Climb.State();
    if (State.phase != vf::ClimbPhase::Climbing)
    {
        AbortClipTransfer();
        QueuedClips.Reset();
    }
    if (!bHandsInitialized || (State.phase != HandAnimationPhase && State.phase != vf::ClimbPhase::Complete))
        ResetHandReach(*Climb.GetHold(State.row));
    HandAnimationPhase = State.phase;
    const int32 Bridge = ActiveCourse == FerrataCourses::Valdeon && State.phase == vf::ClimbPhase::Climbing
        ? vf::valdeon::BridgeIndex(State.row) : INDEX_NONE;
    if (Bridge >= 0) FollowBridgeHandlines(Bridge);
    else if (State.phase == vf::ClimbPhase::Climbing && Climb.IsWalking(State.row)) RelaxWalkingHands(PoseDt);
    else AdvanceHandReach(PoseDt);
    if (State.phase == vf::ClimbPhase::Climbing) StartQueuedClip();

    const bool bHanging = State.phase == vf::ClimbPhase::Falling || State.phase == vf::ClimbPhase::Arrested;
    const bool bClimberVisible = Screen != EFerrataScreen::Region && Screen != EFerrataScreen::Courses
        && State.phase != vf::ClimbPhase::Dead;
    const FVector Pins[2] = {GetHarnessPin(0), GetHarnessPin(1)};
    const FVector HarnessCenter = (Pins[0] + Pins[1]) * 0.5;
    Harness->UpdatePose(Pins[0], Pins[1], bClimberVisible && ClimberArms->GetClothesMesh());
    FVector Targets[2];
    FTransform ClipPoses[2];
    FQuat GripRotations[2];
    FFerrataThumbGate ThumbGates[2];
    const FFerrataCableSpan* TransferSpans[2] = {};
    for (int32 Hand = 0; Hand < 2; ++Hand)
    {
        const int32 PreviousSpan = State.clips[Hand];
        FVector HandTarget;
        const FTransform Pose = ClipPoses[Hand] = PoseClip(Hand, PoseDt, HarnessCenter, bHanging, HandTarget);
        // Once the glove lets go, blend from its release orientation as the clip settles independently.
        GripRotations[Hand] = ClipVisualPhase[Hand] == 3 ? ClipTransfer.ReleasePose.GetRotation() : Pose.GetRotation();
        Gear[Hand]->SetWorldLocationAndRotation(Pose.GetLocation(), Pose.GetRotation());
        const auto Gate = FerrataCarabiner::GetGate(ClipGateAngles[Hand]);
        PoseCarabinerGate(Gear[Hand], ClipGateAngles[Hand]);
        ThumbGates[Hand].Start = Pose.TransformPosition(Gate.SleeveStart);
        ThumbGates[Hand].End = Pose.TransformPosition(Gate.SleeveEnd);
        ThumbGates[Hand].OpenDegrees = ClipGateAngles[Hand];
        TransferSpans[Hand] = ClipTransfer.Hand == Hand && Environment
            ? Environment->GetCableSpan(ClipTransfer.Span) : nullptr;
        if (bHanging && !IsClipInHand(Hand))
            HandTarget = CameraPosition + BodyFacing.RotateVector(FVector(35, Hand == 0 ? -24 : 24, -30));
        Targets[Hand] = HandPoseTargets[Hand] = HandTarget;
        if (PreviousSpan != State.clips[Hand])
        {
            const bool bAttached = State.clips[Hand] >= 0;
            PlayClick(bAttached);
            OnClipChanged(Hand, bAttached);
        }
    }

    FFerrataHandTransition Transition;
    const int32 ReachingHand = ClipTransfer.Hand;
    if (bClimberVisible && !bHanging && ReachingHand != INDEX_NONE
        && ClipGripBlend[ReachingHand] > 0.f && ClipGripBlend[ReachingHand] < 1.f)
    {
        using EKind = FFerrataHandObstacle::EKind;
        Transition.Side = ReachingHand;
        Transition.DeltaSeconds = PoseDt;
        if (ClipVisualPhase[ReachingHand] == 1)
        {
            Transition.bPickingUpFreeClip = ClipTransfer.bAttaching;
            Transition.ClipSpine = GetClipWorldPose(ReachingHand).TransformPosition(FerrataCarabiner::SpinePoint());
        }
        const auto Append = [&](const FVector& A, const FVector& B, double Radius, EKind Kind) {
            if (FMath::PointDistToSegmentSquared(Targets[ReachingHand], A, B) <= FMath::Square(24.0))
                Transition.Obstacles.Add({A, B, Radius, Kind});
        };
        for (int32 Hand = 0; Hand < 2; ++Hand)
        {
            const FTransform Pose = GetClipWorldPose(Hand);
            const EKind FrameKind = Hand == ReachingHand ? EKind::Frame : EKind::AdjacentClip;
            const EKind GateKind = Hand == ReachingHand ? EKind::Gate : EKind::AdjacentClip;
            FVector Previous = Pose.TransformPosition(FerrataCarabiner::BodyPoint(0));
            for (int32 Index = 1; Index < FerrataCarabiner::BodyPointCount; ++Index)
            {
                const FVector Point = Pose.TransformPosition(FerrataCarabiner::BodyPoint(Index));
                Append(Previous, Point, FerrataCarabiner::BodyRadius, FrameKind);
                Previous = Point;
            }
            const auto Gate = FerrataCarabiner::GetGate(ClipGateAngles[Hand]);
            Append(Pose.TransformPosition(Gate.Hinge), Pose.TransformPosition(Gate.Tip), FerrataCarabiner::GateRadius, GateKind);
            Append(ThumbGates[Hand].Start, ThumbGates[Hand].End, FerrataCarabiner::SleeveRadius, GateKind);
            const auto& Rope = RenderedTetherPoints[Hand];
            for (int32 Index = 1; Index < Rope.Num(); ++Index)
                Append(Rope[Index - 1], Rope[Index], FFerrataLanyard::RopeRadiusCm, EKind::Lanyard);
        }
        const TSet<int32> NearbySpans{State.clips[0], State.clips[1], ClipTransfer.Span, State.clipTargetSegment - 1,
                                     State.clipTargetSegment, State.clipTargetSegment + 1};
        for (int32 Index : NearbySpans)
        {
            const FFerrataCableSpan* Span = Environment->GetCableSpan(Index);
            if (!Span) continue;
            FVector Previous = Span->Sample(0.0);
            for (int32 Piece = 1; Piece <= FFerrataCableSpan::Pieces; ++Piece)
            {
                const FVector Point = Span->Sample(static_cast<double>(Piece) / FFerrataCableSpan::Pieces);
                Append(Previous, Point, Span->RadiusCm, EKind::Wire);
                Previous = Point;
            }
        }
    }
    const int32 FootingRow = ActiveCourse == FerrataCourses::Camaleno && (State.phase == vf::ClimbPhase::Climbing
        || State.phase == vf::ClimbPhase::Complete) ? State.row : INDEX_NONE;
    ClimberArms->UpdatePose(CameraPosition + BodyFacing.GetForwardVector() * TraverseLean, Targets[0], Targets[1],
        ClipGripBlend[0], ClipGripBlend[1], bHanging, bClimberVisible,
        HandRelease[0] * (1 - ClipGripBlend[0]), HandRelease[1] * (1 - ClipGripBlend[1]),
        GripRotations[0], GripRotations[1], ThumbGates[0], ThumbGates[1],
        HandRockBlend[0], HandRockBlend[1], HandGripYaw[0], HandGripYaw[1],
        HarnessCenter - BodyFacing.RotateVector(FVector(UFerrataHarness::OutletForwardCm, 0, 0)), BodyFacing,
        Transition, ClipWireGrip[0], ClipWireGrip[1], FootingRow, PoseDt);
    FFerrataRopeObstacle GloveObstacles[2 * UFerrataClimberArms::RopeObstaclesPerGlove];
    const bool bGearInHands = ReachingHand != INDEX_NONE || IsClipInHand(0) || IsClipInHand(1);
    double ThumbClearance[2] = {};
    for (int32 Side = 0; Side < 2; ++Side)
        if (ClipVisualPhase[Side] == 3)
        {
            const double Return = 1.0 - ClipGripBlend[Side];
            ThumbClearance[Side] = FMath::SmoothStep(0.25, 0.54, Return) * (1.0 - FMath::SmoothStep(0.72, 1.0, Return));
        }
    const bool bGlovesPosed = bGearInHands && ClimberArms->ReadRopeObstacles(GloveObstacles, ThumbClearance);
    const int32 FirstRope = ReachingHand == 0 || (ReachingHand == INDEX_NONE && IsClipInHand(0)) ? 1 : 0;
    for (int32 Index = 0; Index < 2; ++Index)
    {
        // Pose the supporting tether first so the clip being moved can use its fresh path.
        const int32 Hand = (FirstRope + Index) % 2;
        const int32 Other = 1 - Hand;
        TArray<FFerrataRopeObstacle, TInlineAllocator<96>> RopeObstacles;
        if (bGlovesPosed) RopeObstacles.Append(GloveObstacles, UE_ARRAY_COUNT(GloveObstacles));
        if (bGearInHands)
        {
            const FTransform& Clip = ClipPoses[Other];
            const auto AddClipPart = [&](const FVector& A, const FVector& B, double Radius) {
                RopeObstacles.Add({Clip.TransformPosition(A), Clip.TransformPosition(B), Radius});
            };
            for (int32 Part = 1; Part < FerrataCarabiner::BodyPointCount; ++Part)
                AddClipPart(FerrataCarabiner::BodyPoint(Part - 1), FerrataCarabiner::BodyPoint(Part), FerrataCarabiner::BodyRadius);
            const auto Gate = FerrataCarabiner::GetGate(ClipGateAngles[Other]);
            AddClipPart(Gate.Hinge, Gate.Tip, FerrataCarabiner::GateRadius);
            AddClipPart(Gate.SleeveStart, Gate.SleeveEnd, FerrataCarabiner::SleeveRadius);

            const auto& Neighbor = RenderedTetherPoints[Other];
            if (Neighbor.Num() > 1)
            {
                const FVector PinShift = Pins[Other] - Neighbor[0];
                const FVector EyeShift = Clip.TransformPosition(FFerrataLanyard::HookEye()) - Neighbor.Last();
                FVector Last = Pins[Other];
                for (int32 Point = 1; Point < Neighbor.Num(); ++Point)
                {
                    const double Along = static_cast<double>(Point) / (Neighbor.Num() - 1);
                    const FVector Current = Neighbor[Point] + FMath::Lerp(PinShift, EyeShift, Along);
                    RopeObstacles.Add({Last, Current, FFerrataLanyard::RopeRadiusCm});
                    Last = Current;
                }
            }
        }
        auto& WorldRope = RenderedTetherPoints[Hand];
        Lanyards[Hand].StepRope(PoseDt, Pins[Hand], ClipPoses[Hand], bHanging && State.clips[Hand] >= 0, WorldRope,
            ClipGateAngles[Hand], TransferSpans[Hand], RopeObstacles);
        TArray<FVector> LocalRope = WorldRope;
        const FTransform& TetherTransform = Tethers[Hand]->GetComponentTransform();
        for (FVector& Point : LocalRope) Point = TetherTransform.InverseTransformPosition(Point);
        Tube(Tethers[Hand], LocalRope, FFerrataLanyard::RopeRadiusCm, 0, EGearProfile::Webbing);
    }
    ++GearPoseVersion;
}

void AFerrataPawn::TickSound()
{
    if(!WindWave || WindWave->GetAvailableAudioByteCount()>12000) return;
    TArray<int16> PCM;
    PCM.SetNumUninitialized(12000);
    const auto& State = Climb.State();
    const bool bClimbing = Screen == EFerrataScreen::Climbing;
    const bool bWindWarning = bClimbing && State.hazard == vf::HazardKind::Wind;
    // The field recording carries the steady air so the procedural gust can signal a wind hazard.
    const float Level = bWindWarning ? 0.09f : (MountainAmbience ? 0.f : 0.025f);
    const float BuzzLevel = bClimbing && State.hazard == vf::HazardKind::Insects
        ? (State.braced ? 0.004f : 0.009f) : 0.f;
    const float RainLevel = bClimbing && State.condition == vf::AttemptCondition::Wet
        ? 0.022f * FMath::Lerp(0.25f, 1.f, AmbientExposure) * FMath::Lerp(1.f, 0.10f, AmbientTunnel) : 0.f;
    const double RumbleLevel = bClimbing ? Climb.TremorStrength() * 0.23 : 0.0;
    float Low=0;
    for(auto& Sample:PCM)
    {
        NoiseSeed=1664525*NoiseSeed+1013904223;
        float N=static_cast<float>(NoiseSeed>>8)/8388607.5f-1;
        Low=Low*0.97f+N*0.03f;
        AudioPhase+=1.0/24000;
        float Gust=0.55f+0.25f*FMath::Sin(AudioPhase*0.7)+0.2f*FMath::Sin(AudioPhase*1.3);
        const float Buzz=BuzzLevel*(FMath::Sin(AudioPhase*UE_TWO_PI*183)
            +0.35f*FMath::Sin(AudioPhase*UE_TWO_PI*367))*(0.7f+0.3f*FMath::Sin(AudioPhase*5.3));
        const double Rumble = RumbleLevel * (FMath::Sin(AudioPhase * UE_TWO_PI * 36) * 0.45
            + FMath::Sin(AudioPhase * UE_TWO_PI * 61) * 0.15 + Low * 3.0);
        Sample=static_cast<int16>(FMath::Clamp((Low*2+N*0.08f)*Level*Gust+Buzz+(N-Low)*RainLevel+Rumble,-1.0,1.0)*32767);
    }
    WindWave->QueueAudio(reinterpret_cast<const uint8*>(PCM.GetData()),PCM.Num()*sizeof(int16));
}

void AFerrataPawn::PlayClick(bool bAttached)
{
    DuckAmbienceForClick();
    auto* Wave=NewObject<USoundWaveProcedural>(this);
    Wave->SetSampleRate(24000); Wave->NumChannels=1; Wave->Duration=0.14f;
    TArray<int16> PCM; PCM.SetNumUninitialized(3360);
    for(int32 I=0;I<PCM.Num();++I)
    {
        double T=I/24000.0;
        double Click=(FMath::Sin(T*(bAttached?5200:3800)*UE_TWO_PI)+FMath::Sin(T*7400*UE_TWO_PI)*0.3)*FMath::Exp(-T*70);
        PCM[I]=static_cast<int16>(Click*6000);
    }
    Wave->QueueAudio(reinterpret_cast<const uint8*>(PCM.GetData()),PCM.Num()*sizeof(int16));
    if (UAudioComponent* ClickAudio = UGameplayStatics::SpawnSound2D(this, Wave, 0.45f))
    {
        // The procedural wave supplies silence after its queued samples run out.
        ClickAudio->StopDelayed(Wave->Duration);
    }
}
