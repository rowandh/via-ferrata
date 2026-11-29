#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "FerrataLanyard.h"
#include "FerrataPlaytest.generated.h"

class AFerrataPawn;
class UPlayerInput;
class ACameraActor;
class UProceduralMeshComponent;
class FJsonValue;
class FJsonObject;
struct FKey;

// Drives the same Pawn commands as player input, then records native rendered frames.
UCLASS(NotBlueprintable)
class VIAFERRATA_API AFerrataPlaytest : public AActor
{
    GENERATED_BODY()
public:
    AFerrataPlaytest();
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
    virtual void Tick(float DeltaSeconds) override;

private:
    UPROPERTY() TObjectPtr<AFerrataPawn> Pawn;
    UPROPERTY(Transient) TObjectPtr<ACameraActor> VisualReviewCamera;
    FString Scenario;
    FString OutputDirectory;
    FString ResultMessage;
    TArray<TSharedPtr<FJsonValue>> Actions;
    TArray<FString> Screenshots;
    TArray<FString> AmbienceCaptures;
    TArray<double> FrameIntervalsMs;
    bool bWholeCampaign = false;
    bool bRecordAmbience = false;
    double AmbienceCaptureStartedAt = -1.0;
    bool bCanopyBenchmarkRequested = false;
    bool bRidgeBenchmarkRequested = false;
    bool bPastureCompareRequested = false;
    bool bCanopyInspectRequested = false;
    bool bSceneryCompareRequested = false;
    bool bExposureReviewRequested = false;
    bool bValleyGlanceCaptured = false;
    int32 CliffToneStep = 0;
    int32 ToeGroundStep = 0;
    int32 ToeReliefStep = 0;
    int32 ValleyToneStep = 0;
    int32 FieldBoundaryStep = 0;
    int32 ValleyHazeStep = 0;
    int32 SlopeReliefStep = 0;
    int32 ValleyCanopyStep = 0;
    int32 PastureFinishStep = 0;
    int32 PastureCrownsStep = 0;
    float ValleyHazeDensity = 0.0f;
    int32 RoadDetailStep = 0;
    int32 RoadFinishStep = 0;
    int32 BankCoverStep = 0;
    int32 ApproachCanopyStep = 0;
    int32 CanopyInspectStep = 0;
    int32 CanopyBenchmarkStage = 0; // 1: screenshot completion, 2: warm-up, 3: sampling, 4: complete.
    TArray<double> CanopyFrameIntervalsMs;
    double CanopyWarmupStartedAt = 0, CanopySamplingStartedAt = 0, CanopyPreviousTickAt = 0;
    FVector CanopyCameraLocation = FVector::ZeroVector;
    FRotator CanopyCameraRotation = FRotator::ZeroRotator;
    float CanopyCameraFov = 0;
    double GameplayStartedAt = -1;
    double PreviousMeasuredFrameAt = -1;
    double StartedAt = 0;
    double Now = 0;
    double NextActionAt = 8;
    double HandSettleDeadline = 0;
    double CameraSettleDeadline = 0;
    double FinishedAt = 0;
    int32 Stage = 0;
    int32 ScenarioStep = 0;
    int32 CamalenoFootingStep = 0;
    int32 GearCaptureStep = 0;
    int32 VistaCaptureStep = 0;
    int32 InsectDefenseStep = 0;
    int32 NaturalGapCaptures = 0;
    bool bMidpointCaptured = false;
    bool bEarlyNeutralCaptured = false;
    bool bTraverseCaptured = false;
    bool bTraverseDetailCaptured = false;
    bool bPandilloDescentCaptured = false;
    bool bPandilloRightClipCheck = false;
    bool bPandilloRightClipHeld = false;
    bool bBridgeBankCamera = false;
    int32 PandilloRightClipStep = 0;
    double PandilloRightClipFreedAt = 0.0;
    int32 EarlierGateChecks = 0;
    bool bSorrosalCrosswindBraced = false;
    double WalkInputStartedAt = 0.0;
    int32 ValdeonWalkStart = INDEX_NONE;
    bool bValdeonWalkHeld = false;
    UPROPERTY(Transient) TObjectPtr<UPlayerInput> ReplayPlayerInput;
    int32 SocuevaWalkStart = INDEX_NONE;
    double PriorOverhangGrip = 0.0;
    bool bSocuevaWalkHeld = false;
    bool bPenarruscosLockVerified = false;
    bool bSettledClipWeightPassed = false;
    bool bHazardObserved = false;
    bool bRockfallCaptured = false;
    bool bFinished = false;
    bool bPassed = false;
    struct FLanyardSamples
    {
        int32 Attached = 0, Detached = 0, Held = 0, Loaded = 0, Releases = 0;
        double MaxEndpointError = 0, MaxCableError = 0, MaxHeldSlack = 0;
        double MaxRopeLengthError = 0, MaxRopeOverstretch = 0, MaxLoadedChord = 0;
        double MinAnchorGap = TNumericLimits<double>::Max(), MaxReleaseStep = 0;
        double MinSameCableSpacing = TNumericLimits<double>::Max();
        double MinTraverseDistance = TNumericLimits<double>::Max(), MaxTraverseDistance = 0;
        double MinLoadedSlack = TNumericLimits<double>::Max();
        double MaxSeatedRopeClipDepth = 0, MaxArrestedRopeClipDepth = 0;
        bool bFinite = true;
    } LanyardSamples;
    uint32 LanyardPoseVersion = 0;
    FVector SampledHookEyes[2] = {FVector::ZeroVector, FVector::ZeroVector};
    int32 SampledClipPhases[2] = {0,0};
    double LastLanyardSampleTime = 0;
    TArray<TSharedPtr<FJsonValue>> MovementChecks;
    TArray<TSharedPtr<FJsonValue>> InputBindingChecks;
    TSharedPtr<FJsonObject> TransitionCheck;
    bool bInputBindingCheckDone = false;
    TArray<TSharedPtr<FJsonValue>> RungViewportChecks;
    FVector MovementStarts[2], MovementGoals[2];
    int32 MovementStartRows[2] = {INDEX_NONE, INDEX_NONE};
    uint32 MovementPoseVersion = 0;
    FString MovementName;
    int32 MovementPhaseSamples[3] = {0,0,0};
    int32 MovementIntermediateSamples[2] = {0,0};
    int32 MovementLead = 0;
    int32 MovementStep = 0;
    int32 MovementMove = 0;
    double MovementPlantedError = 0;
    double MovementGripError = 0;
    double MovementFinalError = 0;
    double MovementCommandElapsed = 0;
    double MovementCommandInterval = 0;
    int32 MovementRapidCount = 0;
    bool bMovementInitialized = false;
    bool bMovementProbeActive = false;
    bool bMovementExpectedReach = false;
    bool bMovementHadSupport = true;
    bool bObservedSplitGrip = false;
    bool bMovementLeadCaptured = false;
    bool bMovementFollowerCaptured = false;
    bool bNeutralDownCaptured[2] = {false, false};
    bool bNeutralUpCaptured[2] = {false, false};
    bool bClosedGripCaptured[2] = {false, false};
    bool bLatePickupCaptured = false;
    bool bLateDetachCaptured = false;
    double MovementVisualStarted = 0;
    bool bMovementInspectionViewObserved = false;
    FRotator MovementInspectionView = FRotator::ZeroRotator;
    bool bClipProbeActive = false;
    int32 ClipProbeIndex = 0;
    UPROPERTY() TObjectPtr<UProceduralMeshComponent> ClipProbeMesh;
    FString ClipProbeName;
    uint32 ClipProbePoseVersion = 0;
    int32 ClipPhaseSamples[4] = {0,0,0,0};
    FTransform ClipProbeStartPose;
    FFerrataLanyard ClipProbeUncommandedLanyard;
    FFerrataLanyard ClipProbePreviousAdjacent;
    FVector ClipProbeStartBone, ClipProbeSupportBone;
    double ClipProbeStarted = 0;
    double ClipFirstFrameMotion = 0, ClipFirstFrameRotation = 0;
    double ClipFirstUnexpectedMotion = 0, ClipFirstUnexpectedRotation = 0, ClipFirstHandStep = 0;
    double ClipContactError = 0, ClipSupportError = 0, ClipMaxGateAngle = 0, ClipCarryTravel = 0;
    double ClipMaxGateSeparation = 0, ClipFinalGateSeparation = 0;
    int32 ClipGateGeometrySamples = 0;
    double ClipMaxThumbGap = 0, ClipMaxThumbPenetration = 0, ClipMaxThumbTipBend = 0;
    double ClipMaxCarryWireDepth = 0, ClipMaxOpenWireDepth = 0;
    int32 ClipOpenWireSamples = 0;
    TArray<FVector> ClipPreviousThumbLocal;
    double ClipPreviousThumbElapsed = 0, ClipMaxThumbLocalStep = 0, ClipMaxThumbLocalSpeed = 0;
    int32 ClipThumbContinuitySamples = 0;
    int32 ClipThumbSurfaceSamples = 0, ClipThumbPatchTriangles = 0;
    TArray<TSharedPtr<FJsonValue>> ClipThumbPoseDiagnostics;
    TArray<TSharedPtr<FJsonValue>> ClipGloveClearanceSamples;
    TSharedPtr<FJsonObject> ClipWorstThumbPose;
    int32 ClipFailureVisualStep = 0;
    FString ClipFailureMessage;
    bool bClipOtherAttached = true;
    bool bClipProbeStartedAttached = false;
    bool bDetailedClipClearance = false;
    bool bRecordTransferFrames = false;
    bool bClipProbesPassed = true;

