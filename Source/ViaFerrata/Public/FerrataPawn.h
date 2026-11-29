#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Pawn.h"
#include "ClimbSimulation.h"
#include "FerrataCarabiner.h"
#include "FerrataHardwarePlacement.h"
#include "FerrataLanyard.h"
#include "FerrataPawn.generated.h"

class UCameraComponent;
class USpotLightComponent;
class UFerrataClimberArms;
class UFerrataHarness;
class UProceduralMeshComponent;
class UAudioComponent;
class USoundWaveProcedural;
class AFerrataEnvironment;
class AFerrataScannedCliff;
class UMaterialInterface;
class UFerrataProgress;

UENUM(BlueprintType)
enum class EFerrataScreen : uint8 { Region, Courses, Climbing, Paused, Result };

UCLASS(Blueprintable)
class VIAFERRATA_API AFerrataPawn : public APawn
{
    GENERATED_BODY()
public:
    AFerrataPawn();
    virtual void BeginPlay() override;
    virtual void Tick(float DeltaSeconds) override;
    virtual void SetupPlayerInputComponent(UInputComponent* Input) override;
    const vf::ClimbSimulation& Simulation() const { return Climb; }
    int32 GetActiveCourse() const { return ActiveCourse; }
    bool IsWalkingSection() const;
    int32 GetHandReachPhase() const { return HandReachPhase; }
    int32 GetHandReachLead() const { return HandReachLead; }
    float GetHandReachDuration() const { return HandReaches[0].Duration + HandReaches[1].Duration; }
    int32 GetHandSupportRow(int32 Index) const;
    int32 GetHandReachGoalRow(int32 Index) const { return HandReaches[FMath::Clamp(Index, 0, 1)].Row; }
    FVector GetHandReachGoal(int32 Index) const { return HandReaches[FMath::Clamp(Index, 0, 1)].Goal; }
    FVector GetHandGripContact(int32 Index) const { return HandContacts[FMath::Clamp(Index, 0, 1)]; }
    FVector GetHandPoseTarget(int32 Index) const { return HandPoseTargets[FMath::Clamp(Index, 0, 1)]; }
    int32 GetClipVisualPhase(int32 Index) const { return ClipVisualPhase[FMath::Clamp(Index, 0, 1)]; }
    bool IsClipTransferPending(int32 Side) const;
    bool IsClipInHand(int32 Side) const;
    int32 GetClipTransferSpan(int32 Side) const;
    uint32 GetGearPoseVersion() const { return GearPoseVersion; }
    float GetClipGateAngle(int32 Index) const { return ClipGateAngles[FMath::Clamp(Index, 0, 1)]; }
    FTransform GetClipWorldPose(int32 Index) const;

    UPROPERTY(BlueprintReadOnly, Category="Climbing") EFerrataScreen Screen = EFerrataScreen::Region;
    UPROPERTY(BlueprintReadOnly, Category="Climbing") int32 SelectedCourse = 0;
    UPROPERTY(BlueprintReadOnly, Category="Climbing") bool bCamalenoCompleted = false;
    UPROPERTY(BlueprintReadOnly, Category="Climbing") float BestSeconds = 0;
    UPROPERTY(BlueprintReadOnly, Category="Climbing") float ClimbSeconds = 0;
    UPROPERTY(BlueprintReadOnly, Category="Climbing") FString MenuMessage;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Camera", meta=(ClampMin="0.1",ClampMax="3")) float LookSensitivity = 0.65f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Camera") bool bCameraSway = true;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Environment") TSubclassOf<AFerrataEnvironment> EnvironmentClass;

    UFUNCTION(BlueprintCallable, Category="Climbing") void MoveUp();
    UFUNCTION(BlueprintCallable, Category="Climbing") void MoveDown();
    UFUNCTION(BlueprintCallable, Category="Climbing") void MoveLeft();
    UFUNCTION(BlueprintCallable, Category="Climbing") void MoveRight();
    UFUNCTION(BlueprintCallable, Category="Climbing") void ToggleLeftClip();
    UFUNCTION(BlueprintCallable, Category="Climbing") void ToggleRightClip();
    UFUNCTION(BlueprintCallable, Category="Climbing") void Brace();
    UFUNCTION(BlueprintCallable, Category="Climbing") void Recover();
    UFUNCTION(BlueprintCallable, Category="Climbing") void ReleaseHold();
    UFUNCTION(BlueprintCallable, Category="Climbing") void Confirm();
    UFUNCTION(BlueprintCallable, Category="Climbing") void Back();
    UFUNCTION(BlueprintCallable, Category="Climbing") void QuitFromMenu();
    UFUNCTION(BlueprintCallable, Category="Climbing") void InspectGear();
    UFUNCTION(BlueprintCallable, Category="Climbing") void ViewVista();
    UFUNCTION(BlueprintImplementableEvent, Category="Climbing") void OnClipChanged(int32 ClipIndex, bool bAttached);
    UFUNCTION(BlueprintImplementableEvent, Category="Climbing") void OnClimbPhaseChanged(int32 Phase);

