#pragma once

#include "CoreMinimal.h"
#include "Components/PoseableMeshComponent.h"
#include "FerrataClimberArms.generated.h"

class UProceduralMeshComponent;
class AFerrataEnvironment;
struct FFerrataRopeObstacle;

struct FFerrataThumbGate
{
    FVector Start = FVector::ZeroVector;
    FVector End = FVector::ZeroVector;
    float Radius = 0.75f;
    float OpenDegrees = 0.f;
};

struct FFerrataHandObstacle
{
    enum class EKind : uint8 { Frame, Gate, Wire, Lanyard, AdjacentClip, Count };
    FVector Start;
    FVector End;
    double Radius;
    EKind Kind;
};

struct FFerrataHandTransition
{
    static constexpr double SeatedReachBlendEnd = 0.983;

    int32 Side = INDEX_NONE;
    double DeltaSeconds = 0;
    bool bPickingUpFreeClip = false;
    TOptional<FVector> ClipSpine;
    TArray<FFerrataHandObstacle> Obstacles;
};

struct FFerrataThumbDiagnostic
{
    FVector SolverPad, DefaultSkinnedPad, ExplicitSkinnedPad, Target, Wrist, ThumbBase;
    FVector4 Angles = FVector4(0, 0, 0, 0);
    double SolverVsDefaultCm = 0, ExplicitVsDefaultCm = 0, SolverVsExplicitCm = 0;
    double BonePositionDifferenceCm = 0, BoneRotationDifferenceDegrees = 0, InverseBindDifference = 0;
    double BaseToTargetCm = 0, ChainLengthCm = 0;
};

struct FFerrataGloveBindMesh
{
    struct FInfluence
    {
        int32 Bone;
        FVector BoneLocalPosition;
        double Weight;
    };
    TArray<TArray<FInfluence>> VertexInfluences;
    TArray<FIntVector> Triangles;
    TArray<FIntVector> ThumbPadTriangles;
    TArray<FName> BoneNames;
    TArray<int32> BoneParents;
};

/** Authored skinned gloves: two-bone reach and articulated finger grip, no generated hand geometry. */
UCLASS(ClassGroup=(Climbing), meta=(BlueprintSpawnableComponent))
class VIAFERRATA_API UFerrataClimberArms : public UPoseableMeshComponent
{
    GENERATED_BODY()
public:
    UFerrataClimberArms();
    bool InitializeArms(AFerrataEnvironment* Environment);
    void SetClimberVisible(bool bVisible);
    UProceduralMeshComponent* GetClothesMesh() const { return Clothes.Get(); }
    bool ReadArmJoints(FVector (&Joints)[2][3]) const;
    bool ReadSleeveSeparation(double (&Gaps)[2]) const;
    static constexpr int32 RopeObstaclesPerGlove = 19;
    bool ReadRopeObstacles(FFerrataRopeObstacle (&Obstacles)[2 * RopeObstaclesPerGlove], const double (&ThumbClearance)[2]) const;
    static FVector ClipGripKnuckleOffset(int32 Side, float WireGrip = 0);
    // Grip arguments are world-space rock, staple or carabiner targets before hand offset.
    // Grip yaw follows the staple's world angle about the upright axis in degrees.
    void UpdatePose(const FVector& Eye, const FVector& LeftGrip, const FVector& RightGrip,
                    float LeftTransfer, float RightTransfer, bool bHanging, bool bVisible,
                    float LeftReachRelease, float RightReachRelease,
                    const FQuat& LeftClipRotation, const FQuat& RightClipRotation,
                    const FFerrataThumbGate& LeftGate, const FFerrataThumbGate& RightGate,
                    float LeftRockBlend, float RightRockBlend, float LeftGripYaw, float RightGripYaw,
                    const FVector& HarnessCenter, const FQuat& BodyFacing,
                    const FFerrataHandTransition& Transition, float LeftWireGrip = 0, float RightWireGrip = 0);
    // Selective UE CPU skinning of imported pad triangles; no render-thread flush.
    bool GetThumbPadTriangles(int32 Side, TArray<FVector>& WorldTriangles, FFerrataThumbDiagnostic* Diagnostic = nullptr);
    bool GetGloveSurface(int32 Side, TArray<FVector>& WorldTriangles, TArray<FVector>* WorldVertices = nullptr);
    bool ReadGloveBindMesh(int32 Side, FFerrataGloveBindMesh& Mesh) const;
private:
    struct FSkinInfluence { int32 Bone; FVector BoneLocalPosition; double Weight; };
    struct FClothesVertex
    {
        FVector Position;
        FVector Normal;
        FVector Tangent;
        bool bFlipTangent;
    };
    struct FClothesSection
    {
        TArray<FClothesVertex> Reference;
        TArray<FVector2D> UV;
    };
    struct FSleeveOpening
    {
        FClothesSection Ring;
        TArray<TArray<FSkinInfluence>> RimSkin;
        FVector IntoBody;
    };
    UPROPERTY(Transient) TObjectPtr<UProceduralMeshComponent> Clothes;
    TArray<FClothesSection> ClothesSections;
    FSleeveOpening SleeveOpenings[2];
    struct FLegPose { double TiltDegrees = 0; double HipRetreatCm = 0; };
    TWeakObjectPtr<AFerrataEnvironment> ClothesEnvironment;
    TArray<FVector> LegProbes[2];
    FVector LastLegWaist = FVector::ZeroVector;
    FVector LastLegForward = FVector::ForwardVector;
    FLegPose LastLegPose;
    bool bLegPoseReady = false;
    bool bLastPoseHanging = false;
    bool bClothesPosed = false;
    void InitializeClothes();
    void SampleSleeveOpenings();
    void CacheLegProbes();
    FLegPose ResolveLegPose(const FVector& Waist, bool bHanging);
    void PoseClothes(const FVector& HarnessCenter, bool bHanging);
    void ReadSleeveRim(int32 Side, TArray<FVector>& WorldRim) const;
    void PoseSleeveConnection(int32 Side, const FVector& Socket);

