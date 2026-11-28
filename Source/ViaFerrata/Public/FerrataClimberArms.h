#pragma once

#include "CoreMinimal.h"
#include "Components/PoseableMeshComponent.h"
#include "FerrataClimberArms.generated.h"

struct FFerrataThumbGate
{
    FVector Start = FVector::ZeroVector;
    FVector End = FVector::ZeroVector;
    float Radius = 0.75f;
};

struct FFerrataThumbDiagnostic
{
    FVector SolverPad, DefaultSkinnedPad, ExplicitSkinnedPad, Target, Wrist, ThumbBase;
    FVector4 Angles = FVector4(0, 0, 0, 0);
    double SolverVsDefaultCm = 0, ExplicitVsDefaultCm = 0, SolverVsExplicitCm = 0;
    double BonePositionDifferenceCm = 0, BoneRotationDifferenceDegrees = 0, InverseBindDifference = 0;
    double BaseToTargetCm = 0, ChainLengthCm = 0;
};

/** Authored skinned gloves: two-bone reach and articulated finger grip, no generated hand geometry. */
UCLASS(ClassGroup=(Climbing), meta=(BlueprintSpawnableComponent))
class VIAFERRATA_API UFerrataClimberArms : public UPoseableMeshComponent
{
    GENERATED_BODY()
public:
    UFerrataClimberArms();
    bool InitializeArms();
    // Grip arguments are world-space rock, staple or carabiner targets before hand offset.
    // Grip yaw follows the staple's world angle about the upright axis in degrees.
    void UpdatePose(const FVector& Eye, const FVector& LeftGrip, const FVector& RightGrip,
                    float LeftTransfer, float RightTransfer, bool bHanging, bool bVisible,
                    float LeftReachRelease=0, float RightReachRelease=0,
                    const FQuat& LeftClipRotation=FQuat::Identity, const FQuat& RightClipRotation=FQuat::Identity,
                    const FFerrataThumbGate& LeftGate=FFerrataThumbGate(), const FFerrataThumbGate& RightGate=FFerrataThumbGate(),
                    float LeftRockBlend=0, float RightRockBlend=0, float LeftGripYaw=0, float RightGripYaw=0);
    // Selective UE CPU skinning of imported pad triangles; no render-thread flush.
    bool GetThumbPadTriangles(int32 Side, TArray<FVector>& WorldTriangles, FFerrataThumbDiagnostic* Diagnostic = nullptr);
private:
    struct FPadInfluence { int32 Bone; FVector BoneLocalPosition; double Weight; };
    struct FPadVertex { int32 RenderIndex; FVector ReferencePosition; TArray<FPadInfluence> Influences; };
    TArray<FPadVertex> ThumbPads[2];
    TArray<FIntVector> ThumbPadTriangles[2];
    FIntVector ThumbContactTriangle[2];
    double ThumbFitAngles[2][4] = {{0,0,0,0}, {0,0,0,0}};
    FVector ThumbGateTargets[2] = {FVector::ZeroVector,FVector::ZeroVector};
    TArray<FTransform> ReferenceLocal;
    TArray<FTransform> ReferenceComponent;
    TArray<FTransform> PoseComponent;
    TArray<int32> Parents;
    int32 ArmBones[2][3] = {{INDEX_NONE, INDEX_NONE, INDEX_NONE}, {INDEX_NONE, INDEX_NONE, INDEX_NONE}};
    bool bReady = false;
    void RebuildPose();
    void SetComponentBone(int32 Index, const FTransform& Transform);
    void AimBone(int32 Index, int32 Child, const FVector& Direction);
    void PoseArm(int32 Side, const FVector& Grip, float Transfer, bool bHanging, float ReachRelease,
                 const FQuat& ClipRotation, const FFerrataThumbGate& Gate, float RockBlend, float GripYaw);
    void CacheThumbPads();
    FVector SkinPadVertex(int32 Side, int32 Index) const;
    void FitThumbToGate(int32 Side, double Blend, const FVector& CurlAxis, const FVector& SurfaceNormal, const FFerrataThumbGate& Gate);
};