private:
    friend class AFerrataPlaytest; // Scoped synthetic input replay; never enables saves or ordinary playback input.
    bool bReplayLookInput = false;
    FVector2D PendingStickLook = FVector2D::ZeroVector;
    static constexpr float StickLookUnitsPerSecond = 60.0f; // Preserves the previous 60 Hz default angular speed.
    vf::ClimbSimulation Climb;
    int32 ActiveCourse = 0;
    bool bCourseReady = false;
    bool bCourseTravelPending = false;
    FFerrataHardwarePlacement FittedHardware;
    TArray<FVector> FittedStances;
    UPROPERTY() TObjectPtr<UCameraComponent> Camera;
    UPROPERTY() TObjectPtr<USpotLightComponent> TunnelLamp;
    UPROPERTY() TObjectPtr<AFerrataEnvironment> Environment;
    UPROPERTY() TObjectPtr<AFerrataScannedCliff> ScannedCliff;
    UPROPERTY() TObjectPtr<UFerrataProgress> Progress;
    UPROPERTY() TArray<TObjectPtr<UProceduralMeshComponent>> Gear;
    UPROPERTY() TArray<TObjectPtr<UProceduralMeshComponent>> Tethers;
    UPROPERTY() TObjectPtr<UFerrataClimberArms> ClimberArms;
    UPROPERTY() TObjectPtr<UFerrataHarness> Harness;
    UPROPERTY() TObjectPtr<UAudioComponent> WindAudio;
    UPROPERTY() TObjectPtr<USoundWaveProcedural> WindWave;
    UPROPERTY(Transient) TArray<TObjectPtr<UAudioComponent>> AmbientLoops;
    UPROPERTY(Transient) TObjectPtr<UAudioComponent> MountainAmbience;
    struct FAmbientWaterSource
    {
        UAudioComponent* Component = nullptr; // Retained by AmbientLoops and owned by this Pawn.
        TArray<FVector> Centerline;
        float Gain = 0;
        bool bTunnelOnly = false;
    };
    TArray<FAmbientWaterSource> AmbientWaterSources;
    float AmbientExposure = 1.f;
    float AmbientSkyTarget = 1.f;
    float AmbientTunnel = 0.f;
    float AmbientMix = 0.f;
    float AmbientClickDuckSeconds = 0.f;
    float AmbientProbeDelay = 0.f;
    int32 AmbientLastLogState = INDEX_NONE;
    UPROPERTY() TObjectPtr<UMaterialInterface> RopeMaterial;
    FFerrataLanyard Lanyards[2];
    TArray<FVector> RenderedTetherPoints[2];
    float LookYaw = 6;
    float LookPitch = -8;
    float RouteFov = 78;
    float TraverseLean = 0;
    FVector HeadPeek = FVector::ZeroVector;
    FVector LooseGearPeekLocal = FVector::ZeroVector;
    float LooseGearSampleDelay = 0;
    int32 LooseGearSide = INDEX_NONE;
    FQuat BodyFacing = FQuat::Identity;
    int32 HeldWalkDirection = 0;
    float WalkRepeatSeconds = 0;
    float StepAnimation = 0;
    float FaceTuck = 0;
    float TunnelLampBlend = 0;
    enum class EClipPhase : uint8 { Reach, Carry, Return };
    struct FClipTransfer
    {
        int32 Hand = INDEX_NONE;
        int32 Span = INDEX_NONE;
        EClipPhase Phase = EClipPhase::Reach;
        bool bAttaching = false;
        bool bCommitted = false;
        float Time = 0;
        float ApproachSeconds = 0.18f;
        double ApproachRetreat = 0;
        TOptional<double> PickupStation;
        double PickupSlide = 0;
        FVector HandStart = FVector::ZeroVector;
        FTransform ReleasePose = FTransform::Identity;
        FTransform PickedUpPose = FTransform::Identity;
        FFerrataClipPassage Passage;
        FFerrataLanyard ReservedSeat;
    };
    FClipTransfer ClipTransfer;
    struct FHeldClip
    {
        FTransform InitialBodyPose;
        float ElapsedSeconds = 0.f;
        float InitialGateDegrees = 0.f;
    };
    TOptional<FHeldClip> HeldClips[2];
    TArray<int32, TInlineAllocator<4>> QueuedClips;
    float ClipGateAngles[2] = {0,0};
    float ClipGripBlend[2] = {0,0};
    float ClipWireGrip[2] = {0,0};
    int32 ClipVisualPhase[2] = {0,0}; // 0 idle, 1 reach, 2 carry, 3 return; last rendered pose.
    uint32 GearPoseVersion = 0;
    struct FHandReach
    {
        FVector Start = FVector::ZeroVector;
        FVector Goal = FVector::ZeroVector;
        FVector Arc = FVector::ZeroVector;
        float StartRelease = 0;
        float StartRockBlend = 0;
        float GoalRockBlend = 0;
        float StartGripYaw = 0;
        float GoalGripYaw = 0;
        float Duration = 0;
        int32 Row = INDEX_NONE;
    };
    FHandReach HandReaches[2];
    FVector HandContacts[2] = {FVector::ZeroVector, FVector::ZeroVector};
    int32 HandSupportRows[2] = {INDEX_NONE, INDEX_NONE};
    FVector HandPoseTargets[2] = {FVector::ZeroVector, FVector::ZeroVector};
    float HandRelease[2] = {0, 0};
    float HandRockBlend[2] = {0, 0};
    float HandGripYaw[2] = {0, 0};
    float HandReachElapsed = 0;
    int32 HandReachPhase = 0; // 0 planted, 1 reach, 2 optional match.
    int32 HandReachLead = 0;
    int32 HandBodyRow = 0;
    bool bHandsInitialized = false;
    vf::ClimbPhase HandAnimationPhase = vf::ClimbPhase::Climbing;
    double AudioPhase = 0;
    uint32 NoiseSeed = 1234567;
    FVector CameraPosition;
    vf::ClimbPhase PreviousPhase = vf::ClimbPhase::Climbing;
    bool bRecordedCompletion = false;
    bool bPlaytest = false;
    bool bRockfallVisualTriggered = false;
    bool bInspectGear = false;
    bool bViewVista = false;
    bool bFollowRouteView = true;
    bool bBlendLookPreset = false;
    void Move(int Vertical, int Lateral);
    void BeginForwardInput();
    void EndForwardInput();
    void BeginBackwardInput();
    void EndBackwardInput();
    void Clip(int Index);
    void StartQueuedClip();
    void AbortClipTransfer();
    void HoldDetachedClip(int32 Hand, const FTransform& Pose, float GateAngle);
    FTransform PoseHeldClip(int32 Hand, float Dt);
    FTransform PoseClip(int32 Hand, float Dt, const FVector& HarnessCenter, bool bHanging, FVector& HandTarget);
    void StartClimb();
    bool BuildCourse();
    void FitCamalenoCliff();
    void RefreshProgress();
    void LookHorizontal(float Value);
    void LookVertical(float Value);
    void LookStickHorizontal(float Value);
    void LookStickVertical(float Value);
    void SetLookPreset(float Yaw, float Pitch);
    FRotator RouteView(float* RequiredFov = nullptr, const FVector& EyeOffset = FVector::ZeroVector) const;
    FVector GearFocus(int32 LooseSide) const;
    FVector GearHeadPeek(const FVector& Eye, const FVector& Focus) const;
    FVector LooseGearHeadPeek(const FVector& Eye, const FVector& Focus, int32 Side) const;
    FRotator VistaView() const;
    float GetTraverseLean() const;
    void FocusRoute(bool bBlend = true);
    void ApplyHardwarePlacement();
    FVector HoldStance(const vf::Hold& Hold) const;
    FVector EyeForHold(const vf::Hold& Hold) const;
    FQuat FacingAt(int32 Row) const;
    double BridgeDisplacement(int32 Row) const;
    FVector KeepHarnessClear(FVector Eye) const;
    float GripYawForRow(int32 Row) const;
    FVector GripContactForHold(const vf::Hold& Hold, int32 Side, double StapleOffset) const;
    TArray<TStaticArray<FVector,2>> RockGripContacts;
    FVector GetHarnessPin(int32 Side) const;
    void UpdateGear(float DeltaSeconds);
    void FollowBridgeHandlines(int32 Bridge);
    void RelaxWalkingHands(float Dt);
    void ResetHandReach(const vf::Hold& Hold);
    void BeginHandReach(const vf::Hold& Hold);
    void PlanHandReach(int32 Index, const vf::Hold& Hold, float MaxDuration);
    void AdvanceHandReach(float DeltaSeconds);
    void CreateGear();
    void TickSound();
    void InitializeAmbience();
    void TickAmbience(float DeltaSeconds);
    void DuckAmbienceForClick();
    UAudioComponent* CreateAmbientLoop(FName Name, const TCHAR* AssetPath, bool bSpatial);
    void AddWaterAmbience(FName Name, const TCHAR* AssetPath, TArray<FVector> Centerline,
        float Gain, float InnerRadiusCm, float FalloffCm, bool bTunnelOnly = false, float StartTime = 0.f);
    void PlayClick(bool bAttached);
};
