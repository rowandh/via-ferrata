#include "FerrataClimberArms.h"
#include "FerrataLanyard.h"
#include "FerrataCarabiner.h"
#include "FerrataEnvironment.h"
#include "Distance/DistSegment3Triangle3.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "GameFramework/Actor.h"
#include "Materials/MaterialInterface.h"
#include "ProceduralMeshComponent.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkinWeightVertexBuffer.h"
#include "StaticMeshResources.h"

namespace
{
const FVector HipPivot(0, 0, -3.0);

struct FClipFingerPose
{
    double CurlDegrees[3];
    double SplayDegrees;
    double CurlPlaneDegrees;
};

// Fit the skinned digits to the spine, leaving the opening available for the wire.
// The right glove mirrors this wrap across the plane of its carabiner.
constexpr FClipFingerPose ClipFingerPoses[4] = {
    {{81.5, 116, 32}, -15, 4}, {{28.5, 63.5, 75.5}, -9, 18},
    {{101.5, 100, 94.5}, -8, 11.5}, {{108, 120, 100}, -3.5, -18}
};

// CMC opposition, CMC abduction, MCP flexion and IP flexion, respectively.
// Relax around the spine between transfers and press the sleeve as it opens.
const FVector4 RelaxedClipThumb(26, -37.5, 28, 9);
const FVector4 PressingClipThumb(40, -40.5, 43.5, 10);
const FVector4 GrippingStapleThumb(34.5, -4, 55, 42);
const FVector4 ReachingStapleThumb(35, 10, 55, 39);

constexpr double KnuckleSetbackCm = 2.8;
constexpr double KnuckleAdvanceCm = 0.6;
constexpr double RockFingerCurl[4][3] = {{8, 23, 17}, {9, 25, 18}, {11, 27, 19}, {15, 29, 20}};
constexpr double RockFingerSplay[4] = {-3, 0, 3, 7};
constexpr double RockPadRadiusCm = 0.90;
constexpr double RockSkinClearanceCm = 0.30;

struct FRockContactFit
{
    FQuat Rotation = FQuat::Identity;
    double DepthShift = 0.0;
};

FRockContactFit FitRockContact(const AFerrataEnvironment& Environment, TConstArrayView<FVector> Skin,
    const FVector& Anchor, const FVector& IntoWall, const FVector& CurlAxis, const FVector& Normal)
{
    FRockContactFit Best;
    double BestScore = TNumericLimits<double>::Max();
    const auto TryPose = [&](double Pitch, double Turn) {
        const FQuat Rotation = FQuat(Normal, FMath::DegreesToRadians(Turn))
            * FQuat(CurlAxis, FMath::DegreesToRadians(Pitch));
        double Clearance = TNumericLimits<double>::Max();
        double PadClearance = TNumericLimits<double>::Max();
        for (const FVector& Vertex : Skin)
        {
            const FVector Offset = Rotation.RotateVector(Vertex - Anchor);
            double Distance = 0.0;
            if (!Environment.SampleClimbingSurface(Anchor + Offset, IntoWall, Distance, EFerrataSurfaceDetail::Handhold))
                continue;
            Clearance = FMath::Min(Clearance, Distance);
            if (FVector::VectorPlaneProject(Offset, IntoWall).SizeSquared() <= FMath::Square(9.0))
                PadClearance = FMath::Min(PadClearance, Distance);
        }
        if (PadClearance == TNumericLimits<double>::Max()) return;
        // Seat the nearest part of the imported skin while keeping the contact near the authored hold.
        const double Shift = FMath::Clamp(Clearance - RockSkinClearanceCm, -15.0, 15.0);
        const double Score = FMath::Abs(PadClearance - Shift - RockSkinClearanceCm) * 3.0
            + FMath::Max(0.0, Shift - Clearance) * 12.0
            + FMath::Abs(Shift) * 0.09 + (FMath::Abs(Pitch) + FMath::Abs(Turn)) * 0.018;
        if (Score < BestScore)
        {
            BestScore = Score;
            Best = {Rotation, Shift};
        }
    };
    TryPose(0.0, 0.0);
    if (BestScore <= 0.42) return Best;
    for (const double Pitch : {14.0, 26.0, 38.0, -14.0, -26.0}) TryPose(Pitch, 0.0);
    if (BestScore <= 1.2) return Best;
    for (const double Turn : {-21.0, 21.0})
        for (const double Pitch : {12.0, 28.0, 44.0}) TryPose(Pitch, Turn);
    return Best;
}

FVector RockSurfaceNormal(const AFerrataEnvironment& Environment, const FVector& Grip, const FVector& IntoWall)
{
    constexpr double Step = 5.0;
    const auto SlopeAlong = [&](const FVector& Axis) {
        double Low = 0, High = 0;
        if (!Environment.SampleClimbingSurface(Grip - Axis * Step, IntoWall, Low, EFerrataSurfaceDetail::Handhold)
            || !Environment.SampleClimbingSurface(Grip + Axis * Step, IntoWall, High, EFerrataSurfaceDetail::Handhold)) return 0.0;
        return (High - Low) / (2.0 * Step);
    };
    const FVector Across = FVector::CrossProduct(FVector::UpVector, IntoWall);
    const FVector Slope = Across * SlopeAlong(Across) + FVector::UpVector * SlopeAlong(FVector::UpVector);
    return (IntoWall - Slope.GetClampedToMaxSize(1.3)).GetSafeNormal();
}

struct FHeldClipGrip
{
    FVector KnuckleShiftCm;
    FVector WristRotationDegrees;
    FVector PalmRotationDegrees;
    FClipFingerPose Fingers[4];
    FVector4 RelaxedThumb;
    FVector4 PressingThumb;
};

// Fit the imported palm and fingers together to the actual carabiner spine.
const FHeldClipGrip HeldClipGrip{
    FVector(-1.85, -1.01, 0.73),
    FVector(0.1, 6.1, -15.1),
    FVector(-1.4, 5.1, 5.2),
    {
        {{47, 86.6, 33.1}, -20.6, 6.7},
        {{99.5, 102.9, 72.2}, -36.8, 52},
        {{55.3, 63, 69.4}, -12.2, 11.2},
        {{113.4, 61.2, 91.6}, -6, 19},
    },
    FVector4(25.3, -36.0, 25.5, 6.8),
    FVector4(40.1, -38, 41.4, 10.3)
};

// Roll about the spine when the seated wire slopes into the ring finger.
// The thumb joint changes keep its pad on the sleeve during the roll.
const FVector SeatedWireWristDegrees(1.3, -5.9, 28.2);
const FVector SeatedWireSpineShiftCm(0.19, -0.11, -0.36);
const FVector4 SeatedWireThumbDegrees(4.5, -2.4, -7.5, -9.9);

FVector MirrorClipOffset(const FVector& Offset, double Mirror)
{
    return FVector(Offset.X * Mirror, Offset.Y, Offset.Z);
}

FQuat ClipFitRotation(const FVector& Degrees, const FQuat& ClipFrame, double Mirror, double Blend)
{
    // A reflected rotation axis reverses its Y and Z components.
    const FVector Axis(Degrees.X, Degrees.Y * Mirror, Degrees.Z * Mirror);
    return FQuat(ClipFrame.RotateVector(Axis.GetSafeNormal()), FMath::DegreesToRadians(Axis.Size() * Blend));
}

FVector RestLegPoint(FVector Point, bool bHanging)
{
    const double Leg = FMath::Clamp(-Point.Z / 84.0, 0., 1.);
    Point.X += (bHanging ? -5 : 12) * FMath::SmoothStep(.25, 1., Leg)
        + (bHanging ? 2 : 11) * FMath::Sin(UE_PI * Leg);
    Point.Y += FMath::Sign(Point.Y) * (bHanging ? 5 : 8) * Leg;
    Point.Z *= 1.035;
    return Point;
}

double LegBlend(double Height)
{
    return FMath::SmoothStep(3.0, 8.0, -Height);
}

double HipBlend(double Height)
{
    return FMath::SmoothStep(2.75, 5.35, -Height);
}

FVector TiltLegPoint(const FVector& Point, const FQuat& Tilt, double Blend)
{
    return FMath::Lerp(Point, HipPivot + Tilt.RotateVector(Point - HipPivot), Blend);
}
}

UFerrataClimberArms::UFerrataClimberArms()
{
    PrimaryComponentTick.bCanEverTick = false;
    SetCollisionEnabled(ECollisionEnabled::NoCollision);
    SetGenerateOverlapEvents(false);
    SetBoundsScale(3.0f);
}

