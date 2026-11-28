#include "FerrataClimberArms.h"
#include "Engine/SkeletalMesh.h"
#include "Materials/MaterialInterface.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkinWeightVertexBuffer.h"

UFerrataClimberArms::UFerrataClimberArms()
{
    PrimaryComponentTick.bCanEverTick = false;
    SetCollisionEnabled(ECollisionEnabled::NoCollision);
    SetGenerateOverlapEvents(false);
    SetBoundsScale(3.0f);
}

bool UFerrataClimberArms::InitializeArms()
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
        for (const TCHAR* Finger : {TEXT("thumb"), TEXT("point"), TEXT("middle"), TEXT("ring"), TEXT("pink")})
            for (int32 Joint = 1; Joint <= 4; ++Joint)
                if (Skeleton.FindBoneIndex(FName(*FString::Printf(TEXT("%s%s%d"), *Prefix, Finger, Joint))) == INDEX_NONE)
                {
                    UE_LOG(LogTemp, Error, TEXT("Climber rig is missing an authored finger joint"));
                    SetVisibility(false);
                    return false;
                }
    }
    CacheThumbPads();
    bReady = true;
    return true;
}

void UFerrataClimberArms::CacheThumbPads()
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
        const FString Prefix = Side == 0 ? TEXT("L_") : TEXT("R_");
        const int32 Distal = GetBoneIndex(FName(*(Prefix+TEXT("thumb3"))));
        const int32 Tip = GetBoneIndex(FName(*(Prefix+TEXT("thumb4"))));
        const int32 Middle = GetBoneIndex(FName(*(Prefix+TEXT("middle1"))));
        const FVector Base = ReferenceComponent[Distal].GetLocation();
        const FVector Axis = (ReferenceComponent[Tip].GetLocation()-Base).GetSafeNormal();
        const double Length = FVector::Distance(ReferenceComponent[Tip].GetLocation(), Base);
        FVector PadDirection = ReferenceComponent[Middle].GetLocation()-Base;
        PadDirection = (PadDirection-Axis*FVector::DotProduct(PadDirection, Axis)).GetSafeNormal();
        TMap<int32,int32> VertexMap;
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
                if (Along < 0.25 || Along > 1.25 || FVector::DotProduct(Normal,PadDirection) < 0.15) continue;
                FPadVertex Pad;
                Pad.RenderIndex = Vertex;
                Pad.ReferencePosition = Position;
                double DistalWeight = 0;
                for (uint32 Influence = 0; Influence < Weights->GetMaxBoneInfluences(); ++Influence)
                {
                    const double Weight = Weights->GetBoneWeight(Vertex,Influence)/65535.0;
                    if (Weight <= 0) continue;
                    const int32 BoneMapIndex = Weights->GetBoneIndex(Vertex,Influence);
                    if (!Section.BoneMap.IsValidIndex(BoneMapIndex)) continue;
                    const int32 Bone = Section.BoneMap[BoneMapIndex];
                    if (Bone == Distal) DistalWeight += Weight;
                    Pad.Influences.Add({Bone,ReferenceComponent[Bone].InverseTransformPosition(Position),Weight});
                }
                if (DistalWeight < 0.5) continue;
                VertexMap.Add(Vertex,ThumbPads[Side].Add(MoveTemp(Pad)));
                Center += Position;
            }
        }
        if (!ThumbPads[Side].IsEmpty()) Center /= ThumbPads[Side].Num();
        double Nearest = TNumericLimits<double>::Max();
        for (int32 I = 0; I+2 < Indices->Num(); I += 3)
        {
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
    for (const FPadInfluence& Influence : ThumbPads[Side][Index].Influences)
        Position += PoseComponent[Influence.Bone].TransformPosition(Influence.BoneLocalPosition)*Influence.Weight;
    return Position;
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

void UFerrataClimberArms::FitThumbToGate(int32 Side, double Blend, const FVector& CurlAxis, const FVector& SurfaceNormal, const FFerrataThumbGate& Gate)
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
    const FString Prefix = Side == 0 ? TEXT("L_") : TEXT("R_");
    int32 Joints[3];
    FTransform RungPose[3];
    for (int32 J = 0; J < 3; ++J)
    {
        Joints[J] = GetBoneIndex(FName(*FString::Printf(TEXT("%sthumb%d"),*Prefix,J+1)));
        RungPose[J] = BoneSpaceTransforms[Joints[J]];
        BoneSpaceTransforms[Joints[J]] = ReferenceLocal[Joints[J]];
    }
    RebuildPose();
    // The thumb's CMC has opposition/abduction, unlike the four finger hinges.
    // Derive its axes from the authored thumb, not the rung's finger-curl axis.
    const FVector ThumbDirection = (PoseComponent[Joints[1]].GetLocation()-PoseComponent[Joints[0]].GetLocation()).GetSafeNormal();
    const FVector OppositionAxis = FVector::CrossProduct(ThumbDirection,SurfaceNormal).GetSafeNormal(SMALL_NUMBER,CurlAxis);
    const FVector AbductionAxis = FVector::CrossProduct(ThumbDirection,OppositionAxis).GetSafeNormal();
    FVector LocalAxes[4];
    LocalAxes[0] = PoseComponent[Joints[0]].InverseTransformVectorNoScale(OppositionAxis);
    LocalAxes[1] = PoseComponent[Joints[0]].InverseTransformVectorNoScale(AbductionAxis);
    for (int32 J = 1; J < 3; ++J)
    {
        const int32 Child = GetBoneIndex(FName(*FString::Printf(TEXT("%sthumb%d"),*Prefix,J+2)));
        const FVector Direction = (PoseComponent[Child].GetLocation()-PoseComponent[Joints[J]].GetLocation()).GetSafeNormal();
        const FVector Hinge = FVector::CrossProduct(Direction,-SurfaceNormal).GetSafeNormal(SMALL_NUMBER,CurlAxis);
        LocalAxes[J+1] = PoseComponent[Joints[J]].InverseTransformVectorNoScale(Hinge);
    }
    const FIntVector ContactTriangle = ThumbContactTriangle[Side];
    const auto PadPoint = [this,Side,ContactTriangle]() {
        return (SkinPadVertex(Side,ContactTriangle.X)+SkinPadVertex(Side,ContactTriangle.Y)+SkinPadVertex(Side,ContactTriangle.Z))/3;
    };
    const FVector Current = PadPoint();
    // Contact the reachable part of the actual sleeve, rather than insisting on
    // its midpoint while the gate rotates away from the thumb base.
    const double Along = FMath::Clamp(FVector::DotProduct(Current-Start,GateAxis)/GateAxis.SizeSquared(),0.1,0.9);
    const FVector SleeveCenter = Start+Along*GateAxis;
    const FVector FromCenter = Current-SleeveCenter;
    const FVector Radial = (FromCenter-GateAxis*(FVector::DotProduct(FromCenter,GateAxis)/GateAxis.SizeSquared())).GetSafeNormal(SMALL_NUMBER,-SurfaceNormal);
    // A 1.2 mm air margin keeps the finite skin triangles outside the metal
    // after discretized joint fitting; it is smaller than the visual contact limit.
    const double Clearance = 0.12/GetComponentScale().X;
    const FVector Target = SleeveCenter+Radial*(Radius+Clearance);
    ThumbGateTargets[Side] = GetComponentTransform().TransformPosition(Target);
    const auto Apply = [this,Side,&Joints,&LocalAxes]() {
        for (int32 J = 0; J < 3; ++J) BoneSpaceTransforms[Joints[J]] = ReferenceLocal[Joints[J]];
        RebuildPose();
        for (int32 Parameter = 0; Parameter < 4; ++Parameter)
        {
            const int32 Joint = Joints[Parameter == 0 ? 0 : Parameter-1];
            FTransform Bone = PoseComponent[Joint];
            const FVector Axis = Bone.TransformVectorNoScale(LocalAxes[Parameter]).GetSafeNormal();
            Bone.SetRotation((FQuat(Axis,FMath::DegreesToRadians(ThumbFitAngles[Side][Parameter]))*Bone.GetRotation()).GetNormalized());
            SetComponentBone(Joint,Bone);
        }
    };
    const auto Cost = [this,Side,&PadPoint,&Target,&Start,&GateAxis,Radius,Clearance]() {
        double Value = FVector::DistSquared(PadPoint(),Target);
        TArray<FVector,TInlineAllocator<64>> Points;
        for (int32 I = 0; I < ThumbPads[Side].Num(); ++I)
            Points.Add(SkinPadVertex(Side,I));
        const auto SurfacePenalty = [&Start,&GateAxis,Radius,Clearance](const FVector& Point) {
            const double Along = FVector::DotProduct(Point-Start,GateAxis)/GateAxis.SizeSquared();
            if (Along < 0 || Along > 1) return 0.0;
            const double Depth = FMath::Max(0.0,Radius+Clearance-FVector::Distance(Point,Start+Along*GateAxis));
            return Depth*Depth*8;
        };
        for (const FVector& Point : Points) Value += SurfacePenalty(Point);
        // Match the independent native check's surface sampling. Vertices alone
        // miss a flat triangle cutting through the sleeve between its corners.
        for (const FIntVector& Triangle : ThumbPadTriangles[Side])
        {
            const FVector A = Points[Triangle.X], B = Points[Triangle.Y], C = Points[Triangle.Z];
            Value += SurfacePenalty((A+B+C)/3);
            Value += SurfacePenalty((A+B)*0.5)+SurfacePenalty((B+C)*0.5)+SurfacePenalty((C+A)*0.5);
        }
        return Value;
    };
    // Rest-relative CMC opposition/abduction and MCP/IP flexion. The distal
    // joints allow only modest extension; neither bone lengths nor wrist move.
    const double MinAngles[4] = {-70,-70,-15,-15}, MaxAngles[4] = {70,70,65,65};
    for (int32 I = 0; I < 4; ++I) ThumbFitAngles[Side][I] = FMath::Clamp(ThumbFitAngles[Side][I],MinAngles[I],MaxAngles[I]);
    Apply();
    double Best = Cost();
    for (double Step : {18.0,9.0,4.5,2.25,1.0})
        for (int32 Pass = 0; Pass < 3; ++Pass)
            for (int32 Parameter = 0; Parameter < 4; ++Parameter)
            {
                const double Original = ThumbFitAngles[Side][Parameter];
                double BestAngle = Original;
                for (double Direction : {-1.0,1.0})
                {
                    ThumbFitAngles[Side][Parameter] = FMath::Clamp(Original+Direction*Step,MinAngles[Parameter],MaxAngles[Parameter]);
                    if (FMath::Square(ThumbFitAngles[Side][0])+FMath::Square(ThumbFitAngles[Side][1]) > FMath::Square(75.0)) continue;
                    Apply();
                    const double Candidate = Cost();
                    if (Candidate < Best) { Best = Candidate; BestAngle = ThumbFitAngles[Side][Parameter]; }
                }
                ThumbFitAngles[Side][Parameter] = BestAngle;
                Apply();
            }
    for (int32 J = 0; J < 3; ++J)
        BoneSpaceTransforms[Joints[J]].SetRotation(FQuat::Slerp(RungPose[J].GetRotation(),BoneSpaceTransforms[Joints[J]].GetRotation(),Blend).GetNormalized());
    RebuildPose();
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

void UFerrataClimberArms::PoseArm(int32 Side, const FVector& Grip, float Transfer, bool bHanging, float ReachRelease,
                                const FQuat& ClipRotation, const FFerrataThumbGate& Gate, float RockBlend, float GripYaw)
{
    const int32 Upper = ArmBones[Side][0], Elbow = ArmBones[Side][1], Wrist = ArmBones[Side][2];
    const double Sign = Side == 0 ? -1.0 : 1.0;
    const FTransform WorldToComponent = GetComponentTransform().Inverse();
    const FString Prefix = Side == 0 ? TEXT("L_") : TEXT("R_");
    const auto BoneIndex = [this, &Prefix](const FString& Name) { return GetBoneIndex(FName(*(Prefix + Name))); };
    const int32 Middle = BoneIndex(TEXT("middle1"));
    const FVector RefForward = (ReferenceComponent[Middle].GetLocation() - ReferenceComponent[Wrist].GetLocation()).GetSafeNormal();
    const FVector RefAcross = (ReferenceComponent[BoneIndex(TEXT("point1"))].GetLocation() - ReferenceComponent[BoneIndex(TEXT("pink1"))].GetLocation()).GetSafeNormal();
    const FQuat ReferenceFrame = FRotationMatrix::MakeFromXY(RefForward, RefAcross).ToQuat();
    const double ClipBlend = FMath::Clamp(static_cast<double>(Transfer), 0.0, 1.0);
    const double RockGrip = bHanging ? 0.0 : FMath::Clamp(static_cast<double>(RockBlend), 0.0, 1.0) * (1.0 - ClipBlend);
    const double Release = FMath::Clamp(static_cast<double>(ReachRelease), 0.0, 1.0);
    const double ReachAcross = Grip.Y - GetComponentLocation().Y - Sign * 20;
    // Seat the open wrist on the fitted bar, then blend into the carabiner's frame.
    // The fully clipped and hanging poses keep their calibrated axes.
    const double StapleYaw = bHanging || ClipBlend == 1.0 ? 0.0 : GripYaw;
    const FQuat StapleRotation(FVector::UpVector, FMath::DegreesToRadians(StapleYaw));
    const FVector StapleNormal = StapleRotation.RotateVector(FVector::ForwardVector);
    const FQuat Approach(FVector::ForwardVector, FMath::DegreesToRadians(FMath::Clamp(-ReachAcross * 0.48, -18.0, 18.0) * Release));
    const FVector ApproachUp = StapleRotation.RotateVector(Approach.RotateVector(FVector::UpVector));
    const FVector ApproachAcross = StapleRotation.RotateVector(Approach.RotateVector(FVector(0, -Sign, 0)));
    const FVector AnchorFingerDirection = FMath::Lerp(ApproachUp, ClipRotation.RotateVector(FVector(0, -Sign, 0)), ClipBlend).GetSafeNormal();
    const FVector AnchorNormal = FMath::Lerp(StapleNormal, ClipRotation.RotateVector(FVector::ForwardVector), ClipBlend).GetSafeNormal();
    // Rotate the clipping palm around the fixed middle knuckle. Both clips have
    // their gate on the same local side: mirroring this roll put the right thumb
    // across its own palm, while the left needed extension to reach the gate.
    // The right thumb needs another 7.5 degrees to approach the closed sleeve
    // without saturating its opposition and distal-flex limits during attach.
    const double PalmRollDegrees = Side == 0 ? 35.0 : 42.5;
    const FQuat PalmRoll(ClipRotation.RotateVector(FVector::UpVector),FMath::DegreesToRadians(PalmRollDegrees*ClipBlend));
    const FQuat RockTilt(StapleNormal, FMath::DegreesToRadians(Sign * 8.0 * RockGrip));
    const FVector FingerDirection = PalmRoll.RotateVector(RockTilt.RotateVector(AnchorFingerDirection));
    const FVector Across = PalmRoll.RotateVector(RockTilt.RotateVector(
        FMath::Lerp(ApproachAcross, ClipRotation.RotateVector(-FVector::UpVector), ClipBlend).GetSafeNormal()));
    const FVector SurfaceNormal = PalmRoll.RotateVector(AnchorNormal);
    const FQuat GripFrame = FRotationMatrix::MakeFromXY(FingerDirection, Across).ToQuat();
    const FQuat WristRotation = (GripFrame * ReferenceFrame.Inverse() * ReferenceComponent[Wrist].GetRotation()).GetNormalized();
    const double Scale = GetComponentScale().X;
    const FVector Contact = WorldToComponent.TransformPosition(Grip);
    // Locate the actual imported middle knuckle next to the bar, then derive the wrist.
    // This replaces the old primitive-hand setback with measured reference bone geometry.
    const FVector KnuckleOffset = ReferenceComponent[Wrist].InverseTransformPosition(ReferenceComponent[Middle].GetLocation());
    const FVector KnuckleTarget = Contact + (-AnchorNormal * 2.8 + AnchorFingerDirection * 0.6) / Scale;
    const FVector WristTarget = KnuckleTarget - WristRotation.RotateVector(KnuckleOffset);
    FVector Shoulder = WorldToComponent.TransformPosition(GetComponentLocation() + FVector(0, Sign * 20, -32-8*RockGrip));
    const double UpperLength = FVector::Distance(ReferenceComponent[Upper].GetLocation(), ReferenceComponent[Elbow].GetLocation());
    const double LowerLength = FVector::Distance(ReferenceComponent[Elbow].GetLocation(), ReferenceComponent[Wrist].GetLocation());
    FVector Reach = WristTarget - Shoulder;
    // Body leans toward distant holds; authored arm lengths are never stretched.
    const double MaxReach = (UpperLength + LowerLength) * 0.98;
    if (Reach.Size() > MaxReach)
    {
        Shoulder += Reach.GetSafeNormal() * (Reach.Size() - MaxReach);
        Reach = WristTarget - Shoulder;
    }
    const double Distance = FMath::Clamp(Reach.Size(), FMath::Abs(UpperLength - LowerLength) + 0.01, MaxReach);
    const FVector Axis = Reach.GetSafeNormal();
    const FVector Pole(0, Sign * 0.5, -1);
    FVector Bend = (Pole - Axis * FVector::DotProduct(Pole, Axis)).GetSafeNormal();
    if (Bend.IsNearlyZero()) Bend = FVector::RightVector;
    const double Along = (UpperLength * UpperLength - LowerLength * LowerLength + Distance * Distance) / (2 * Distance);
    const double Out = FMath::Sqrt(FMath::Max(0.0, UpperLength * UpperLength - Along * Along));
    const FVector ElbowTarget = Shoulder + Axis * Along + Bend * Out;
    FTransform UpperTransform = PoseComponent[Upper];
    UpperTransform.SetLocation(Shoulder);
    SetComponentBone(Upper, UpperTransform);
    AimBone(Upper, Elbow, ElbowTarget - Shoulder);
    AimBone(Elbow, Wrist, WristTarget - ElbowTarget);

    FTransform WristTransform = PoseComponent[Wrist];
    WristTransform.SetRotation(WristRotation);
    SetComponentBone(Wrist, WristTransform);
    if (bHanging) return;

    const FVector CurlAxis = FVector::CrossProduct(FingerDirection, SurfaceNormal).GetSafeNormal();
    const double Radius = FMath::Lerp(1.7, 1.25, ClipBlend) / Scale;
    for (const TCHAR* Finger : {TEXT("point"), TEXT("middle"), TEXT("ring"), TEXT("pink")})
    {
        int32 Joints[4];
        for (int32 J = 0; J < 4; ++J)
            Joints[J] = BoneIndex(FString::Printf(TEXT("%s%d"), Finger, J + 1));
        // Neutralize each imported finger's rest flex before fitting its actual segment lengths.
        for (int32 J = 0; J < 3; ++J) AimBone(Joints[J], Joints[J + 1], FingerDirection);
        double Angles[] = {FMath::Lerp(70.0, 10.0, RockGrip), FMath::Lerp(90.0, 20.0, RockGrip), FMath::Lerp(75.0, 10.0, RockGrip)};
        const auto Curl = [this, &Joints, &CurlAxis](int32 Joint, double Degrees)
        {
            FTransform Bone = PoseComponent[Joints[Joint]];
            Bone.SetRotation((FQuat(CurlAxis, FMath::DegreesToRadians(Degrees)) * Bone.GetRotation()).GetNormalized());
            SetComponentBone(Joints[Joint], Bone);
        };
        for (int32 J = 0; J < 3; ++J) Curl(J, Angles[J]);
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
                Curl(J, Next - Angles[J]);
                Angles[J] = Next;
            }
        }
        for (int32 J = 0; J < 3; ++J)
        {
            FTransform& Local=BoneSpaceTransforms[Joints[J]];
            Local.SetRotation(FQuat::Slerp(Local.GetRotation(),ReferenceLocal[Joints[J]].GetRotation(),
                Release * 0.8).GetNormalized());
        }
        RebuildPose();
    }
    // Fixed flex keeps the thumb outside the palm; endpoint CCD crossed the glove.
    // Measured source joints put the tip 2.2cm behind and 1.6cm below the rung.
    const double ThumbFlexDegrees[] = {55, 35, 20};
    for (int32 Joint = 1; Joint <= 3; ++Joint)
    {
        const int32 Index = BoneIndex(FString::Printf(TEXT("thumb%d"), Joint));
        FTransform Bone = PoseComponent[Index];
        const FQuat Flex(CurlAxis, FMath::DegreesToRadians(ThumbFlexDegrees[Joint - 1] * (1 - Release * 0.7) * (1 - RockGrip * 0.48)));
        Bone.SetRotation((Flex * Bone.GetRotation()).GetNormalized());
        SetComponentBone(Index, Bone);
    }
    FitThumbToGate(Side,ClipBlend,CurlAxis,SurfaceNormal,Gate);
}

void UFerrataClimberArms::UpdatePose(const FVector& Eye, const FVector& LeftGrip, const FVector& RightGrip,
                                    float LeftTransfer, float RightTransfer, bool bHanging, bool bVisible,
                                    float LeftReachRelease, float RightReachRelease,
                                    const FQuat& LeftClipRotation, const FQuat& RightClipRotation,
                                    const FFerrataThumbGate& LeftGate, const FFerrataThumbGate& RightGate,
                                    float LeftRockBlend, float RightRockBlend, float LeftGripYaw, float RightGripYaw)
{
    SetVisibility(bReady && bVisible);
    if (!bReady || !bVisible) return;
    SetWorldLocationAndRotation(Eye, FRotator::ZeroRotator);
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
    PoseArm(0, LeftGrip, LeftTransfer, bHanging, LeftReachRelease, LeftClipRotation, LeftGate, LeftRockBlend, LeftGripYaw);
    PoseArm(1, RightGrip, RightTransfer, bHanging, RightReachRelease, RightClipRotation, RightGate, RightRockBlend, RightGripYaw);
    MarkRefreshTransformDirty();
    RefreshBoneTransforms();
}