    enum class ETransferReplayStep : uint8
    {
        Approach, QueueBurst, CheckBurst, DetachBoth, BeginAttach, Release, ObserveFall, Restart
    };
    struct FTransferGateSample
    {
        bool bCableInPlane = false;
        FVector CablePoint = FVector::ZeroVector;
        FVector CableAxis = FVector::ZeroVector;
        double SignedDistance = 0;
        double GateOpening = 0;
    };
    struct FPhysicalTransfer
    {
        int32 Side = INDEX_NONE, Span = INDEX_NONE, Phase = 0;
        bool bAttaching = false, bOpenedBeforeCommit = false, bCommitted = false;
        int32 OpenSamples = 0;
        double Started = 0;
        double CrossingClearance = -1, MaxThreadingDrift = 0;
        FVector ThreadingStation = FVector::ZeroVector;
        FTransferGateSample Last;
    };
    ETransferReplayStep TransferStep = ETransferReplayStep::Approach;
    FPhysicalTransfer PhysicalTransfer;
    TArray<TSharedPtr<FJsonValue>> PhysicalTransferChecks;
    int32 TransferCommittedSegments[2] = {INDEX_NONE, INDEX_NONE};
    int32 BurstCommits = 0;
    uint32 TransferPoseVersion = 0;
    bool bTrackTransfers = false, bRestartedTransferReplay = false, bReleasedProtected = false;
    bool bOpenGateVisible[2] = {false, false};