bool UFerrataClimberArms::InitializeArms(AFerrataEnvironment* Environment)
{
    USkeletalMesh* Mesh = LoadObject<USkeletalMesh>(nullptr, TEXT("/Game/Scans/Arms/SK_ClimberArms.SK_ClimberArms"));
    if (!Mesh)
    {
        UE_LOG(LogTemp, Error, TEXT("Authored climber arms missing. Run Scripts/import_arms.py; no placeholder substituted."));
        SetVisibility(false);
        return false;
    }
    SetSkinnedAssetAndUpdate(Mesh);
    if (UMaterialInterface* Material = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Scans/Arms/M_ClimberArms.M_ClimberArms")))
        SetMaterial(0, Material);
    const FReferenceSkeleton& Skeleton = Mesh->GetRefSkeleton();
    ReferenceLocal = Skeleton.GetRefBonePose();
    ReferenceComponent.SetNum(ReferenceLocal.Num());
    Parents.SetNum(ReferenceLocal.Num());
    for (int32 I = 0; I < ReferenceLocal.Num(); ++I)
    {
        Parents[I] = Skeleton.GetParentIndex(I);
        ReferenceComponent[I] = Parents[I] == INDEX_NONE ? ReferenceLocal[I] : ReferenceLocal[I] * ReferenceComponent[Parents[I]];
    }
    for (int32 Side = 0; Side < 2; ++Side)
    {
        const FString Prefix = Side == 0 ? TEXT("L_") : TEXT("R_");
        const TCHAR* Names[] = {TEXT("arm"), TEXT("elbow"), TEXT("wrist")};
        for (int32 Joint = 0; Joint < 3; ++Joint)
        {
            ArmBones[Side][Joint] = Skeleton.FindBoneIndex(FName(*(Prefix + Names[Joint])));
            if (ArmBones[Side][Joint] == INDEX_NONE)
            {
                UE_LOG(LogTemp, Error, TEXT("Climber rig missing %s%s"), *Prefix, Names[Joint]);
                SetVisibility(false);
                return false;
            }
        }
        const TCHAR* Fingers[] = {TEXT("thumb"), TEXT("point"), TEXT("middle"), TEXT("ring"), TEXT("pink")};
        for (int32 Finger = 0; Finger < UE_ARRAY_COUNT(Fingers); ++Finger)
            for (int32 Joint = 0; Joint < 4; ++Joint)
            {
                int32& Bone = FingerBones[Side][Finger][Joint];
                Bone = Skeleton.FindBoneIndex(FName(*FString::Printf(TEXT("%s%s%d"), *Prefix, Fingers[Finger], Joint + 1)));
                if (Bone == INDEX_NONE)
                {
                    UE_LOG(LogTemp, Error, TEXT("Climber rig is missing an authored finger joint"));
                    SetVisibility(false);
                    return false;
                }
            }
    }
    CacheHandSurfaces();
    bReady = true;
    ClothesEnvironment = Environment;
    InitializeClothes();
    return true;
}

void UFerrataClimberArms::InitializeClothes()
{
    UStaticMesh* Source = LoadObject<UStaticMesh>(nullptr,
        TEXT("/Game/Scans/ClimberBody/SM_ClimberBody.SM_ClimberBody"), nullptr, LOAD_NoWarn);
    if (!Source || !GetOwner()) return;
    const FStaticMeshRenderData* Data = Source->GetRenderData();
    if (!Data || Data->LODResources.IsEmpty()) return;
    const FStaticMeshLODResources& LOD = Data->LODResources[0];
    const FPositionVertexBuffer& Positions = LOD.VertexBuffers.PositionVertexBuffer;
    const FStaticMeshVertexBuffer& Attributes = LOD.VertexBuffers.StaticMeshVertexBuffer;
    const FIndexArrayView SourceIndices = LOD.IndexBuffer.GetArrayView();
    if (!Positions.GetVertexData() || !Attributes.GetTangentData() || !Attributes.GetTexCoordData()
        || SourceIndices.Num() == 0)
    {
        UE_LOG(LogTemp, Warning, TEXT("Climber clothes require retained CPU mesh data. Run import_climber_body.py."));
        return;
    }

    Clothes = NewObject<UProceduralMeshComponent>(GetOwner(), TEXT("ClimberClothes"), RF_Transient);
    GetOwner()->AddInstanceComponent(Clothes);
    Clothes->SetupAttachment(this);
    Clothes->SetAbsolute(true, true, true);
    Clothes->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Clothes->SetGenerateOverlapEvents(false);
    Clothes->SetCanEverAffectNavigation(false);
    Clothes->SetCastShadow(false);
    Clothes->SetReceivesDecals(false);
    Clothes->SetVisibility(false);
    Clothes->RegisterComponent();

    // The source importer uses +Y forward. Use the same forward axis as the climbing rig.
    const FQuat SourceFacing(FVector::UpVector, -UE_HALF_PI);
    for (const FStaticMeshSection& Section : LOD.Sections)
    {
        const int32 SectionIndex = ClothesSections.AddDefaulted();
        FClothesSection& Clothing = ClothesSections[SectionIndex];
        const UMaterialInterface* Material = Source->GetMaterial(Section.MaterialIndex);
        Clothing.bBoots = Material && Material->GetName().Contains(TEXT("Climber_Boots"));
        TArray<int32> Remap;
        Remap.Init(INDEX_NONE, Positions.GetNumVertices());
        TArray<int32> Indices;
        TArray<FVector> Points, Normals;
        TArray<FProcMeshTangent> Tangents;
        for (uint32 I = Section.FirstIndex; I < Section.FirstIndex + Section.NumTriangles * 3; ++I)
        {
            const uint32 Vertex = SourceIndices[I];
            int32& Local = Remap[Vertex];
            if (Local == INDEX_NONE)
            {
                const FVector4f SourceNormal = Attributes.VertexTangentZ(Vertex);
                const FVector4f SourceTangent = Attributes.VertexTangentX(Vertex);
                FClothesVertex Fit {
                    SourceFacing.RotateVector(FVector(Positions.VertexPosition(Vertex))),
                    SourceFacing.RotateVector(FVector(SourceNormal.X, SourceNormal.Y, SourceNormal.Z)),
                    SourceFacing.RotateVector(FVector(SourceTangent.X, SourceTangent.Y, SourceTangent.Z)),
                    SourceNormal.W < 0
                };
                const double Radius = FVector2D(Fit.Position.X / 14.5, Fit.Position.Y / 18.5).Size();
                const double WaistBlend = 1 - FMath::SmoothStep(5.0, 16.0, FMath::Abs(Fit.Position.Z));
                const double Cinch = FMath::Lerp(1., 1. / FMath::Max(1., Radius), WaistBlend);
                Fit.Position.X *= Cinch;
                Fit.Position.Y *= Cinch;
                Local = Clothing.Reference.Add(Fit);
                Clothing.UV.Add(FVector2D(Attributes.GetVertexUV(Vertex, 0)));
                Points.Add(Fit.Position);
                Normals.Add(Fit.Normal);
                Tangents.Emplace(Fit.Tangent, Fit.bFlipTangent);
            }
            Indices.Add(Local);
        }
        Clothes->CreateMeshSection_LinearColor(SectionIndex, Points, Indices, Normals, Clothing.UV, {}, Tangents, false);
        Clothes->SetMaterial(SectionIndex, Source->GetMaterial(Section.MaterialIndex));
    }
    SampleSleeveOpenings();
    CacheLegProbes();
    CacheLegRigs();
    UE_LOG(LogTemp, Display, TEXT("VIA FERRATA: fitted textured climber clothes from %d authored material sections with %d and %d sleeve samples"),
        ClothesSections.Num(), SleeveOpenings[0].Ring.Reference.Num(), SleeveOpenings[1].Ring.Reference.Num());
}

void UFerrataClimberArms::CacheLegProbes()
{
    for (int32 Pose = 0; Pose < 2; ++Pose)
    {
        TMap<FIntPoint, FVector> Front;
        for (const FClothesSection& Section : ClothesSections)
            for (const FClothesVertex& Vertex : Section.Reference)
            {
                if (Vertex.Position.Z >= 0) continue;
                const FVector Point = RestLegPoint(Vertex.Position, Pose != 0);
                const FIntPoint Cell(FMath::Clamp(FMath::FloorToInt32((Point.Y + 25) / 12.5), 0, 3),
                    FMath::FloorToInt32(FMath::Max(-Point.Z-3.0, 0.0) / 9.0));
                FVector* Existing = Front.Find(Cell);
                if (!Existing || Point.X > Existing->X) Front.Add(Cell, Point);
            }
        Front.GenerateValueArray(LegProbes[Pose]);
    }
}

UFerrataClimberArms::FLegPose UFerrataClimberArms::ResolveLegPose(const FVector& Waist, bool bHanging)
{
    const AFerrataEnvironment* Environment = ClothesEnvironment.Get();
    if (!Environment || LegProbes[bHanging].IsEmpty()) return {};
    const FQuat Facing = GetComponentQuat();
    const FVector Forward = Facing.GetForwardVector();
    // Stationary poses repeat across many frames. Avoid resampling a fixed set of rays.
    if (bLegPoseReady && bLastPoseHanging == bHanging && Forward.Equals(LastLegForward, 0.002)
        && FVector::DistSquared(Waist, LastLegWaist) < FMath::Square(.35))
        return LastLegPose;

    FLegPose Best{0, TNumericLimits<double>::Max()};
    for (int32 Angle = 0; Angle <= 70; Angle += 5)
    {
        const FQuat Tilt(FVector::RightVector, FMath::DegreesToRadians(static_cast<double>(Angle)));
        double Retreat = 0;
        for (const FVector& Probe : LegProbes[bHanging])
        {
            const double Weight = HipBlend(Probe.Z);
            const FVector Point = Waist + Facing.RotateVector(TiltLegPoint(Probe, Tilt, LegBlend(Probe.Z)));
            double Distance = 0;
            if (!Environment->SampleClimbingSurface(Point, Forward, Distance)) continue;
            // The query mesh approximates the visible Raw edge. Leave clearance for its protrusions.
            const double Clearance = FMath::Lerp(1., 9., Weight);
            Retreat = FMath::Max(Retreat, (Clearance - Distance) / FMath::Max(Weight, .065));
        }
        if (Retreat < Best.HipRetreatCm) Best = {static_cast<double>(Angle), Retreat};
        if (Retreat <= 17.0) break;
    }
    Best.HipRetreatCm = FMath::Min(24.0, Best.HipRetreatCm);
    bLegPoseReady = true;
    bLastPoseHanging = bHanging;
    LastLegWaist = Waist;
    LastLegForward = Forward;
    LastLegPose = Best;
    return Best;
}

void UFerrataClimberArms::SampleSleeveOpenings()
{
    const FSkeletalMeshRenderData* Data = GetSkinnedAsset()->GetResourceForRendering();
    const FSkinWeightVertexBuffer* Weights = GetSkinWeightBuffer(0);
    if (!Data || Data->LODRenderData.IsEmpty() || !Weights) return;
    const FSkeletalMeshLODRenderData& LOD = Data->LODRenderData[0];
    const auto& Positions = LOD.StaticVertexBuffers.PositionVertexBuffer;
    const auto& Attributes = LOD.StaticVertexBuffers.StaticMeshVertexBuffer;
    const auto* Indices = LOD.MultiSizeIndexContainer.GetIndexBuffer();
    if (!Positions.GetVertexData() || !Attributes.GetTangentData() || !Attributes.GetTexCoordData()
        || !Weights->GetDataVertexBuffer()->GetWeightData() || !Indices) return;

    for (int32 Side = 0; Side < 2; ++Side)
    {
        const FTransform& Root = ReferenceComponent[ArmBones[Side][0]];
        const FVector Out = (ReferenceComponent[ArmBones[Side][1]].GetLocation() - Root.GetLocation()).GetSafeNormal();
        TArray<FVector> CapVertices;
        TMap<FIntPoint, int32> CapEdges;
        FVector CapNormal = FVector::ZeroVector;
        for (int32 I = 0; I + 2 < Indices->Num(); I += 3)
        {
            const FVector A(Positions.VertexPosition(Indices->Get(I)));
            const FVector B(Positions.VertexPosition(Indices->Get(I + 1)));
            const FVector C(Positions.VertexPosition(Indices->Get(I + 2)));
            if (FVector::DistSquared((A + B + C) / 3, Root.GetLocation()) > FMath::Square(16.0)) continue;
            if (FMath::Max3(FVector::DotProduct(A - Root.GetLocation(), Out),
                FVector::DotProduct(B - Root.GetLocation(), Out), FVector::DotProduct(C - Root.GetLocation(), Out)) > 10.5)
                continue;
            const FVector Normal = FVector::CrossProduct(C - A, B - A);
            // The authored cap is oblique to the upper bone, so a perpendicular plane would cut the rim.
            const double Alignment = FVector::DotProduct(Normal.GetSafeNormal(), Out);
            if (FMath::Abs(Alignment) <= .70) continue;
            CapNormal += Alignment < 0 ? Normal : -Normal;

            int32 Triangle[3];
            int32 Corner = 0;
            for (const FVector& Point : {A, B, C})
            {
                int32 Local = CapVertices.IndexOfByPredicate([&Point](const FVector& Existing) {
                    return Existing.Equals(Point, .003);
                });
                if (Local == INDEX_NONE) Local = CapVertices.Add(Point);
                Triangle[Corner++] = Local;
            }
            for (int32 Edge = 0; Edge < 3; ++Edge)
            {
                const int32 AIndex = Triangle[Edge], BIndex = Triangle[(Edge + 1) % 3];
                ++CapEdges.FindOrAdd(FIntPoint(FMath::Min(AIndex, BIndex), FMath::Max(AIndex, BIndex)));
            }
        }
        TArray<int32> Boundary;
        TArray<int32> Degrees;
        Degrees.SetNumZeroed(CapVertices.Num());
        for (const auto& Edge : CapEdges)
        {
            if (Edge.Value != 1) continue;
            Boundary.AddUnique(Edge.Key.X);
            Boundary.AddUnique(Edge.Key.Y);
            ++Degrees[Edge.Key.X];
            ++Degrees[Edge.Key.Y];
        }
        if (Boundary.Num() < 8 || Boundary.ContainsByPredicate([&Degrees](int32 I) { return Degrees[I] != 2; }))
        {
            UE_LOG(LogTemp, Warning, TEXT("Climber sleeve %d has no closed authored cap boundary"), Side);
            continue;
        }
        FVector Center = FVector::ZeroVector;
        for (const int32 Vertex : Boundary) Center += CapVertices[Vertex];
        Center /= Boundary.Num();
        const FVector In = CapNormal.GetSafeNormal();
        const FVector Axis = FVector::VectorPlaneProject(CapVertices[Boundary[0]] - Center, In).GetSafeNormal();
        const FVector Perp = FVector::CrossProduct(In, Axis);
        const auto Angle = [&](int32 I) {
            const FVector Delta = CapVertices[I] - Center;
            return FMath::Atan2(FVector::DotProduct(Delta, Perp), FVector::DotProduct(Delta, Axis));
        };
        Boundary.Sort([&Angle](int32 A, int32 B) { return Angle(A) < Angle(B); });
        FSleeveOpening& Opening = SleeveOpenings[Side];
        Opening.IntoBody = Root.InverseTransformVectorNoScale(In);
        for (const int32 RimVertex : Boundary)
        {
            const FVector Point = CapVertices[RimVertex];
            const FVector Radial = FVector::VectorPlaneProject(Point - Center, In).GetSafeNormal();
            uint32 Vertex = 0;
            double BestNormal = -2;
            const FSkelMeshRenderSection* SourceSection = nullptr;
            // Use the unbroken side-facing UV at a welded seam, rather than the capped face UV.
            for (const FSkelMeshRenderSection& Section : LOD.RenderSections)
                for (uint32 I = Section.BaseVertexIndex; I < Section.BaseVertexIndex + Section.NumVertices; ++I)
                {
                    if (!FVector(Positions.VertexPosition(I)).Equals(Point, .003)) continue;
                    const FVector4f N = Attributes.VertexTangentZ(I);
                    const double Score = FVector::DotProduct(FVector(N.X, N.Y, N.Z), Radial);
                    if (Score <= BestNormal) continue;
                    BestNormal = Score;
                    Vertex = I;
                    SourceSection = &Section;
                }
            if (!SourceSection) continue;
            const FVector4f Normal = Attributes.VertexTangentZ(Vertex);
            const FVector4f Tangent = Attributes.VertexTangentX(Vertex);
            Opening.Ring.Reference.Add({Root.InverseTransformPosition(Point),
                Root.InverseTransformVectorNoScale(FVector(Normal.X, Normal.Y, Normal.Z)),
                Root.InverseTransformVectorNoScale(FVector(Tangent.X, Tangent.Y, Tangent.Z)), Normal.W < 0});
            Opening.Ring.UV.Add(FVector2D(Attributes.GetVertexUV(Vertex, 0)));
            TArray<FSkinInfluence>& Influences = Opening.RimSkin.AddDefaulted_GetRef();
            for (int32 I = 0; I < Weights->GetMaxBoneInfluences(); ++I)
            {
                const double Weight = Weights->GetBoneWeight(Vertex, I) / 65535.0;
                const int32 Index = Weights->GetBoneIndex(Vertex, I);
                if (Weight <= 0 || !SourceSection->BoneMap.IsValidIndex(Index)) continue;
                const int32 Bone = SourceSection->BoneMap[Index];
                Influences.Add({Bone, ReferenceComponent[Bone].InverseTransformPosition(Point), Weight});
            }
        }
    }
}

void UFerrataClimberArms::ReadSleeveRim(int32 Side, TArray<FVector>& WorldRim) const
{
    const FSleeveOpening& Opening = SleeveOpenings[Side];
    WorldRim.Reset(Opening.RimSkin.Num());
    const FTransform& ToWorld = GetComponentTransform();
    for (const auto& Weights : Opening.RimSkin)
    {
        FVector Position = FVector::ZeroVector;
        for (const FSkinInfluence& Influence : Weights)
            Position += PoseComponent[Influence.Bone].TransformPosition(Influence.BoneLocalPosition) * Influence.Weight;
        WorldRim.Add(ToWorld.TransformPosition(Position));
    }
}

void UFerrataClimberArms::PoseSleeveConnection(int32 Side, const FVector& Socket)
{
    const FSleeveOpening& Opening = SleeveOpenings[Side];
    TArray<FVector> Rim;
    ReadSleeveRim(Side, Rim);
    const int32 Count = Rim.Num();
    if (!Count) return;
    const FTransform Upper = PoseComponent[ArmBones[Side][0]] * GetComponentTransform();
    const FTransform WorldToClothes = Clothes->GetComponentTransform().Inverse();
    FVector Begin = FVector::ZeroVector;
    for (FVector& Point : Rim)
    {
        Point = WorldToClothes.TransformPosition(Point);
        Begin += Point;
    }
    Begin /= Count;
    const FQuat ArmToClothes = WorldToClothes.GetRotation() * Upper.GetRotation();
    const FVector IntoBody = ArmToClothes.RotateVector(Opening.IntoBody);
    const FVector RimCenter = Begin;
    Begin -= IntoBody * .18;
    const double Handle = FMath::Clamp(FVector::Distance(Begin, Socket) * .26, 2.8, 8.0);
    const FVector NearArm = Begin + IntoBody * Handle;
    const FVector NearSocket = Socket + FVector::RightVector * (Side == 0 ? -Handle : Handle);

    constexpr int32 Rings = 8;
    TArray<FVector> Points, Normals;
    TArray<FVector2D> UV;
    TArray<FProcMeshTangent> Tangents;
    for (int32 Ring = 0; Ring <= Rings; ++Ring)
    {
        const double T = static_cast<double>(Ring) / Rings;
        const double U = 1.0 - T;
        const FVector Center = Begin * U * U * U + NearArm * (3.0 * U * U * T)
            + NearSocket * (3.0 * U * T * T) + Socket * T * T * T;
        const FVector Direction = ((NearArm - Begin) * U * U + (NearSocket - NearArm) * (2.0 * U * T)
            + (Socket - NearSocket) * T * T).GetSafeNormal(UE_SMALL_NUMBER, IntoBody);
        const FQuat Bend = FQuat::FindBetweenNormals(IntoBody, Direction);
        const double Shape = FMath::Lerp(1.016, .91, FMath::SmoothStep(0.0, 1.0, T));
        for (int32 I = 0; I < Count; ++I)
        {
            const FClothesVertex& Source = Opening.Ring.Reference[I];
            const FVector Offset = Rim[I] - RimCenter;
            Points.Add(Center + Bend.RotateVector(Offset) * Shape);
            Normals.Add(Bend.RotateVector(ArmToClothes.RotateVector(Source.Normal)));
            Tangents.Emplace(Bend.RotateVector(ArmToClothes.RotateVector(Source.Tangent)), Source.bFlipTangent);
            UV.Add(Opening.Ring.UV[I] + FVector2D(0, -.014 * T));
        }
    }
    const int32 Index = ClothesSections.Num() + Side;
    if (Clothes->GetProcMeshSection(Index))
    {
        Clothes->UpdateMeshSection_LinearColor(Index, Points, Normals, UV, {}, Tangents);
        return;
    }
    TArray<int32> Triangles;
    for (int32 Ring = 0; Ring < Rings; ++Ring)
        for (int32 I = 0; I < Count; ++I)
        {
            const int32 A = Ring * Count + I, B = Ring * Count + (I + 1) % Count;
            Triangles.Append({A, A + Count, B, B, A + Count, B + Count});
        }
    Clothes->CreateMeshSection_LinearColor(Index, Points, Triangles, Normals, UV, {}, Tangents, false);
    Clothes->SetMaterial(Index, GetMaterial(0));
}

void UFerrataClimberArms::SetClimberVisible(bool bVisible)
{
    SetVisibility(bReady && bVisible);
    if (Clothes) Clothes->SetVisibility(bVisible && bClothesPosed);
}

bool UFerrataClimberArms::ReadArmJoints(FVector (&Joints)[2][3]) const
{
    if (!bReady || !IsVisible()) return false;
    for (int32 Side = 0; Side < 2; ++Side)
        for (int32 Joint = 0; Joint < 3; ++Joint)
            Joints[Side][Joint] = GetComponentTransform().TransformPosition(PoseComponent[ArmBones[Side][Joint]].GetLocation());
    return true;
}

bool UFerrataClimberArms::ReadSleeveSeparation(double (&Gaps)[2]) const
{
    if (!bReady || !Clothes || !bClothesPosed) return false;
    const FTransform& ToWorld = Clothes->GetComponentTransform();
    for (int32 Side = 0; Side < 2; ++Side)
    {
        TArray<FVector> ArmRim;
        ReadSleeveRim(Side, ArmRim);
        const auto* Sleeve = Clothes->GetProcMeshSection(ClothesSections.Num() + Side);
        if (ArmRim.IsEmpty() || !Sleeve || Sleeve->ProcVertexBuffer.Num() < ArmRim.Num()) return false;
        Gaps[Side] = 0.0;
        for (int32 I = 0; I < ArmRim.Num(); ++I)
        {
            const FVector JacketRim = ToWorld.TransformPosition(Sleeve->ProcVertexBuffer[I].Position);
            Gaps[Side] = FMath::Max(Gaps[Side], FVector::Distance(ArmRim[I], JacketRim));
        }
    }
    return true;
}

bool UFerrataClimberArms::ReadRopeObstacles(FFerrataRopeObstacle (&Obstacles)[2 * RopeObstaclesPerGlove],
                                           const double (&ThumbClearance)[2]) const
{
    if (!bReady || !IsVisible()) return false;
    const FTransform& ToWorld = GetComponentTransform();
    const auto Position = [&](int32 Bone) { return ToWorld.TransformPosition(PoseComponent[Bone].GetLocation()); };
    // Use several narrow palm capsules so a round palm proxy does not block the clip eye.
    constexpr double Radii[5][3] = {{1.75, 1.35, 1.12}, {1.45, 1.17, 1.05}, {1.48, 1.23, 1.05},
                                   {1.43, 1.16, 0.99}, {1.15, 0.99, 0.89}};
    // Retain the visible bulge of the glove as the thumb opens past the harness.
    constexpr double OpenThumbPadding[3] = {0.68, 0.68, 0.0};
    for (int32 Side = 0; Side < 2; ++Side)
    {
        int32 Index = Side * RopeObstaclesPerGlove;
        const FVector Wrist = Position(ArmBones[Side][2]);
        for (int32 PalmLane : {1, 2, 4})
        {
            const FVector Knuckle = Position(FingerBones[Side][PalmLane][0]);
            Obstacles[Index++] = {FMath::Lerp(Wrist, Knuckle, 0.20), Knuckle, PalmLane == 2 ? 1.82 : 1.48};
        }
        const FVector ThumbBase = Position(FingerBones[Side][0][0]);
        Obstacles[Index++] = {FMath::Lerp(Wrist, ThumbBase, 0.20),
                              FMath::Lerp(ThumbBase, Position(FingerBones[Side][0][1]), 0.25), 2.40};
        for (int32 Finger = 0; Finger < 5; ++Finger)
            for (int32 Joint = 0; Joint < 3; ++Joint)
            {
                const double Radius = Radii[Finger][Joint] + (Finger == 0 ? ThumbClearance[Side] * OpenThumbPadding[Joint] : 0.0);
                Obstacles[Index++] = {Position(FingerBones[Side][Finger][Joint]), Position(FingerBones[Side][Finger][Joint + 1]), Radius};
            }
    }
    return true;
}

void UFerrataClimberArms::PoseClothes(const FVector& HarnessCenter, bool bHanging, int32 ClimbRow, float DeltaSeconds)
{
    if (!Clothes) return;
    const FTransform& ArmsToWorld = GetComponentTransform();
    const FQuat& Facing = ArmsToWorld.GetRotation();
    const FVector Waist = HarnessCenter - Facing.GetForwardVector() * WaistBehindHarnessCm;
    const FVector Left = ArmsToWorld.TransformPosition(PoseComponent[ArmBones[0][0]].GetLocation());
    const FVector Right = ArmsToWorld.TransformPosition(PoseComponent[ArmBones[1][0]].GetLocation());
    const FVector Across = Facing.UnrotateVector(Right - Left);
    FVector Shoulder = Facing.UnrotateVector((Left + Right) * .5 - Waist) - FVector(1.0, 0, 1.4);
    // The eyes project in front of the chest during a look down the wall.
    Shoulder.X = FMath::Min(Shoulder.X, Facing.UnrotateVector(ArmsToWorld.GetLocation() - Waist).X - 7.0);
    const FQuat ShoulderRotation = FRotationMatrix::MakeFromYX(
        Across.GetSafeNormal(UE_SMALL_NUMBER, FVector::RightVector), FVector::ForwardVector).ToQuat();
    const double Width = FMath::Clamp(Across.Size() / 39.0, .80, 1.35);
    UpdateFooting(Waist, Facing, ClimbRow, DeltaSeconds);
    const bool bBothFeetArticulated = FootSteps[0].Blend >= 1.0 && FootSteps[1].Blend >= 1.0;
    const FLegPose LowerPose = bBothFeetArticulated ? FLegPose{} : ResolveLegPose(Waist, bHanging);
    const FQuat LegRotation(FVector::RightVector, FMath::DegreesToRadians(LowerPose.TiltDegrees));
    const auto Fallback = [&](const FVector& BindPoint, FQuat& Frame) {
        const FVector Point = RestLegPoint(BindPoint, bHanging);
        const double Weight = LegBlend(Point.Z);
        Frame = FQuat::Slerp(FQuat::Identity, LegRotation, Weight);
        return TiltLegPoint(Point, LegRotation, Weight) - FVector(LowerPose.HipRetreatCm * HipBlend(Point.Z), 0, 0);
    };
    constexpr double SourceShoulderHeight = 41.7;
    Clothes->SetWorldLocationAndRotation(Waist, Facing);

    for (int32 Index = 0; Index < ClothesSections.Num(); ++Index)
    {
        const FClothesSection& Section = ClothesSections[Index];
        TArray<FVector> Points, Normals;
        TArray<FProcMeshTangent> Tangents;
        Points.Reserve(Section.Reference.Num());
        Normals.Reserve(Section.Reference.Num());
        Tangents.Reserve(Section.Reference.Num());
        for (const FClothesVertex& Vertex : Section.Reference)
        {
            FVector Point = Vertex.Position;
            FQuat Frame = FQuat::Identity;
            if (Point.Z > 0)
            {
                // Keep the hem at the harness while the chest rolls toward each reach.
                constexpr double StableBeltHeight = 4.8;
                const double Upper = FMath::Clamp((Point.Z - StableBeltHeight) /
                    (SourceShoulderHeight - StableBeltHeight), 0., 1.);
                const double Blend = FMath::SmoothStep(0., 1., Upper);
                Frame = FQuat::Slerp(FQuat::Identity, ShoulderRotation, Blend);
                Point.X *= FMath::Lerp(1., .84, Blend);
                Point.Y *= FMath::Lerp(1., Width, Blend);
                Point.Z -= Upper * SourceShoulderHeight;
                Point = Upper * Shoulder + Frame.RotateVector(Point);
            }
            else
            {
                const FFootStep& Step = FootSteps[Point.Y < 0 ? 0 : 1];
                const FVector BindPoint = Point;
                if (Step.Blend < 1.0) Point = Fallback(BindPoint, Frame);
                if (Step.Blend > 0.0)
                {
                    FQuat ArticulatedFrame;
                    const FVector Articulated = SkinLegPoint(BindPoint, Section.bBoots, Step.Leg, ArticulatedFrame);
                    Point = FMath::Lerp(Point, Articulated, Step.Blend);
                    Frame = FQuat::Slerp(Frame, ArticulatedFrame, Step.Blend);
                }
            }
            Points.Add(Point);
            Normals.Add(Frame.RotateVector(Vertex.Normal));
            Tangents.Emplace(Frame.RotateVector(Vertex.Tangent), Vertex.bFlipTangent);
        }
        Clothes->UpdateMeshSection_LinearColor(Index, Points, Normals, Section.UV, {}, Tangents);
    }
    if (FootingRow != INDEX_NONE)
    {
        for (int32 Side = 0; Side < 2; ++Side)
        {
            const double Blend = FootSteps[Side].Blend;
            if (Blend >= 1.0) continue;
            FQuat Frame;
            const FVector HangingSole = Fallback(LegRigs[Side].Sole, Frame);
            FootContacts[Side].Sole = FMath::Lerp(Waist + Facing.RotateVector(HangingSole), FootContacts[Side].Sole, Blend);
            FootContacts[Side].bPlanted = false;
        }
    }
    for (int32 Side = 0; Side < 2; ++Side)
    {
        const double Sign = Side == 0 ? -1.0 : 1.0;
        const FVector Socket = Shoulder + ShoulderRotation.RotateVector(FVector(0, Sign * Width * 8.5, -5.0));
        PoseSleeveConnection(Side, Socket);
    }
    bClothesPosed = true;
}

void UFerrataClimberArms::CacheHandSurfaces()
{
    FSkeletalMeshRenderData* RenderData = GetSkinnedAsset()->GetResourceForRendering();
    FSkinWeightVertexBuffer* Weights = GetSkinWeightBuffer(0);
    if (!RenderData || RenderData->LODRenderData.IsEmpty() || !Weights) return;
    const FSkeletalMeshLODRenderData& LOD = RenderData->LODRenderData[0];
    if (!LOD.StaticVertexBuffers.PositionVertexBuffer.GetVertexData()
        || !LOD.StaticVertexBuffers.StaticMeshVertexBuffer.GetTangentData()
        || !Weights->GetDataVertexBuffer()->GetWeightData())
    {
        UE_LOG(LogTemp, Error, TEXT("Thumb contact needs LOD0 CPU skin data; rerun import_arms.py."));
        return;
    }
    const FRawStaticIndexBuffer16or32Interface* Indices = LOD.MultiSizeIndexContainer.GetIndexBuffer();
    if (!Indices) return;
    for (int32 Side = 0; Side < 2; ++Side)
    {
        ThumbPads[Side].Reset();
        ThumbPadTriangles[Side].Reset();
        GloveVertices[Side].Reset();
        GloveTriangles[Side].Reset();
        const int32 Wrist = ArmBones[Side][2];
        TBitArray<> GloveBones(false, Parents.Num());
        for (int32 Bone = Wrist; Bone < Parents.Num(); ++Bone)
            GloveBones[Bone] = Bone == Wrist || (Parents[Bone] != INDEX_NONE && GloveBones[Parents[Bone]]);
        const FString Prefix = Side == 0 ? TEXT("L_") : TEXT("R_");
        const int32 Distal = GetBoneIndex(FName(*(Prefix+TEXT("thumb3"))));
        const int32 Tip = GetBoneIndex(FName(*(Prefix+TEXT("thumb4"))));
        const int32 Middle = GetBoneIndex(FName(*(Prefix+TEXT("middle1"))));
        const FVector Base = ReferenceComponent[Distal].GetLocation();
        const FVector Axis = (ReferenceComponent[Tip].GetLocation()-Base).GetSafeNormal();
        const double Length = FVector::Distance(ReferenceComponent[Tip].GetLocation(), Base);
        FVector PadDirection = ReferenceComponent[Middle].GetLocation()-Base;
        PadDirection = (PadDirection-Axis*FVector::DotProduct(PadDirection, Axis)).GetSafeNormal();
        TMap<int32,int32> VertexMap, GloveVertexMap;
        FVector Center = FVector::ZeroVector;
        for (const FSkelMeshRenderSection& Section : LOD.RenderSections)
        {
            for (uint32 Local = 0; Local < Section.NumVertices; ++Local)
            {
                const uint32 Vertex = Section.BaseVertexIndex+Local;
                const FVector Position(LOD.StaticVertexBuffers.PositionVertexBuffer.VertexPosition(Vertex));
                const double Along = FVector::DotProduct(Position-Base, Axis)/Length;
                const FVector4f Normal4 = LOD.StaticVertexBuffers.StaticMeshVertexBuffer.VertexTangentZ(Vertex);
                const FVector Normal(Normal4.X,Normal4.Y,Normal4.Z);
                const bool bPossiblePad = Along >= 0.25 && Along <= 1.25 && FVector::DotProduct(Normal,PadDirection) >= 0.15;
                FPadVertex Pad;
                Pad.RenderIndex = Vertex;
                Pad.ReferencePosition = Position;
                double DistalWeight = 0;
                double GloveWeight = 0;
                for (uint32 Influence = 0; Influence < Weights->GetMaxBoneInfluences(); ++Influence)
                {
                    const double Weight = Weights->GetBoneWeight(Vertex,Influence)/65535.0;
                    if (Weight <= 0) continue;
                    const int32 BoneMapIndex = Weights->GetBoneIndex(Vertex,Influence);
                    if (!Section.BoneMap.IsValidIndex(BoneMapIndex)) continue;
                    const int32 Bone = Section.BoneMap[BoneMapIndex];
                    if (GloveBones[Bone]) GloveWeight += Weight;
                    if (!bPossiblePad) continue;
                    if (Bone == Distal) DistalWeight += Weight;
                    Pad.Influences.Add({Bone,ReferenceComponent[Bone].InverseTransformPosition(Position),Weight});
                }
                if (GloveWeight >= 0.5) GloveVertexMap.Add(Vertex, GloveVertices[Side].Add(Vertex));
                if (!bPossiblePad || DistalWeight < 0.5) continue;
                VertexMap.Add(Vertex,ThumbPads[Side].Add(MoveTemp(Pad)));
                Center += Position;
            }
        }
        if (!ThumbPads[Side].IsEmpty()) Center /= ThumbPads[Side].Num();
        double Nearest = TNumericLimits<double>::Max();
        for (int32 I = 0; I+2 < Indices->Num(); I += 3)
        {
            const int32* GloveA = GloveVertexMap.Find(Indices->Get(I));
            const int32* GloveB = GloveVertexMap.Find(Indices->Get(I+1));
            const int32* GloveC = GloveVertexMap.Find(Indices->Get(I+2));
            if (GloveA && GloveB && GloveC) GloveTriangles[Side].Emplace(*GloveA, *GloveB, *GloveC);
            const int32* A = VertexMap.Find(Indices->Get(I));
            const int32* B = VertexMap.Find(Indices->Get(I+1));
            const int32* C = VertexMap.Find(Indices->Get(I+2));
            if (!A || !B || !C) continue;
            const FIntVector Triangle(*A,*B,*C);
            ThumbPadTriangles[Side].Add(Triangle);
            const FVector Point = (ThumbPads[Side][*A].ReferencePosition+ThumbPads[Side][*B].ReferencePosition+ThumbPads[Side][*C].ReferencePosition)/3;
            const double Distance = FVector::DistSquared(Point,Center);
            if (Distance < Nearest) { Nearest = Distance; ThumbContactTriangle[Side] = Triangle; }
        }
        UE_LOG(LogTemp, Display, TEXT("Thumb pad %d: %d imported weighted vertices, %d triangles"), Side, ThumbPads[Side].Num(), ThumbPadTriangles[Side].Num());
    }
}

FVector UFerrataClimberArms::SkinPadVertex(int32 Side, int32 Index) const
{
    FVector Position = FVector::ZeroVector;
    for (const FSkinInfluence& Influence : ThumbPads[Side][Index].Influences)
        Position += PoseComponent[Influence.Bone].TransformPosition(Influence.BoneLocalPosition)*Influence.Weight;
    return Position;
}

bool UFerrataClimberArms::GetGloveSurface(int32 Side, TArray<FVector>& WorldTriangles, TArray<FVector>* WorldVertices)
{
    return SkinGloveSurface(Side, WorldTriangles, false, WorldVertices);
}

bool UFerrataClimberArms::SkinGloveSurface(int32 Side, TArray<FVector>& WorldTriangles, bool bUseSolverPose, TArray<FVector>* WorldVertices)
{
    WorldTriangles.Reset();
    if (Side < 0 || Side > 1 || GloveTriangles[Side].IsEmpty()) return false;
    const FSkeletalMeshRenderData* RenderData = GetSkinnedAsset()->GetResourceForRendering();
    FSkinWeightVertexBuffer* Weights = GetSkinWeightBuffer(0);
    if (!RenderData || RenderData->LODRenderData.IsEmpty() || !Weights) return false;
    const FSkeletalMeshLODRenderData& LOD = RenderData->LODRenderData[0];
    TArray<FVector3f> SolverPositions;
    if (bUseSolverPose)
    {
        TArray<FMatrix44f> RefToLocal;
        const auto& InverseBind = GetSkinnedAsset()->GetRefBasesInvMatrix();
        RefToLocal.Reserve(PoseComponent.Num());
        for (int32 Bone = 0; Bone < PoseComponent.Num(); ++Bone)
            RefToLocal.Add(InverseBind[Bone] * FMatrix44f(PoseComponent[Bone].ToMatrixWithScale()));
        // The per-vertex API reads the committed component pose in UE 5.8.
        ComputeSkinnedPositions(this, SolverPositions, RefToLocal, LOD, *Weights);
    }
    TArray<FVector> Skinned;
    Skinned.Reserve(GloveVertices[Side].Num());
    for (int32 Vertex : GloveVertices[Side])
    {
        const FVector3f Position = bUseSolverPose ? SolverPositions[Vertex] : GetSkinnedVertexPosition(this, Vertex, LOD, *Weights);
        Skinned.Add(GetComponentTransform().TransformPosition(FVector(Position)));
    }

    WorldTriangles.Reserve(3 * GloveTriangles[Side].Num());
    for (const FIntVector& Triangle : GloveTriangles[Side])
        for (int32 Index : {Triangle.X, Triangle.Y, Triangle.Z}) WorldTriangles.Add(Skinned[Index]);
    if (WorldVertices) *WorldVertices = MoveTemp(Skinned);
    return true;
}

bool UFerrataClimberArms::ReadGloveBindMesh(int32 Side, FFerrataGloveBindMesh& Mesh) const
{
    Mesh = {};
    if (Side < 0 || Side > 1 || GloveTriangles[Side].IsEmpty()) return false;
    const FSkeletalMeshRenderData* RenderData = GetSkinnedAsset()->GetResourceForRendering();
    const FSkinWeightVertexBuffer* Weights = GetSkinWeightBuffer(0);
    if (!RenderData || RenderData->LODRenderData.IsEmpty() || !Weights) return false;
    const FSkeletalMeshLODRenderData& LOD = RenderData->LODRenderData[0];
    const auto& InverseBind = GetSkinnedAsset()->GetRefBasesInvMatrix();
    Mesh.BoneParents = Parents;
    Mesh.Triangles = GloveTriangles[Side];
    for (int32 Index = 0; Index < Parents.Num(); ++Index) Mesh.BoneNames.Add(GetBoneName(Index));

    TMap<int32, int32> GloveIndices;
    for (int32 RenderIndex : GloveVertices[Side])
    {
        int32 SectionIndex, SectionVertex;
        LOD.GetSectionFromVertexIndex(RenderIndex, SectionIndex, SectionVertex);
        const FSkelMeshRenderSection& Section = LOD.RenderSections[SectionIndex];
        const FVector3f ReferencePosition = LOD.StaticVertexBuffers.PositionVertexBuffer.VertexPosition(RenderIndex);
        GloveIndices.Add(RenderIndex, Mesh.VertexInfluences.Num());
        auto& Influences = Mesh.VertexInfluences.AddDefaulted_GetRef();
        for (uint32 Influence = 0; Influence < Weights->GetMaxBoneInfluences(); ++Influence)
        {
            const double Weight = Weights->GetBoneWeight(RenderIndex, Influence) / 65535.0;
            if (Weight <= 0.0) continue;
            const int32 Bone = Section.BoneMap[Weights->GetBoneIndex(RenderIndex, Influence)];
            const FVector4f Position = InverseBind[Bone].TransformPosition(ReferencePosition);
            Influences.Add({Bone, FVector(Position.X, Position.Y, Position.Z), Weight});
        }
    }
    for (const FIntVector& Triangle : ThumbPadTriangles[Side])
    {
        const int32* A = GloveIndices.Find(ThumbPads[Side][Triangle.X].RenderIndex);
        const int32* B = GloveIndices.Find(ThumbPads[Side][Triangle.Y].RenderIndex);
        const int32* C = GloveIndices.Find(ThumbPads[Side][Triangle.Z].RenderIndex);
        if (A && B && C) Mesh.ThumbPadTriangles.Emplace(*A, *B, *C);
    }
    return true;
}

FVector UFerrataClimberArms::ResolveTransitionClearance(int32 Side, const FVector& Target, const FQuat& ClipRotation,
                                                        double Transfer, const FFerrataHandTransition& Transition)
{
    using namespace UE::Geometry;

    // The wrist and thumb base pass the hanging tethers on the way to a free clip.
    const double PickupWeight = Transition.bPickingUpFreeClip
        ? FMath::SmoothStep(0.035, 0.12, Transfer) * (1.0 - FMath::SmoothStep(0.39, 0.58, Transfer))
        : 0.0;
    const bool bSeatedReach = Transition.ClipSpine.IsSet() && !Transition.bPickingUpFreeClip;
    const double CorrectionEnd = bSeatedReach ? FFerrataHandTransition::SeatedReachBlendEnd : 1.0;
    const double MaximumOffset = (bSeatedReach ? 2.5 : 2.0) * FMath::SmoothStep(0.025, 0.30, Transfer)
        * (1.0 - FMath::SmoothStep(bSeatedReach ? 0.95 : 0.97, CorrectionEnd, Transfer)) + 1.2 * PickupWeight;
    constexpr double AirGap = 0.16;
    const double MaxCorrectionSpeed = 100.0 + 40.0 * PickupWeight;
    TArray<FVector> Skin;
    if (MaximumOffset <= KINDA_SMALL_NUMBER || !SkinGloveSurface(Side, Skin, true))
        return FVector::ZeroVector;

    struct FGloveTriangle
    {
        FTriangle3d Shape;
        FBox Bounds;
    };
    const FQuat ToLocal = ClipRotation.Inverse();
    TArray<FGloveTriangle> Triangles;
    Triangles.Reserve(Skin.Num() / 3);
    FBox GloveBounds(ForceInit);
    for (int32 Index = 0; Index < Skin.Num(); Index += 3)
    {
        const FVector A = ToLocal.RotateVector(Skin[Index] - Target);
        const FVector B = ToLocal.RotateVector(Skin[Index+1] - Target);
        const FVector C = ToLocal.RotateVector(Skin[Index+2] - Target);
        if (FVector::CrossProduct(B - A, C - A).SizeSquared() <= UE_DOUBLE_SMALL_NUMBER) continue;

        const FBox Bounds(A.ComponentMin(B).ComponentMin(C), A.ComponentMax(B).ComponentMax(C));
        Triangles.Add({FTriangle3d(A, B, C), Bounds});
        GloveBounds += Bounds;
    }

    struct FContactTube
    {
        FSegment3d Axis;
        FBox Bounds;
        double Radius;
        int32 Kind;
        TArray<int32, TInlineAllocator<32>> TriangleIndices;
    };
    TArray<FContactTube> Nearby;
    Nearby.Reserve(Transition.Obstacles.Num());
    for (const FFerrataHandObstacle& Obstacle : Transition.Obstacles)
    {
        const FVector Start = ToLocal.RotateVector(Obstacle.Start - Target);
        const FVector End = ToLocal.RotateVector(Obstacle.End - Target);
        const double TetherClearance = Obstacle.Kind == FFerrataHandObstacle::EKind::Lanyard ? PickupWeight : 0.0;
        const double Radius = Obstacle.Radius + AirGap + TetherClearance;
        const FBox Bounds(Start.ComponentMin(End) - FVector(Radius), Start.ComponentMax(End) + FVector(Radius));
        const FBox ReachableBounds = Bounds.ExpandBy(MaximumOffset);
        if (!ReachableBounds.Intersect(GloveBounds)) continue;

        FContactTube Tube{FSegment3d(Start, End), Bounds, Radius, static_cast<int32>(Obstacle.Kind), {}};
        for (int32 Index = 0; Index < Triangles.Num(); ++Index)
        {
            if (ReachableBounds.Intersect(Triangles[Index].Bounds)) Tube.TriangleIndices.Add(Index);
        }
        if (!Tube.TriangleIndices.IsEmpty()) Nearby.Add(MoveTemp(Tube));
    }

    const double Weights[] = {bSeatedReach ? 1.5 : 0.6, 1.0, 1.7, 1.15, 1.5};
    constexpr int32 KindCount = static_cast<int32>(FFerrataHandObstacle::EKind::Count);
    static_assert(UE_ARRAY_COUNT(Weights) == KindCount);
    TArray<double> TriangleDepths;
    TriangleDepths.SetNumUninitialized(Triangles.Num() * KindCount);
    const auto Score = [&](const FVector& Offset) {
        double Depth[KindCount] = {};
        double Overlap[KindCount] = {};
        if (!TriangleDepths.IsEmpty())
            FMemory::Memzero(TriangleDepths.GetData(), TriangleDepths.Num() * sizeof(double));
        for (const FContactTube& Tube : Nearby)
        {
            // Work against the unshifted skin and translate each tube only once.
            FSegment3d Axis = Tube.Axis;
            Axis.Center -= Offset;
            const FBox Bounds = Tube.Bounds.ShiftBy(-Offset);
            for (int32 Index : Tube.TriangleIndices)
            {
                const FGloveTriangle& Triangle = Triangles[Index];
                if (!Bounds.Intersect(Triangle.Bounds)) continue;

                const double DistanceSquared = Axis.Extent <= UE_DOUBLE_SMALL_NUMBER
                    ? FDistPoint3Triangle3d(Axis.Center, Triangle.Shape).GetSquared()
                    : FDistSegment3Triangle3d(Axis, Triangle.Shape).GetSquared();
                const double Penetration = Tube.Radius - FMath::Sqrt(FMath::Max(0.0, DistanceSquared));
                double& TriangleDepth = TriangleDepths[Index * KindCount + Tube.Kind];
                if (Penetration <= TriangleDepth) continue;

                // Crossing the centerline can leave peak depth unchanged across several offsets.
                // Prefer the offset with fewer overlapping faces and count each face once per kind.
                Overlap[Tube.Kind] += FMath::Square(Penetration) - FMath::Square(TriangleDepth);
                TriangleDepth = Penetration;
                Depth[Tube.Kind] = FMath::Max(Depth[Tube.Kind], Penetration);
            }
        }
        double Cost = 0.035 * Offset.SizeSquared() + 0.04 * FVector::DistSquared(Offset, TransitionCorrection);
        for (int32 Kind = 0; Kind < KindCount; ++Kind)
            Cost += Weights[Kind] * (FMath::Square(Depth[Kind]) + 0.02 * Overlap[Kind]);
        return Cost;
    };

    const FVector Previous = TransitionCorrection.GetClampedToMaxSize(MaximumOffset);
    const double MaximumStep = MaxCorrectionSpeed * Transition.DeltaSeconds;
    const auto Reachable = [&](const FVector& Offset) {
        const FVector Bounded = Offset.GetClampedToMaxSize(MaximumOffset);
        return Previous + (Bounded - Previous).GetClampedToMaxSize(MaximumStep);
    };
    // Score the offset we can really apply this frame, including through thin hardware.
    FVector Correction = Reachable(FVector::ZeroVector);
    double BestScore = Score(Correction);
    const auto Try = [&](const FVector& Offset) {
        const FVector Candidate = Reachable(Offset);
        if (Candidate.Equals(Correction, UE_KINDA_SMALL_NUMBER)) return false;
        const double Loss = Score(Candidate);
        if (Loss >= BestScore) return false;
        Correction = Candidate;
        BestScore = Loss;
        return true;
    };
    Try(Previous);
    const double SeatWeight = FMath::SmoothStep(0.86, 0.95, Transfer);
    if (Transition.ClipSpine.IsSet() && SeatWeight > UE_DOUBLE_KINDA_SMALL_NUMBER)
    {
        // Score the seated grip station before the local axis search.
        Try(ToLocal.RotateVector(Transition.ClipSpine.GetValue() - Target) * SeatWeight);
    }
    FVector Axes[] = {FVector::ForwardVector, FVector::RightVector, FVector::UpVector, FVector::ZeroVector};
    int32 AxisCount = UE_ARRAY_COUNT(Axes) - 1;
    if (PickupWeight > UE_DOUBLE_KINDA_SMALL_NUMBER)
    {
        // A deep tether contact can leave the score flat along any single axis.
        const FVector ElbowSide(0.0, Side == 0 ? -1.0 : 1.0, 1.0);
        const FVector Diagonal = ToLocal.RotateVector(GetComponentQuat().RotateVector(ElbowSide.GetSafeNormal()));
        Axes[AxisCount++] = Diagonal;
        const FVector DiagonalStep = Diagonal * FMath::Min(MaximumOffset, MaximumStep);
        Try(Previous + DiagonalStep);
        Try(Previous - DiagonalStep);
    }
    for (double Step : {1.25, 0.625, 0.3125})
    {
        for (int32 Pass = 0; Pass < 2; ++Pass)
        {
            const FVector Start = Correction;
            bool bImproved = false;
            for (int32 Index = 0; Index < AxisCount; ++Index)
            {
                bImproved |= Try(Start - Axes[Index] * Step);
                bImproved |= Try(Start + Axes[Index] * Step);
            }
            if (!bImproved) break;
        }
    }
    return Correction;
}

bool UFerrataClimberArms::GetThumbPadTriangles(int32 Side, TArray<FVector>& WorldTriangles, FFerrataThumbDiagnostic* Diagnostic)
{
    WorldTriangles.Reset();
    if (Side < 0 || Side > 1 || ThumbPadTriangles[Side].IsEmpty()) return false;
    FSkeletalMeshRenderData* RenderData = GetSkinnedAsset()->GetResourceForRendering();
    FSkinWeightVertexBuffer* Weights = GetSkinWeightBuffer(0);
    if (!RenderData || RenderData->LODRenderData.IsEmpty() || !Weights) return false;
    const FSkeletalMeshLODRenderData& LOD = RenderData->LODRenderData[0];
    TArray<FVector> Skinned;
    for (const FPadVertex& Vertex : ThumbPads[Side])
        Skinned.Add(GetComponentTransform().TransformPosition(FVector(GetSkinnedVertexPosition(this,Vertex.RenderIndex,LOD,*Weights))));
    if (Diagnostic)
    {
        *Diagnostic = FFerrataThumbDiagnostic{};
        const auto& InverseBind = GetSkinnedAsset()->GetRefBasesInvMatrix();
        TArray<FMatrix44f> CurrentMatrices;
        for (int32 Bone = 0; Bone < PoseComponent.Num(); ++Bone)
        {
            CurrentMatrices.Add(InverseBind[Bone]*FMatrix44f(PoseComponent[Bone].ToMatrixWithScale()));
            const FMatrix44f SolverInverse(ReferenceComponent[Bone].ToInverseMatrixWithScale());
            for (int32 Row = 0; Row < 4; ++Row)
                for (int32 Col = 0; Col < 4; ++Col)
                    Diagnostic->InverseBindDifference = FMath::Max(Diagnostic->InverseBindDifference,
                        static_cast<double>(FMath::Abs(SolverInverse.M[Row][Col]-InverseBind[Bone].M[Row][Col])));
            const FTransform& ComponentBone = GetComponentSpaceTransforms()[Bone];
            Diagnostic->BonePositionDifferenceCm = FMath::Max(Diagnostic->BonePositionDifferenceCm,
                FVector::Distance(ComponentBone.GetLocation(),PoseComponent[Bone].GetLocation())*GetComponentScale().X);
            Diagnostic->BoneRotationDifferenceDegrees = FMath::Max(Diagnostic->BoneRotationDifferenceDegrees,
                FMath::RadiansToDegrees(ComponentBone.GetRotation().AngularDistance(PoseComponent[Bone].GetRotation())));
        }
        // Diagnostic-only independent UE matrix skinning; unlike GetCPUSkinnedVertices this never flushes rendering.
        TArray<FVector3f> ExplicitPositions;
        ComputeSkinnedPositions(this,ExplicitPositions,CurrentMatrices,LOD,*Weights);
        TArray<FVector> Solver, Explicit;
        for (int32 I = 0; I < ThumbPads[Side].Num(); ++I)
        {
            Solver.Add(GetComponentTransform().TransformPosition(SkinPadVertex(Side,I)));
            Explicit.Add(GetComponentTransform().TransformPosition(FVector(ExplicitPositions[ThumbPads[Side][I].RenderIndex])));
            Diagnostic->SolverVsDefaultCm = FMath::Max(Diagnostic->SolverVsDefaultCm,FVector::Distance(Solver.Last(),Skinned[I]));
            Diagnostic->ExplicitVsDefaultCm = FMath::Max(Diagnostic->ExplicitVsDefaultCm,FVector::Distance(Explicit.Last(),Skinned[I]));
            Diagnostic->SolverVsExplicitCm = FMath::Max(Diagnostic->SolverVsExplicitCm,FVector::Distance(Solver.Last(),Explicit.Last()));
        }
        const FIntVector Triangle = ThumbContactTriangle[Side];
        Diagnostic->SolverPad = (Solver[Triangle.X]+Solver[Triangle.Y]+Solver[Triangle.Z])/3;
        Diagnostic->DefaultSkinnedPad = (Skinned[Triangle.X]+Skinned[Triangle.Y]+Skinned[Triangle.Z])/3;
        Diagnostic->ExplicitSkinnedPad = (Explicit[Triangle.X]+Explicit[Triangle.Y]+Explicit[Triangle.Z])/3;
        Diagnostic->Target = ThumbGateTargets[Side];
        Diagnostic->Wrist = GetComponentTransform().TransformPosition(PoseComponent[ArmBones[Side][2]].GetLocation());
        const FString Prefix = Side == 0 ? TEXT("L_") : TEXT("R_");
        for (int32 Joint = 1; Joint <= 3; ++Joint)
        {
            const int32 A = GetBoneIndex(FName(*FString::Printf(TEXT("%sthumb%d"),*Prefix,Joint)));
            const int32 B = GetBoneIndex(FName(*FString::Printf(TEXT("%sthumb%d"),*Prefix,Joint+1)));
            if (Joint == 1) Diagnostic->ThumbBase = GetComponentTransform().TransformPosition(PoseComponent[A].GetLocation());
            Diagnostic->ChainLengthCm += FVector::Distance(PoseComponent[A].GetLocation(),PoseComponent[B].GetLocation())*GetComponentScale().X;
        }
        Diagnostic->BaseToTargetCm = FVector::Distance(Diagnostic->ThumbBase,Diagnostic->Target);
        Diagnostic->Angles = FVector4(ThumbFitAngles[Side][0],ThumbFitAngles[Side][1],ThumbFitAngles[Side][2],ThumbFitAngles[Side][3]);
    }
    for (const FIntVector& Triangle : ThumbPadTriangles[Side])
        for (int32 Index : {Triangle.X,Triangle.Y,Triangle.Z}) WorldTriangles.Add(Skinned[Index]);
    return true;
}

void UFerrataClimberArms::ApplyThumbAngles(const int32 (&Joints)[4], const FVector& CurlAxis,
                                          const FVector& SurfaceNormal, const FVector4& Angles)
{
    // The thumb's CMC has opposition/abduction, unlike the four finger hinges.
    const FVector ThumbDirection = (PoseComponent[Joints[1]].GetLocation()-PoseComponent[Joints[0]].GetLocation()).GetSafeNormal();
    const FVector OppositionAxis = FVector::CrossProduct(ThumbDirection,SurfaceNormal).GetSafeNormal(SMALL_NUMBER,CurlAxis);
    const FVector AbductionAxis = FVector::CrossProduct(ThumbDirection,OppositionAxis).GetSafeNormal();
    FVector LocalAxes[4];
    LocalAxes[0] = PoseComponent[Joints[0]].InverseTransformVectorNoScale(OppositionAxis);
    LocalAxes[1] = PoseComponent[Joints[0]].InverseTransformVectorNoScale(AbductionAxis);
    for (int32 J = 1; J < 3; ++J)
    {
        const FVector Direction = (PoseComponent[Joints[J+1]].GetLocation()-PoseComponent[Joints[J]].GetLocation()).GetSafeNormal();
        const FVector Hinge = FVector::CrossProduct(Direction,-SurfaceNormal).GetSafeNormal(SMALL_NUMBER,CurlAxis);
        LocalAxes[J+1] = PoseComponent[Joints[J]].InverseTransformVectorNoScale(Hinge);
    }
    for (int32 Parameter = 0; Parameter < 4; ++Parameter)
    {
        const int32 Joint = Joints[FMath::Max(0, Parameter - 1)];
        FTransform Bone = PoseComponent[Joint];
        const FVector Axis = Bone.TransformVectorNoScale(LocalAxes[Parameter]).GetSafeNormal();
        Bone.SetRotation((FQuat(Axis, FMath::DegreesToRadians(Angles[Parameter])) * Bone.GetRotation()).GetNormalized());
        SetComponentBone(Joint, Bone);
    }
}

void UFerrataClimberArms::PoseClipThumb(int32 Side, const int32 (&Joints)[4], double Blend, const FVector& CurlAxis,
                                       const FVector& SurfaceNormal, const FFerrataThumbGate& Gate, double HeldBlend,
                                       double WireGrip)
{
    if (Blend <= 0 || ThumbPadTriangles[Side].IsEmpty())
    {
        for (double& Angle : ThumbFitAngles[Side]) Angle = 0;
        return;
    }
    const FTransform ToComponent = GetComponentTransform().Inverse();
    const FVector Start = ToComponent.TransformPosition(Gate.Start), End = ToComponent.TransformPosition(Gate.End);
    const double Radius = Gate.Radius/GetComponentScale().X;
    const FVector GateAxis = End-Start;
    if (GateAxis.SizeSquared() < 0.01) return;
    FTransform RungPose[3];
    for (int32 J = 0; J < 3; ++J)
    {
        RungPose[J] = BoneSpaceTransforms[Joints[J]];
        BoneSpaceTransforms[Joints[J]] = ReferenceLocal[Joints[J]];
    }
    RebuildPose();
    const FIntVector ContactTriangle = ThumbContactTriangle[Side];
    const auto PadPoint = [this,Side,ContactTriangle]() {
        return (SkinPadVertex(Side,ContactTriangle.X)+SkinPadVertex(Side,ContactTriangle.Y)+SkinPadVertex(Side,ContactTriangle.Z))/3;
    };
    const double Press = FMath::Clamp(Gate.OpenDegrees / FerrataCarabiner::ThreadingGateDegrees, 0.0, 1.0);
    FVector4 Angles = FMath::Lerp(FMath::Lerp(RelaxedClipThumb, PressingClipThumb, Press),
        FMath::Lerp(HeldClipGrip.RelaxedThumb, HeldClipGrip.PressingThumb, Press), HeldBlend);
    // The second cross product in the CMC frame reverses the sign of mirrored abduction.
    if (Side == 1) Angles.Y = -Angles.Y;
    for (int32 Parameter = 0; Parameter < 4; ++Parameter)
        ThumbFitAngles[Side][Parameter] = Angles[Parameter];
    ApplyThumbAngles(Joints, CurlAxis, SurfaceNormal, Angles);
    for (int32 J = 0; J < 3; ++J)
        BoneSpaceTransforms[Joints[J]].SetRotation(FQuat::Slerp(RungPose[J].GetRotation(),BoneSpaceTransforms[Joints[J]].GetRotation(),Blend).GetNormalized());
    RebuildPose();
    if (WireGrip > 0)
    {
        const auto Phalanx = [&](int32 Joint) {
            return (PoseComponent[Joints[Joint + 1]].GetLocation() - PoseComponent[Joints[Joint]].GetLocation()).GetSafeNormal();
        };
        const FVector RootDirection = Phalanx(0);
        const FVector OppositionAxis = FVector::CrossProduct(RootDirection, SurfaceNormal).GetSafeNormal(SMALL_NUMBER, CurlAxis);
        const FVector AbductionAxis = FVector::CrossProduct(RootDirection, OppositionAxis).GetSafeNormal();
        const FVector ProximalAxis = FVector::CrossProduct(Phalanx(1), -SurfaceNormal).GetSafeNormal(SMALL_NUMBER, CurlAxis);
        const FVector DistalAxis = FVector::CrossProduct(Phalanx(2), -SurfaceNormal).GetSafeNormal(SMALL_NUMBER, CurlAxis);
        const auto RotateThumb = [&](int32 Joint, const FQuat& Rotation) {
            FTransform Bone = PoseComponent[Joints[Joint]];
            Bone.SetRotation((Rotation * Bone.GetRotation()).GetNormalized());
            SetComponentBone(Joints[Joint], Bone);
        };
        FVector4 Relief = SeatedWireThumbDegrees * WireGrip;
        if (Side == 1) Relief.Y = -Relief.Y;
        RotateThumb(2, FQuat(DistalAxis, FMath::DegreesToRadians(Relief.W)));
        RotateThumb(1, FQuat(ProximalAxis, FMath::DegreesToRadians(Relief.Z)));
        RotateThumb(0, FQuat(OppositionAxis, FMath::DegreesToRadians(Relief.X))
            * FQuat(AbductionAxis, FMath::DegreesToRadians(Relief.Y)));
        for (int32 Parameter = 0; Parameter < 4; ++Parameter)
            ThumbFitAngles[Side][Parameter] += Relief[Parameter];
    }
    const FVector Pad = PadPoint();
    const FVector SleeveCenter = FMath::ClosestPointOnSegment(Pad, Start, End);
    const FVector Radial = (Pad - SleeveCenter).GetSafeNormal(SMALL_NUMBER, -SurfaceNormal);
    ThumbGateTargets[Side] = GetComponentTransform().TransformPosition(SleeveCenter + Radial * Radius);
}

void UFerrataClimberArms::RebuildPose()
{
    PoseComponent.SetNum(BoneSpaceTransforms.Num());
    for (int32 I = 0; I < BoneSpaceTransforms.Num(); ++I)
        PoseComponent[I] = Parents[I] == INDEX_NONE ? BoneSpaceTransforms[I] : BoneSpaceTransforms[I] * PoseComponent[Parents[I]];
}

void UFerrataClimberArms::SetComponentBone(int32 Index, const FTransform& Transform)
{
    BoneSpaceTransforms[Index] = Parents[Index] == INDEX_NONE ? Transform : Transform.GetRelativeTransform(PoseComponent[Parents[Index]]);
    BoneSpaceTransforms[Index].NormalizeRotation();
    RebuildPose();
}

void UFerrataClimberArms::AimBone(int32 Index, int32 Child, const FVector& Direction)
{
    const FVector Current = (PoseComponent[Child].GetLocation() - PoseComponent[Index].GetLocation()).GetSafeNormal();
    FTransform Bone = PoseComponent[Index];
    Bone.SetRotation((FQuat::FindBetweenNormals(Current, Direction.GetSafeNormal()) * Bone.GetRotation()).GetNormalized());
    SetComponentBone(Index, Bone);
}

FVector UFerrataClimberArms::ClipGripKnuckleOffset(int32 Side, float WireGrip)
{
    const double Mirror = Side == 0 ? 1.0 : -1.0;
    const FVector Offset = MirrorClipOffset(HeldClipGrip.KnuckleShiftCm - FVector(KnuckleSetbackCm, -KnuckleAdvanceCm, 0), Mirror);
    const FQuat Roll = ClipFitRotation(SeatedWireWristDegrees, FQuat::Identity, Mirror, WireGrip);
    return Roll.RotateVector(Offset) + WireGrip * MirrorClipOffset(SeatedWireSpineShiftCm, Mirror);
}

void UFerrataClimberArms::PoseArm(int32 Side, const FVector& Grip, float Transfer, bool bHanging, float ReachRelease,
                                const FQuat& ClipRotation, const FFerrataThumbGate& Gate, float RockBlend, float GripYaw,
                                bool bPickingUpFreeClip, bool bReachingForSeatedClip, float WireGrip)
{
    const int32 Upper = ArmBones[Side][0], Elbow = ArmBones[Side][1], Wrist = ArmBones[Side][2];
    const double Sign = Side == 0 ? -1.0 : 1.0;
    const double GripMirror = -Sign;
    const FTransform WorldToComponent = GetComponentTransform().Inverse();
    const FString Prefix = Side == 0 ? TEXT("L_") : TEXT("R_");
    const auto BoneIndex = [this, &Prefix](const FString& Name) { return GetBoneIndex(FName(*(Prefix + Name))); };
    const int32 Middle = BoneIndex(TEXT("middle1"));
    const FVector RefForward = (ReferenceComponent[Middle].GetLocation() - ReferenceComponent[Wrist].GetLocation()).GetSafeNormal();
    const FVector RefAcross = (ReferenceComponent[BoneIndex(TEXT("point1"))].GetLocation() - ReferenceComponent[BoneIndex(TEXT("pink1"))].GetLocation()).GetSafeNormal();
    const FQuat ReferenceFrame = FRotationMatrix::MakeFromXY(RefForward, RefAcross).ToQuat();
    const double ReachBlend = FMath::Clamp(static_cast<double>(Transfer), 0.0, 1.0);
    // Finish shaping the grip before the approach arc brings the fingers onto the loaded spine.
    const double ClipBlend = bReachingForSeatedClip
        ? FMath::Lerp(ReachBlend, 1.0, FMath::SmoothStep(0.89, FFerrataHandTransition::SeatedReachBlendEnd, ReachBlend))
        : ReachBlend;
    const double HeldBlend = FMath::SmoothStep(0.7, 1.0, ClipBlend);
    const double RockGrip = bHanging ? 0.0 : FMath::Clamp(static_cast<double>(RockBlend), 0.0, 1.0) * (1.0 - ClipBlend);
    const double Release = FMath::Clamp(static_cast<double>(ReachRelease), 0.0, 1.0);
    const double ReachAcross = WorldToComponent.TransformVectorNoScale(Grip - GetComponentLocation()).Y - Sign * 20;
    // Seat the open wrist on the fitted bar, then blend into the carabiner's frame.
    // The fully clipped and hanging poses keep their calibrated axes.
    const double StapleYaw = bHanging || ClipBlend == 1.0 ? 0.0 : FMath::FindDeltaAngleDegrees(GetComponentRotation().Yaw, GripYaw);
    const FQuat LocalClip = GetComponentQuat().Inverse() * ClipRotation;
    const FQuat StapleRotation(FVector::UpVector, FMath::DegreesToRadians(StapleYaw));
    const FVector StapleNormal = StapleRotation.RotateVector(FVector::ForwardVector);
    const FVector IntoWall = FRotator(0, GripYaw, 0).Vector();
    const AFerrataEnvironment* Environment = ClothesEnvironment.Get();
    double FaceDepth = 0.0;
    const bool bRockSurface = RockGrip > 0 && Environment
        && Environment->SampleClimbingSurface(Grip, IntoWall, FaceDepth, EFerrataSurfaceDetail::Handhold)
        && FMath::Abs(FaceDepth) < 30.0;
    const double RockFit = bRockSurface ? RockGrip : 0.0;
    const bool bPlantedRock = RockFit >= 0.999 && Release <= 0.001;
    auto& RockClearance = RockClearances[Side];
    const bool bCachedRock = bPlantedRock && RockClearance.bValid && Grip.Equals(RockClearance.Grip, 0.01)
        && FMath::Abs(FMath::FindDeltaAngleDegrees(GripYaw, RockClearance.Yaw)) < 0.01;
    const FVector RockWorldNormal = bCachedRock ? RockClearance.Normal
        : bRockSurface ? RockSurfaceNormal(*Environment, Grip, IntoWall) : IntoWall;
    const FVector RockNormal = WorldToComponent.TransformVectorNoScale(RockWorldNormal);
    const FVector WallUp = WorldToComponent.TransformVectorNoScale(FVector::UpVector);
    const FVector RockUp = FQuat(RockNormal, FMath::DegreesToRadians(Sign * 10.0)).RotateVector(
        FVector::VectorPlaneProject(WallUp, RockNormal).GetSafeNormal());
    const FVector RockCurlAxis = FVector::CrossProduct(RockUp, RockNormal).GetSafeNormal();
    const FVector RockForward = RockUp.RotateAngleAxis(8.0, RockCurlAxis);
    const FQuat Approach(FVector::ForwardVector, FMath::DegreesToRadians(FMath::Clamp(-ReachAcross * 0.48, -18.0, 18.0) * Release));
    const FVector ApproachUp = StapleRotation.RotateVector(Approach.RotateVector(FVector::UpVector));
    const FVector ApproachAcross = StapleRotation.RotateVector(Approach.RotateVector(FVector(0, -Sign, 0)));
    const FVector AnchorFingerDirection = FMath::Lerp(ApproachUp, LocalClip.RotateVector(FVector::RightVector), ClipBlend).GetSafeNormal();
    const FVector AnchorNormal = FMath::Lerp(StapleNormal, LocalClip.RotateVector(FVector::ForwardVector * GripMirror), ClipBlend).GetSafeNormal();
    // Both palms wrap toward the same spine and gate from opposite faces of the clip.
    const double PalmRollDegrees = 35.0 * GripMirror;
    const FQuat PalmRoll(LocalClip.RotateVector(FVector::UpVector),FMath::DegreesToRadians(PalmRollDegrees*ClipBlend));
    const FQuat RockTilt(StapleNormal, FMath::DegreesToRadians(Sign * 8.0 * (RockGrip - RockFit)));
    const FQuat WireFit = ClipFitRotation(SeatedWireWristDegrees, LocalClip, GripMirror, WireGrip);
    const FQuat WristFit = WireFit * ClipFitRotation(HeldClipGrip.WristRotationDegrees, LocalClip, GripMirror, HeldBlend);
    const FVector FingerDirection = FMath::Lerp(WristFit.RotateVector(PalmRoll.RotateVector(
        RockTilt.RotateVector(AnchorFingerDirection))), RockForward, RockFit).GetSafeNormal();
    const FVector Across = FMath::Lerp(WristFit.RotateVector(PalmRoll.RotateVector(RockTilt.RotateVector(
        FMath::Lerp(ApproachAcross, LocalClip.RotateVector(-FVector::UpVector), ClipBlend).GetSafeNormal()))),
        RockCurlAxis * GripMirror, RockFit).GetSafeNormal();
    const FVector SurfaceNormal = FMath::Lerp(WristFit.RotateVector(PalmRoll.RotateVector(AnchorNormal)),
        RockNormal, RockFit).GetSafeNormal();
    const FQuat GripFrame = FRotationMatrix::MakeFromXY(FingerDirection, Across).ToQuat();
    const FQuat WristRotation = (GripFrame * ReferenceFrame.Inverse() * ReferenceComponent[Wrist].GetRotation()).GetNormalized();
    const double Scale = GetComponentScale().X;
    const FVector Contact = WorldToComponent.TransformPosition(Grip);
    // Locate the actual imported middle knuckle next to the bar, then derive the wrist.
    // This replaces the old primitive-hand setback with measured reference bone geometry.
    const FVector KnuckleOffset = ReferenceComponent[Wrist].InverseTransformPosition(ReferenceComponent[Middle].GetLocation());
    const FVector FitShift = MirrorClipOffset(HeldClipGrip.KnuckleShiftCm, GripMirror);
    const FVector GripOffset = LocalClip.RotateVector(FitShift) * HeldBlend
        - AnchorNormal * KnuckleSetbackCm + AnchorFingerDirection * KnuckleAdvanceCm;
    const FVector WireShift = LocalClip.RotateVector(MirrorClipOffset(SeatedWireSpineShiftCm, GripMirror)) * WireGrip;
    FVector KnuckleTarget = Contact + (WireFit.RotateVector(GripOffset) + WireShift) / Scale;
    const FVector WallAdvance = WorldToComponent.TransformVectorNoScale(IntoWall) / Scale;
    if (bRockSurface)
    {
        // Put the middle fingertip pad at the authored hold. The bent fingers and pitched
        // wrist set the knuckles and palm back from the face on steep rock.
        const int32 (&MiddleJoints)[4] = FingerBones[Side][2];
        FVector PadOffset = FVector::ZeroVector;
        double Flex = 0.0;
        for (int32 Joint = 0; Joint < 3; ++Joint)
        {
            const double Length = FVector::Distance(ReferenceComponent[MiddleJoints[Joint]].GetLocation(),
                ReferenceComponent[MiddleJoints[Joint + 1]].GetLocation());
            Flex += RockFingerCurl[1][Joint];
            PadOffset += RockForward.RotateAngleAxis(Flex, RockCurlAxis) * Length * (Joint == 2 ? 0.83 : 1.0);
        }
        const FVector PadNormal = FVector::CrossProduct(RockCurlAxis, RockForward.RotateAngleAxis(Flex, RockCurlAxis));
        PadOffset += PadNormal * (RockPadRadiusCm / Scale);
        const double AdjustedDepth = FaceDepth * (1.0 - Release) - RockSkinClearanceCm;
        KnuckleTarget = FMath::Lerp(KnuckleTarget, Contact + WallAdvance * AdjustedDepth - PadOffset, RockFit);
    }
    const FVector WristTarget = KnuckleTarget - WristRotation.RotateVector(KnuckleOffset);
    const FVector Shoulder = FVector(0, Sign * 20, -32 - 8 * RockGrip) / Scale;
    const double UpperLength = FVector::Distance(ReferenceComponent[Upper].GetLocation(), ReferenceComponent[Elbow].GetLocation());
    const double LowerLength = FVector::Distance(ReferenceComponent[Elbow].GetLocation(), ReferenceComponent[Wrist].GetLocation());
    const auto PlaceArm = [&](const FVector& Target, const FQuat& Orientation) {
        FVector ShoulderTarget = Shoulder;
        FVector Reach = Target - ShoulderTarget;
        // Body leans toward distant holds; authored arm lengths are never stretched.
        const double MaxReach = (UpperLength + LowerLength) * 0.98;
        if (Reach.Size() > MaxReach)
        {
            ShoulderTarget += Reach.GetSafeNormal() * (Reach.Size() - MaxReach);
            Reach = Target - ShoulderTarget;
        }
        const double Distance = FMath::Clamp(Reach.Size(), FMath::Abs(UpperLength - LowerLength) + 0.01, MaxReach);
        const FVector Axis = Reach.GetSafeNormal();
        // Open the elbow on the clipping side to leave room to see the gate.
        const FVector Pole = FMath::Lerp(FVector(0, Sign * 0.5, -1), FVector(-0.22, Sign, -0.40), ClipBlend);
        FVector Bend = (Pole - Axis * FVector::DotProduct(Pole, Axis)).GetSafeNormal();
        if (Bend.IsNearlyZero()) Bend = FVector::RightVector;
        const double Along = (UpperLength * UpperLength - LowerLength * LowerLength + Distance * Distance) / (2 * Distance);
        const double Out = FMath::Sqrt(FMath::Max(0.0, UpperLength * UpperLength - Along * Along));
        const FVector ElbowTarget = ShoulderTarget + Axis * Along + Bend * Out;
        FTransform UpperTransform = PoseComponent[Upper];
        UpperTransform.SetLocation(ShoulderTarget);
        SetComponentBone(Upper, UpperTransform);
        AimBone(Upper, Elbow, ElbowTarget - ShoulderTarget);
        AimBone(Elbow, Wrist, Target - ElbowTarget);

        FTransform WristTransform = PoseComponent[Wrist];
        WristTransform.SetRotation(Orientation);
        SetComponentBone(Wrist, WristTransform);
    };
    PlaceArm(WristTarget, WristRotation);
    if (bHanging && ClipBlend == 0.0) return;

    const FVector CurlAxis = FVector::CrossProduct(FingerDirection, SurfaceNormal).GetSafeNormal();
    const double Radius = FMath::Lerp(1.7, 1.25, ClipBlend) / Scale;
    for (int32 Finger = 0; Finger < UE_ARRAY_COUNT(RockFingerCurl); ++Finger)
    {
        const int32 (&Joints)[4] = FingerBones[Side][Finger + 1];
        // Neutralize each imported finger's rest flex before fitting its actual segment lengths.
        for (int32 J = 0; J < 3; ++J) AimBone(Joints[J], Joints[J + 1], FingerDirection);
        double Angles[] = {FMath::Lerp(70.0, RockFingerCurl[Finger][0], RockGrip),
            FMath::Lerp(90.0, RockFingerCurl[Finger][1], RockGrip), FMath::Lerp(75.0, RockFingerCurl[Finger][2], RockGrip)};
        const auto RotateJoint = [this, &Joints](int32 Joint, const FVector& Axis, double Degrees)
        {
            FTransform Bone = PoseComponent[Joints[Joint]];
            Bone.SetRotation((FQuat(Axis, FMath::DegreesToRadians(Degrees)) * Bone.GetRotation()).GetNormalized());
            SetComponentBone(Joints[Joint], Bone);
        };
        if (bPlantedRock)
        {
            for (int32 J = 0; J < 3; ++J) RotateJoint(J, CurlAxis, Angles[J]);
            RotateJoint(0, SurfaceNormal, RockFingerSplay[Finger] * GripMirror);
            // Flex each MCP within its natural range to follow small depth variations across the hold.
            for (int32 Iteration = 0; Iteration < 3; ++Iteration)
            {
                const FVector Base = PoseComponent[Joints[2]].GetLocation();
                const FVector End = PoseComponent[Joints[3]].GetLocation();
                const FVector Inward = FVector::CrossProduct(CurlAxis, (End - Base).GetSafeNormal()).GetSafeNormal();
                const FVector Pad = FMath::Lerp(Base, End, 0.83) + Inward * (RockPadRadiusCm / Scale);
                const FVector WorldPad = GetComponentTransform().TransformPosition(Pad);
                double Clearance = 0.0;
                if (!Environment->SampleClimbingSurface(WorldPad, IntoWall, Clearance, EFerrataSurfaceDetail::Handhold)) break;
                const double Error = Clearance - RockSkinClearanceCm;
                const FVector Velocity = FVector::CrossProduct(CurlAxis, Pad - PoseComponent[Joints[0]].GetLocation());
                const double Rate = FVector::DotProduct(Velocity, SurfaceNormal) * Scale;
                if (FMath::Abs(Error) < 0.15 || Rate < 1.0) break;
                const double NormalError = Error * FVector::DotProduct(RockWorldNormal, IntoWall);
                const double Step = FMath::Clamp(FMath::RadiansToDegrees(NormalError / Rate), -18.0, 18.0);
                const double Next = FMath::Clamp(Angles[0] + Step, -12.0, 43.0);
                RotateJoint(0, CurlAxis, Next - Angles[0]);
                Angles[0] = Next;
            }
        }
        else if (ClipBlend < 1.0)
        {
            const FQuat Neutral[] = {BoneSpaceTransforms[Joints[0]].GetRotation(),
                BoneSpaceTransforms[Joints[1]].GetRotation(), BoneSpaceTransforms[Joints[2]].GetRotation()};
            for (int32 J = 0; J < 3; ++J) RotateJoint(J, CurlAxis, Angles[J]);
            const FVector Knuckle = PoseComponent[Joints[0]].GetLocation();
            const FVector FingerCenter = Contact + Across * FVector::DotProduct(Knuckle - Contact, Across);
            const FVector BarTip = FingerCenter - SurfaceNormal * Radius * 0.55 - FingerDirection * Radius * 0.85;
            FVector TipTarget = BarTip;
            if (RockGrip > 0)
            {
                double FingerLength = 0;
                for (int32 Joint = 0; Joint < 3; ++Joint)
                    FingerLength += FVector::Distance(ReferenceComponent[Joints[Joint]].GetLocation(), ReferenceComponent[Joints[Joint + 1]].GetLocation());
                // Reach across a rock patch with the pads instead of wrapping a fist around an invisible bar.
                const FVector RockTip = FingerCenter + SurfaceNormal * (0.6 / Scale) + FingerDirection * (FingerLength * 0.86);
                TipTarget = FMath::Lerp(BarTip, RockTip, RockGrip);
            }
            const double MinAngle[] = {FMath::Lerp(35.0, -5.0, RockGrip), 35 * (1 - RockGrip), 15 * (1 - RockGrip)};
            const double MaxAngle[] = {FMath::Lerp(100.0, 57.0, RockGrip), FMath::Lerp(115.0, 81.0, RockGrip), FMath::Lerp(100.0, 64.0, RockGrip)};
            for (int32 Iteration = 0; Iteration < 10; ++Iteration)
            {
                if (FVector::DistSquared(PoseComponent[Joints[3]].GetLocation(), TipTarget) < 0.04) break;
                for (int32 J = 2; J >= 0; --J)
                {
                    const FVector Pivot = PoseComponent[Joints[J]].GetLocation();
                    FVector Current = PoseComponent[Joints[3]].GetLocation() - Pivot;
                    FVector Target = TipTarget - Pivot;
                    Current = (Current - CurlAxis * FVector::DotProduct(Current, CurlAxis)).GetSafeNormal();
                    Target = (Target - CurlAxis * FVector::DotProduct(Target, CurlAxis)).GetSafeNormal();
                    const double Delta = FMath::RadiansToDegrees(FMath::Atan2(FVector::DotProduct(CurlAxis, FVector::CrossProduct(Current, Target)), FVector::DotProduct(Current, Target)));
                    const double Next = FMath::Clamp(Angles[J] + FMath::Clamp(Delta, -20.0, 20.0), MinAngle[J], MaxAngle[J]);
                    RotateJoint(J, CurlAxis, Next - Angles[J]);
                    Angles[J] = Next;
                }
            }
            if (ClipBlend > 0)
            {
                for (int32 J = 0; J < 3; ++J) BoneSpaceTransforms[Joints[J]].SetRotation(Neutral[J]);
                RebuildPose();
            }
        }
        if (ClipBlend > 0)
        {
            const FClipFingerPose& ApproachPose = ClipFingerPoses[Finger];
            const FClipFingerPose& HeldPose = HeldClipGrip.Fingers[Finger];
            const double MirroredClipBlend = GripMirror * ClipBlend;
            const double CurlPlane = FMath::Lerp(ApproachPose.CurlPlaneDegrees, HeldPose.CurlPlaneDegrees, HeldBlend);
            const FVector FlexionAxis = CurlAxis.RotateAngleAxis(CurlPlane * MirroredClipBlend, FingerDirection);
            for (int32 J = 0; J < 3; ++J)
            {
                const double Curl = FMath::Lerp(ApproachPose.CurlDegrees[J], HeldPose.CurlDegrees[J], HeldBlend);
                RotateJoint(J, FlexionAxis, FMath::Lerp(Angles[J], Curl, ClipBlend));
            }
            const double Splay = FMath::Lerp(ApproachPose.SplayDegrees, HeldPose.SplayDegrees, HeldBlend);
            RotateJoint(0, SurfaceNormal, Splay * MirroredClipBlend);
        }
        if (Release > 0)
        {
            for (int32 J = 0; J < 3; ++J)
            {
                FTransform& Local = BoneSpaceTransforms[Joints[J]];
                Local.SetRotation(FQuat::Slerp(Local.GetRotation(), ReferenceLocal[Joints[J]].GetRotation(),
                    Release * 0.8).GetNormalized());
            }
            RebuildPose();
        }
    }
    if (HeldBlend > 0)
    {
        const int32 Palm = BoneIndex(TEXT("palm"));
        if (Palm != INDEX_NONE)
        {
            // Cup the ulnar half of the palm with the ring and little fingers.
            const FQuat PalmCup = ClipFitRotation(HeldClipGrip.PalmRotationDegrees, WristFit * LocalClip, GripMirror, HeldBlend);
            FTransform Bone = PoseComponent[Palm];
            Bone.SetRotation((PalmCup * Bone.GetRotation()).GetNormalized());
            SetComponentBone(Palm, Bone);
        }
    }
    int32 ThumbJoints[4];
    for (int32 J = 0; J < 4; ++J) ThumbJoints[J] = BoneIndex(FString::Printf(TEXT("thumb%d"), J + 1));
    const double LegacyThumbBlend = FMath::Max(RockGrip, ClipBlend);
    if (LegacyThumbBlend > 0)
    {
        // Preserve the rock grip and the established transition into clip pressure.
        const double ThumbFlexDegrees[] = {55, 35, 20};
        for (int32 J = 0; J < 3; ++J)
        {
            FTransform Bone = PoseComponent[ThumbJoints[J]];
            const FQuat Flex(CurlAxis, FMath::DegreesToRadians(ThumbFlexDegrees[J] * (1 - Release * 0.7) * (1 - RockGrip * 0.48)));
            Bone.SetRotation((Flex * Bone.GetRotation()).GetNormalized());
            SetComponentBone(ThumbJoints[J], Bone);
        }
    }
    if (LegacyThumbBlend < 1)
    {
        FQuat LegacyRotations[3];
        for (int32 J = 0; J < 3; ++J)
        {
            LegacyRotations[J] = BoneSpaceTransforms[ThumbJoints[J]].GetRotation();
            BoneSpaceTransforms[ThumbJoints[J]] = ReferenceLocal[ThumbJoints[J]];
        }
        RebuildPose();
        FVector4 Angles = FMath::Lerp(GrippingStapleThumb, ReachingStapleThumb, Release);
        Angles.Y *= GripMirror;
        ApplyThumbAngles(ThumbJoints, CurlAxis, SurfaceNormal, Angles);
        for (int32 J = 0; J < 3; ++J)
        {
            auto& Bone = BoneSpaceTransforms[ThumbJoints[J]];
            Bone.SetRotation(FQuat::Slerp(Bone.GetRotation(), LegacyRotations[J], LegacyThumbBlend).GetNormalized());
        }
        RebuildPose();
    }
    // Oppose the thumb early enough to pass the hanging tether on the way to a free clip.
    const double ThumbBlend = bPickingUpFreeClip ? ClipBlend + 0.30 * ClipBlend * (1.0 - ClipBlend) : ClipBlend;
    PoseClipThumb(Side, ThumbJoints, ThumbBlend, CurlAxis, SurfaceNormal, Gate, HeldBlend, WireGrip);

    if (bPlantedRock)
    {
        if (!bCachedRock)
        {
            TArray<FVector> Triangles, Vertices;
            FRockContactFit Fit;
            if (SkinGloveSurface(Side, Triangles, true, &Vertices))
                Fit = FitRockContact(*Environment, Vertices, Grip + IntoWall * FaceDepth, IntoWall,
                    GetComponentQuat().RotateVector(RockCurlAxis), RockWorldNormal);
            RockClearance = {Grip, RockWorldNormal, Fit.Rotation, GripYaw, Fit.DepthShift, true};
        }
        const FVector SurfaceContact = Contact + WallAdvance * FaceDepth;
        const FQuat Rotation = GetComponentQuat().Inverse() * RockClearance.Rotation * GetComponentQuat();
        const FVector FittedWrist = SurfaceContact + Rotation.RotateVector(WristTarget - SurfaceContact)
            + WallAdvance * RockClearance.DepthShift;
        PlaceArm(FittedWrist, (Rotation * WristRotation).GetNormalized());
    }
}

void UFerrataClimberArms::UpdatePose(const FVector& Eye, const FVector& LeftGrip, const FVector& RightGrip,
                                    float LeftTransfer, float RightTransfer, bool bHanging, bool bVisible,
                                    float LeftReachRelease, float RightReachRelease,
                                    const FQuat& LeftClipRotation, const FQuat& RightClipRotation,
                                    const FFerrataThumbGate& LeftGate, const FFerrataThumbGate& RightGate,
                                    float LeftRockBlend, float RightRockBlend, float LeftGripYaw, float RightGripYaw,
                                    const FVector& HarnessCenter, const FQuat& BodyFacing,
                                    const FFerrataHandTransition& Transition, float LeftWireGrip, float RightWireGrip,
                                    int32 ClimbRow, float DeltaSeconds)
{
    if (!bReady || !bVisible)
    {
        SetClimberVisible(false);
        return;
    }
    SetWorldLocationAndRotation(Eye, BodyFacing);
    SetWorldScale3D(FVector(1.15));
    BoneSpaceTransforms = ReferenceLocal;
    RebuildPose();
    const int32 Chest = GetBoneIndex(TEXT("chest"));
    if (Chest != INDEX_NONE)
    {
        FTransform Body = PoseComponent[Chest];
        Body.SetLocation(FVector(10, 0, -28));
        SetComponentBone(Chest, Body);
    }
    const int32 SideInTransition = bHanging ? INDEX_NONE : Transition.Side;
    if (SideInTransition == INDEX_NONE || SideInTransition != TransitionSide)
        TransitionCorrection = FVector::ZeroVector;
    TransitionSide = SideInTransition;
    const FVector Grips[] = {LeftGrip, RightGrip};
    const float Transfers[] = {LeftTransfer, RightTransfer};
    const float Release[] = {LeftReachRelease, RightReachRelease};
    const FQuat Rotations[] = {LeftClipRotation, RightClipRotation};
    const FFerrataThumbGate Gates[] = {LeftGate, RightGate};
    const float Rock[] = {LeftRockBlend, RightRockBlend};
    const float Yaw[] = {LeftGripYaw, RightGripYaw};
    const float WireGrip[] = {LeftWireGrip, RightWireGrip};
    for (int32 Side = 0; Side < 2; ++Side)
    {
        const auto PoseHand = [&](const FVector& Target) {
            const bool bReaching = Side == SideInTransition && Transition.ClipSpine.IsSet();
            PoseArm(Side, Target, Transfers[Side], bHanging, Release[Side], Rotations[Side], Gates[Side], Rock[Side],
                Yaw[Side], bReaching && Transition.bPickingUpFreeClip, bReaching && !Transition.bPickingUpFreeClip,
                WireGrip[Side]);
        };
        if (Side != SideInTransition)
        {
            PoseHand(Grips[Side]);
            continue;
        }

        TArray<FTransform> BeforeReach = BoneSpaceTransforms;
        PoseHand(Grips[Side]);
        TransitionCorrection = ResolveTransitionClearance(Side, Grips[Side], Rotations[Side], Transfers[Side], Transition);
        if (!TransitionCorrection.IsNearlyZero())
        {
            BoneSpaceTransforms = MoveTemp(BeforeReach);
            RebuildPose();
            PoseHand(Grips[Side] + Rotations[Side].RotateVector(TransitionCorrection));
        }
    }
    MarkRefreshTransformDirty();
    RefreshBoneTransforms();
    PoseClothes(HarnessCenter, bHanging, ClimbRow, DeltaSeconds);
    SetClimberVisible(true);
}