    struct FPadVertex { int32 RenderIndex; FVector ReferencePosition; TArray<FSkinInfluence> Influences; };
    TArray<FPadVertex> ThumbPads[2];
    TArray<FIntVector> ThumbPadTriangles[2];
    TArray<int32> GloveVertices[2];
    TArray<FIntVector> GloveTriangles[2];
    FVector TransitionCorrection = FVector::ZeroVector;
    int32 TransitionSide = INDEX_NONE;
    FIntVector ThumbContactTriangle[2];
    double ThumbFitAngles[2][4] = {{0,0,0,0}, {0,0,0,0}};
    FVector ThumbGateTargets[2] = {FVector::ZeroVector,FVector::ZeroVector};
    TArray<FTransform> ReferenceLocal;
    TArray<FTransform> ReferenceComponent;
    TArray<FTransform> PoseComponent;
    TArray<int32> Parents;
    int32 ArmBones[2][3] = {{INDEX_NONE, INDEX_NONE, INDEX_NONE}, {INDEX_NONE, INDEX_NONE, INDEX_NONE}};
    int32 FingerBones[2][5][4]{};
    struct FRockClearance
    {
        FVector Grip = FVector::ZeroVector;
        FVector Normal = FVector::ForwardVector;
        FQuat Rotation = FQuat::Identity;
        float Yaw = 0;
        double DepthShift = 0;
        bool bValid = false;
    };
    FRockClearance RockClearances[2];
    bool bReady = false;
    void RebuildPose();
    void SetComponentBone(int32 Index, const FTransform& Transform);
    void AimBone(int32 Index, int32 Child, const FVector& Direction);
    void PoseArm(int32 Side, const FVector& Grip, float Transfer, bool bHanging, float ReachRelease,
                 const FQuat& ClipRotation, const FFerrataThumbGate& Gate, float RockBlend, float GripYaw,
                 bool bPickingUpFreeClip, bool bReachingForSeatedClip, float WireGrip);
    void CacheHandSurfaces();
    bool SkinGloveSurface(int32 Side, TArray<FVector>& WorldTriangles, bool bUseSolverPose, TArray<FVector>* WorldVertices = nullptr);
    FVector ResolveTransitionClearance(int32 Side, const FVector& Target, const FQuat& ClipRotation,
                                       double Transfer, const FFerrataHandTransition& Transition);
    FVector SkinPadVertex(int32 Side, int32 Index) const;
    void ApplyThumbAngles(const int32 (&Joints)[4], const FVector& CurlAxis, const FVector& SurfaceNormal, const FVector4& Angles);
    void PoseClipThumb(int32 Side, const int32 (&Joints)[4], double Blend, const FVector& CurlAxis,
                       const FVector& SurfaceNormal, const FFerrataThumbGate& Gate, double HeldBlend, double WireGrip);
};