    void Input(const TCHAR* Name, void (AFerrataPawn::*Command)());
    FKey SendReplayInput(void (AFerrataPawn::*Command)());
    bool RequestClipTransfer(const TCHAR* Name, int32 Side);
    bool HasPendingClipTransfers() const;
    bool CheckHeldClip(int32 Side, const TCHAR* Action);
    void MoveAlongRoute(const TCHAR* Name, int32 RouteDelta = 1);
    void Record(const FString& Action);
    void Capture(const TCHAR* Name);
    bool CaptureBridgeBank(const TCHAR* Name, const FVector& Bank, const FVector& OppositeBank);
    bool CaptureCamalenoFooting();
    bool CaptureSceneryComparison(int32& Step, const TCHAR* Original, const TCHAR* Missing,
                                  TFunctionRef<bool(bool)> SetCandidate, bool bForce = false);
    void DriveClimb();
    void DriveClipWeight();
    void DriveCampaign();
    void DrivePandilloRightClip();
    void DriveSorrosal();
    void DriveValdeon();
    void DriveValdeonFalls();
    void DriveSocueva();
    void DrivePenarruscos();
    void DriveWetReach();
    bool CheckFittedStance(const TCHAR* Name);
    bool RestBeforePenarruscosOverhang();
    bool CheckValdeonBridge(int32 Bridge);
    bool SetValdeonCrestReviewCamera();
    bool SaveCampaignCheckpoint(int32 NextCourse) const;
    bool LoadCampaignCheckpoint();
    void Navigate();
    void RestorePlayerView();
    bool ReadHandBones(FVector (&Bones)[2]);
    void BeginMovementProbe(const TCHAR* Name, void (AFerrataPawn::*Command)());
    void SampleMovement();
    bool CompleteMovementProbe(bool bInterrupted = false);
    bool CheckSettledHands(const TCHAR* Name);
    void BeginClipProbe(const TCHAR* Name, int32 Index = 0);
    void SampleClipProbe(float DeltaSeconds);
    void SampleGloveClearance(int32 Phase, const FVector& Knuckle);
    bool CompleteClipProbe();
    bool CheckNeutralRungVisibility(const TCHAR* Name);
    bool WaitForPoseToSettle(bool bSettled, double& Deadline);
    double WorldGripError(int32 Hand, int32 Point, const FVector& Knuckle) const;
    bool CheckInsectVisual(bool bActive);
    void CaptureRockfallFlight();
    bool CheckRockfallFinished();
    bool CaptureMovementVisual(const TCHAR* Prefix, bool& bLeadCaptured, bool& bFollowerCaptured);
    void DriveMovement();
    void DriveTransferReplay();
    void SamplePhysicalTransfer();
    void CaptureTransferGate(int32 Side, const FVector& AperturePoint);
    bool RunInputBindingChecks();
    bool CheckTransitionGeometry();
    void SampleLanyards();
    void Finish(bool bSuccess, const FString& Message);
    bool RecordAmbienceAtCheckpoint();
    void WriteResultAndExit();
};
