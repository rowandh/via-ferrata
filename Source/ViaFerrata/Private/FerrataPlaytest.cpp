#include "FerrataPlaytest.h"

#include "FerrataPawn.h"
#include "FerrataCarabiner.h"
#include "FerrataClimberArms.h"
#include "FerrataEnvironment.h"
#include "FerrataHarness.h"
#include "FerrataPandilloLayout.h"
#include "FerrataPenarruscosLayout.h"
#include "FerrataCoordinates.h"
#include "FerrataProgress.h"
#include "FerrataScannedCliff.h"
#include "FerrataSocuevaLayout.h"
#include "FerrataSocuevaChapel.h"
#include "FerrataSorrosalLayout.h"
#include "FerrataValdeonLayout.h"
#include "Algo/AnyOf.h"
#include "AudioMixerBlueprintLibrary.h"
#include "Components/AudioComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/SpotLightComponent.h"
#include "Camera/CameraComponent.h"
#include "Camera/CameraActor.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/StaticMesh.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerInput.h"
#include "Components/InputComponent.h"
#include "InputKeyEventArgs.h"
#include "Sound/SoundBase.h"
#include "ProceduralMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Distance/DistSegment3Triangle3.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UnrealClient.h"

namespace
{
constexpr int32 ProtectedReleaseRow = vf::ClimbSimulation::AnchorPoints[1]-1;
constexpr int32 EarlyVisibilityRow = ProtectedReleaseRow;
constexpr double CanopyWarmupSeconds = 2.0;
constexpr double CanopySamplingSeconds = 8.0;

bool SetSceneryMaterialStrength(const UPrimitiveComponent* Surface, const FName Parameter, bool bCandidate)
{
    auto* Material = Surface ? Cast<UMaterialInstanceDynamic>(Surface->GetMaterial(0)) : nullptr;
    float Strength;
    if (!Material || !Material->GetScalarParameterValue(FMaterialParameterInfo(Parameter), Strength)) return false;
    Material->SetScalarParameterValue(Parameter, bCandidate ? 1.0f : 0.0f);
    return true;
}

bool ReadTubeCenters(UProceduralMeshComponent& Mesh, int32 Section, TArrayView<FVector> Centers)
{
    const FProcMeshSection* Tube = Mesh.GetProcMeshSection(Section);
    constexpr int32 RingSize = 10;
    if (!Tube || Tube->ProcVertexBuffer.Num() != Centers.Num() * RingSize) return false;
    for (int32 Ring = 0; Ring < Centers.Num(); ++Ring)
    {
        FVector Center = FVector::ZeroVector;
        for (int32 Vertex = 0; Vertex < RingSize; ++Vertex)
            Center += FVector(Tube->ProcVertexBuffer[Ring * RingSize + Vertex].Position);
        Centers[Ring] = Mesh.GetComponentTransform().TransformPosition(Center / RingSize);
    }
    return true;
}

struct FClearanceTube
{
    FVector Start;
    FVector End;
    double Radius;
};

void AppendClearanceTube(TArray<FClearanceTube>& Tubes, TArrayView<const FVector> Centers, double Radius)
{
    for (int32 Index = 1; Index < Centers.Num(); ++Index)
        Tubes.Add({Centers[Index-1], Centers[Index], Radius});
}

TArray<TSharedPtr<FJsonValue>> NearbyClipSpaceTubes(const TArray<FClearanceTube>& Tubes, const FTransform& Clip,
                                                    const FVector* HandTarget = nullptr, bool bFullChain = false)
{
    TArray<TSharedPtr<FJsonValue>> Result;
    for (const FClearanceTube& Tube : Tubes)
    {
        const bool bNearClip = FMath::PointDistToSegmentSquared(Clip.GetLocation(), Tube.Start, Tube.End) <= FMath::Square(18.0);
        // The reach starts beyond the clip neighborhood. Include the runtime hand-target search in pose exports.
        const bool bNearHand = HandTarget
            && FMath::PointDistToSegmentSquared(*HandTarget, Tube.Start, Tube.End) <= FMath::Square(24.0);
        if (!bFullChain && !bNearClip && !bNearHand) continue;
        const FVector A = Clip.InverseTransformPosition(Tube.Start);
        const FVector B = Clip.InverseTransformPosition(Tube.End);
        TArray<TSharedPtr<FJsonValue>> Segment;
        for (double Value : {A.X, A.Y, A.Z, B.X, B.Y, B.Z, Tube.Radius})
            Segment.Add(MakeShared<FJsonValueNumber>(Value));
        Result.Add(MakeShared<FJsonValueArray>(MoveTemp(Segment)));
    }
    return Result;
}

double GlovePenetration(const TArray<FVector>& Triangles, const FBox& GloveBounds, const TArray<FClearanceTube>& Tubes,
                        FVector* DeepestPoint = nullptr, int32* TrianglesOverTwoMillimeters = nullptr)
{
    using namespace UE::Geometry;
    double Depth = 0.0;
    TBitArray<> DeepContacts(false, TrianglesOverTwoMillimeters ? Triangles.Num() / 3 : 0);
    for (const FClearanceTube& Tube : Tubes)
    {
        const FBox Bounds(Tube.Start.ComponentMin(Tube.End) - FVector(Tube.Radius),
                          Tube.Start.ComponentMax(Tube.End) + FVector(Tube.Radius));
        if (!Bounds.Intersect(GloveBounds)) continue;
        const FSegment3d Segment(Tube.Start, Tube.End);
        for (int32 Index = 0; Index < Triangles.Num(); Index += 3)
        {
            const FVector& A = Triangles[Index];
            const FVector& B = Triangles[Index+1];
            const FVector& C = Triangles[Index+2];
            const FBox TriangleBounds(A.ComponentMin(B).ComponentMin(C), A.ComponentMax(B).ComponentMax(C));
            if (!Bounds.Intersect(TriangleBounds)
                || FVector::CrossProduct(B - A, C - A).SizeSquared() <= UE_DOUBLE_SMALL_NUMBER) continue;

            const FTriangle3d Triangle(A, B, C);
            FVector Closest;
            double DistanceSquared;
            if (Segment.Extent <= UE_DOUBLE_SMALL_NUMBER)
            {
                FDistPoint3Triangle3d Query(Tube.Start, Triangle);
                DistanceSquared = Query.GetSquared();
                Closest = Query.ClosestTrianglePoint;
            }
            else
            {
                FDistSegment3Triangle3d Query(Segment, Triangle);
                DistanceSquared = Query.GetSquared();
                Closest = Query.TriangleClosest;
            }
            const double Candidate = Tube.Radius - FMath::Sqrt(FMath::Max(0.0, DistanceSquared));
            if (TrianglesOverTwoMillimeters && Candidate > 0.2) DeepContacts[Index / 3] = true;
            if (Candidate <= Depth) continue;
            Depth = Candidate;
            if (DeepestPoint) *DeepestPoint = Closest;
        }
    }
    if (TrianglesOverTwoMillimeters) *TrianglesOverTwoMillimeters = DeepContacts.CountSetBits();
    return Depth;
}

double LanyardClipPenetration(TArrayView<const FVector> Centers, const FTransform& Clip)
{
    const FFerrataClipPassagePose Closed{Clip, 0.0, false, true};
    double Depth = 0.0, DistanceFromEye = 0.0;
    for (int32 Index = Centers.Num()-1; Index > 0; --Index)
    {
        const double Length = FVector::Dist(Centers[Index], Centers[Index-1]);
        if (DistanceFromEye + Length > FFerrataLanyard::EyeSeamCm)
        {
            const double Skip = FMath::Max(FFerrataLanyard::EyeSeamCm - DistanceFromEye, 0.0) / Length;
            const FVector Start = FMath::Lerp(Centers[Index], Centers[Index-1], Skip);
            const double Gap = FerrataCarabiner::MeasureWireGap(Closed, Start, Centers[Index-1], FFerrataLanyard::RopeRadiusCm);
            Depth = FMath::Max(Depth, -Gap);
        }
        DistanceFromEye += Length;
    }
    return Depth;
}

bool MeshBlocksSight(UProceduralMeshComponent* Mesh, const FVector& Eye, const FVector& Target)
{
    if (!Mesh || !Mesh->IsVisible()) return false;
    const FTransform ToWorld = Mesh->GetComponentTransform();
    const FVector From = ToWorld.InverseTransformPosition(Eye);
    const FVector To = ToWorld.InverseTransformPosition(Target);
    for (int32 Index = 0; Index < Mesh->GetNumSections(); ++Index)
    {
        const FProcMeshSection* Section = Mesh->GetProcMeshSection(Index);
        if (!Section || !Section->bSectionVisible) continue;
        const auto& V = Section->ProcVertexBuffer;
        const auto& T = Section->ProcIndexBuffer;
        for (int32 I = 0; I < T.Num(); I += 3)
        {
            FVector Point, Normal;
            if (FMath::SegmentTriangleIntersection(From, To, V[T[I]].Position, V[T[I+1]].Position, V[T[I+2]].Position, Point, Normal))
                return true;
        }
    }
    return false;
}

TSharedRef<FJsonObject> IntervalStatistics(const TArray<double>& Intervals)
{
    TSharedRef<FJsonObject> Statistics = MakeShared<FJsonObject>();
    Statistics->SetNumberField(TEXT("frameCount"),Intervals.Num());
    TArray<TSharedPtr<FJsonValue>> Raw;
    double TotalMs = 0;
    for (const double Interval : Intervals)
    {
        TotalMs += Interval;
        Raw.Add(MakeShared<FJsonValueNumber>(Interval));
    }
    Statistics->SetArrayField(TEXT("frameIntervalsMs"),Raw);
    Statistics->SetNumberField(TEXT("measuredSeconds"),TotalMs/1000.0);
    if (!Intervals.IsEmpty())
    {
        TArray<double> Sorted = Intervals;
        Sorted.Sort();
        const auto Percentile = [&Sorted](double Fraction) {
            const double Position = Fraction*(Sorted.Num()-1);
            const int32 Lower = FMath::FloorToInt(Position), Upper = FMath::Min(Lower+1,Sorted.Num()-1);
            return FMath::Lerp(Sorted[Lower],Sorted[Upper],Position-Lower);
        };
        Statistics->SetNumberField(TEXT("medianFrameMs"),Percentile(0.5));
        Statistics->SetNumberField(TEXT("p95FrameMs"),Percentile(0.95));
        Statistics->SetNumberField(TEXT("maxFrameMs"),Sorted.Last());
        Statistics->SetNumberField(TEXT("averageFps"),TotalMs > 0 ? 1000.0*Intervals.Num()/TotalMs : 0);
    }
    else
        for (const TCHAR* Field : {TEXT("medianFrameMs"),TEXT("p95FrameMs"),TEXT("maxFrameMs"),TEXT("averageFps")})
            Statistics->SetField(Field,MakeShared<FJsonValueNull>());
    return Statistics;
}

double TriangleSurfaceDistance(const FVector* A, const FVector* B)
{
    double Distance = TNumericLimits<double>::Max();
    for (int32 I = 0; I < 3; ++I)
    {
        FVector Hit, Normal;
        if (FMath::SegmentTriangleIntersection(A[I],A[(I+1)%3],B[0],B[1],B[2],Hit,Normal)
            || FMath::SegmentTriangleIntersection(B[I],B[(I+1)%3],A[0],A[1],A[2],Hit,Normal)) return 0;
        Distance = FMath::Min(Distance,FVector::Distance(A[I],FMath::ClosestPointOnTriangleToPoint(A[I],B[0],B[1],B[2])));
        Distance = FMath::Min(Distance,FVector::Distance(B[I],FMath::ClosestPointOnTriangleToPoint(B[I],A[0],A[1],A[2])));
        for (int32 J = 0; J < 3; ++J)
        {
            FVector OnA, OnB;
            FMath::SegmentDistToSegmentSafe(A[I],A[(I+1)%3],B[J],B[(J+1)%3],OnA,OnB);
            Distance = FMath::Min(Distance,FVector::Distance(OnA,OnB));
        }
    }
    return Distance;
}

// Probe the rendered solid independently of the transfer solver's chosen path.
double CableClearanceAtGate(UProceduralMeshComponent& Mesh, const FVector& Center, const FVector& Axis, double WireRadiusCm)
{
    const FVector CableStart = Center - Axis * 6, CableEnd = Center + Axis * 6;
    double Distance = TNumericLimits<double>::Max();
    for (int32 Section = 0; Section < Mesh.GetNumSections(); ++Section)
    {
        const FProcMeshSection* Part = Mesh.GetProcMeshSection(Section);
        if (!Part || !Part->bSectionVisible) continue;
        for (int32 I = 0; I+2 < Part->ProcIndexBuffer.Num(); I += 3)
        {
            FVector V[3];
            for (int32 J = 0; J < 3; ++J)
                V[J] = FVector(Part->ProcVertexBuffer[Part->ProcIndexBuffer[I+J]].Position);
            FVector Hit, Normal;
            if (FMath::SegmentTriangleIntersection(CableStart,CableEnd,V[0],V[1],V[2],Hit,Normal))
                return -WireRadiusCm;
            for (int32 J = 0; J < 3; ++J)
            {
                FVector OnCable, OnMetal;
                FMath::SegmentDistToSegmentSafe(CableStart,CableEnd,V[J],V[(J+1)%3],OnCable,OnMetal);
                Distance = FMath::Min(Distance,FVector::Distance(OnCable,OnMetal));
            }
            const FVector NearStart = FMath::ClosestPointOnTriangleToPoint(CableStart,V[0],V[1],V[2]);
            const FVector NearEnd = FMath::ClosestPointOnTriangleToPoint(CableEnd,V[0],V[1],V[2]);
            Distance = FMath::Min3(Distance,FVector::Distance(CableStart,NearStart),FVector::Distance(CableEnd,NearEnd));
        }
    }
    return Distance - WireRadiusCm;
}

const TCHAR* PhaseName(vf::ClimbPhase Phase)
{
    switch (Phase)
    {
        case vf::ClimbPhase::Climbing: return TEXT("climbing");
        case vf::ClimbPhase::Falling: return TEXT("falling");
        case vf::ClimbPhase::Arrested: return TEXT("arrested");
        case vf::ClimbPhase::Dead: return TEXT("dead");
        case vf::ClimbPhase::Complete: return TEXT("complete");
    }
    return TEXT("unknown");
}
}

AFerrataPlaytest::AFerrataPlaytest()
{
    PrimaryActorTick.bCanEverTick = true;
    PrimaryActorTick.TickGroup = TG_PostUpdateWork;
}

void AFerrataPlaytest::BeginPlay()
{
    Super::BeginPlay();
    StartedAt = FPlatformTime::Seconds();
    if (!FParse::Value(FCommandLine::Get(), TEXT("VFAutoPlay="), Scenario))
    {
        Destroy();
        return;
    }
    Scenario = Scenario.ToLower();
    if (UGameViewportClient* Viewport = GetWorld()->GetGameViewport()) Viewport->SetIgnoreInput(true);
    bWholeCampaign = Scenario == TEXT("campaign");
    bRecordAmbience = (Scenario == TEXT("ascent") || Scenario == TEXT("sorrosal-section"))
        && FParse::Param(FCommandLine::Get(), TEXT("VFRecordAmbience"));
    bPastureCompareRequested = Scenario == TEXT("ascent") && FParse::Param(FCommandLine::Get(), TEXT("VFPastureCompare"));
    bRidgeBenchmarkRequested = bPastureCompareRequested
        || (Scenario == TEXT("ascent") && FParse::Param(FCommandLine::Get(), TEXT("VFRidgeBenchmark")));
    bCanopyBenchmarkRequested = bRidgeBenchmarkRequested
        || (Scenario == TEXT("ascent") && FParse::Param(FCommandLine::Get(), TEXT("VFCanopyBenchmark")));
    bCanopyInspectRequested = Scenario == TEXT("ascent") && FParse::Param(FCommandLine::Get(),TEXT("VFCanopyInspect"));
    bSceneryCompareRequested = Scenario == TEXT("ascent") && FParse::Param(FCommandLine::Get(), TEXT("VFSceneryCompare"));
    bExposureReviewRequested = Scenario == TEXT("ascent") && FParse::Param(FCommandLine::Get(), TEXT("VFExposureReview"));
    bDetailedClipClearance = Scenario == TEXT("movement") && FParse::Param(FCommandLine::Get(), TEXT("VFClipClearanceDetail"));
    bRecordTransferFrames = Scenario == TEXT("transfer") && FParse::Param(FCommandLine::Get(), TEXT("VFTransferFrames"));
    bPandilloRightClipCheck = Scenario == TEXT("pandillo") && FParse::Param(FCommandLine::Get(), TEXT("VFPandilloRightClip"));
    const bool bKnown = bWholeCampaign || Scenario == TEXT("ascent") || Scenario == TEXT("protected")
        || Scenario == TEXT("fatal") || Scenario == TEXT("misstep")
        || Scenario == TEXT("loose") || Scenario == TEXT("wind") || Scenario == TEXT("rockfall") || Scenario == TEXT("insects")
        || Scenario == TEXT("movement") || Scenario == TEXT("wet") || Scenario == TEXT("hardware") || Scenario == TEXT("clip-weight")
        || Scenario == TEXT("transfer") || Scenario == TEXT("quit") || Scenario == TEXT("tremor") || Scenario == TEXT("pandillo")
        || Scenario == TEXT("sorrosal") || Scenario == TEXT("sorrosal-section") || Scenario == TEXT("valdeon")
        || Scenario == TEXT("valdeon-preview") || Scenario == TEXT("valdeon-falls") || Scenario == TEXT("valdeon-section")
        || Scenario == TEXT("socueva-unlock") || Scenario == TEXT("socueva-preview") || Scenario == TEXT("socueva-wet")
        || Scenario == TEXT("socueva-section") || Scenario == TEXT("penarruscos-unlock")
        || Scenario == TEXT("penarruscos-preview") || Scenario == TEXT("penarruscos-section") || Scenario == TEXT("penarruscos-wet");
    // Only the fixed allowlist above can become a directory name.
    OutputDirectory = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Playtests"), bKnown ? Scenario : TEXT("invalid")));
    IFileManager::Get().MakeDirectory(*OutputDirectory, true);
    IFileManager::Get().Delete(*FPaths::Combine(OutputDirectory, TEXT("result.json")));
    if (!bKnown) Finish(false, TEXT("Unknown script. Use Scripts/project.py playtest --help for available scenarios."));
}

void AFerrataPlaytest::Record(const FString& Action)
{
    TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
    Entry->SetNumberField(TEXT("seconds"), Now);
    Entry->SetStringField(TEXT("action"), Action);
    if (Pawn)
    {
        const auto& State = Pawn->Simulation().State();
        Entry->SetNumberField(TEXT("courseIndex"), Pawn->GetActiveCourse());
        Entry->SetStringField(TEXT("phase"), PhaseName(State.phase));
        Entry->SetNumberField(TEXT("row"), State.row);
        Entry->SetNumberField(TEXT("lean"), State.lean);
        Entry->SetNumberField(TEXT("attemptCondition"), static_cast<int32>(State.condition));
        Entry->SetNumberField(TEXT("leftClipSegment"), State.clips[0]);
        Entry->SetNumberField(TEXT("rightClipSegment"), State.clips[1]);
        Entry->SetNumberField(TEXT("stamina"), State.stamina);
        Entry->SetNumberField(TEXT("falls"), State.falls);
        Entry->SetNumberField(TEXT("fallDistanceCm"), State.fallDistance);
        Entry->SetNumberField(TEXT("hazardSeconds"), State.hazardSeconds);
        Entry->SetStringField(TEXT("message"), UTF8_TO_TCHAR(State.message.c_str()));
    }
    Actions.Add(MakeShared<FJsonValueObject>(Entry));
    UE_LOG(LogTemp, Display, TEXT("VF PLAYTEST [%s] %.2fs: %s"), *Scenario, Now, *Action);
}

void AFerrataPlaytest::RestorePlayerView()
{
    if (!IsValid(VisualReviewCamera)) return;
    if (IsValid(Pawn))
    {
        if (bBridgeBankCamera) Pawn->SetActorHiddenInGame(false);
        if (APlayerController* Controller = Cast<APlayerController>(Pawn->GetController()))
            Controller->SetViewTarget(Pawn);
    }
    VisualReviewCamera->Destroy();
    VisualReviewCamera = nullptr;
}

void AFerrataPlaytest::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
    RestorePlayerView();
    Super::EndPlay(EndPlayReason);
}

void AFerrataPlaytest::Input(const TCHAR* Name, void (AFerrataPawn::*Command)())
{
    const bool bHeldInput = Command == &AFerrataPawn::BeginForwardInput || Command == &AFerrataPawn::EndForwardInput;
    if (bWholeCampaign || bHeldInput || Pawn->GetActiveCourse() >= FerrataCourses::Socueva || Scenario == TEXT("clip-weight"))
    {
        const FKey Key = SendReplayInput(Command);
        if (!Key.IsValid()) { Finish(false, TEXT("Could not send a configured player input.")); return; }
        Record(Name);
        Actions.Last()->AsObject()->SetStringField(TEXT("key"), Key.GetFName().ToString());
    }
    else
    {
        (Pawn.Get()->*Command)();
        Record(Name);
    }
    NextActionAt = Now + 0.65;
}

FKey AFerrataPlaytest::SendReplayInput(void (AFerrataPawn::*Command)())
{
    APlayerController* Controller = Cast<APlayerController>(Pawn->GetController());
    if (!Controller || !Controller->PlayerInput || !Pawn->InputComponent) return {};
    if (!ReplayPlayerInput)
        ReplayPlayerInput = NewObject<UPlayerInput>(Controller, Controller->PlayerInput->GetClass(), NAME_None, RF_Transient);

    struct FButton
    {
        void (AFerrataPawn::*Action)();
        FKey Keyboard, Gamepad;
    };
    static const FButton Buttons[] = {
        {&AFerrataPawn::Confirm, EKeys::Enter, EKeys::Gamepad_Special_Right},
        {&AFerrataPawn::Back, EKeys::Escape, EKeys::Gamepad_Special_Left},
        {&AFerrataPawn::QuitFromMenu, EKeys::F10, EKeys::Gamepad_FaceButton_Right},
        {&AFerrataPawn::MoveUp, EKeys::W, EKeys::Gamepad_DPad_Up},
        {&AFerrataPawn::MoveDown, EKeys::S, EKeys::Gamepad_DPad_Down},
        {&AFerrataPawn::MoveLeft, EKeys::A, EKeys::Gamepad_DPad_Left},
        {&AFerrataPawn::MoveRight, EKeys::D, EKeys::Gamepad_DPad_Right},
        {&AFerrataPawn::BeginForwardInput, EKeys::W, EKeys::Gamepad_DPad_Up},
        {&AFerrataPawn::EndForwardInput, EKeys::W, EKeys::Gamepad_DPad_Up},
        {&AFerrataPawn::ViewVista, EKeys::V, EKeys::Gamepad_RightThumbstick},
        {&AFerrataPawn::InspectGear, EKeys::F, EKeys::Gamepad_FaceButton_Top},
        {&AFerrataPawn::ToggleLeftClip, EKeys::Q, EKeys::Gamepad_LeftShoulder},
        {&AFerrataPawn::ToggleRightClip, EKeys::E, EKeys::Gamepad_RightShoulder},
        {&AFerrataPawn::Brace, EKeys::SpaceBar, EKeys::Gamepad_FaceButton_Bottom},
        {&AFerrataPawn::Recover, EKeys::R, EKeys::Gamepad_FaceButton_Left},
    };
    const TArray<UInputComponent*> Stack = {Pawn->InputComponent};
    for (const FButton& Button : Buttons)
    {
        if (Button.Action != Command) continue;
        const bool bGamepad = Scenario == TEXT("socueva-wet") || Scenario == TEXT("penarruscos-wet")
            || (Scenario == TEXT("quit") && FParse::Param(FCommandLine::Get(), TEXT("VFReplayGamepad")));
        const FKey& Key = bGamepad ? Button.Gamepad : Button.Keyboard;
        const auto Send = [&](EInputEvent Event) {
            const auto Device = FInputDeviceId::CreateFromInternalId(0);
            ReplayPlayerInput->Tick(1.0f / 60.0f);
            ReplayPlayerInput->InputKey(FInputKeyEventArgs(nullptr, Device, Key, Event, FPlatformTime::Cycles64()));
            ReplayPlayerInput->ProcessInputStack(Stack, 1.0f / 60.0f, false);
        };
        if (Command != &AFerrataPawn::EndForwardInput) Send(IE_Pressed);
        if (Command != &AFerrataPawn::BeginForwardInput) Send(IE_Released);
        return Key;
    }
    return {};
}

bool AFerrataPlaytest::RequestClipTransfer(const TCHAR* Name, int32 Side)
{
    const auto Previous = Pawn->Simulation().State().clips;
    Input(Name, Side == 0 ? &AFerrataPawn::ToggleLeftClip : &AFerrataPawn::ToggleRightClip);
    if (Pawn->Simulation().State().clips != Previous || !Pawn->IsClipTransferPending(Side))
    {
        Finish(false, TEXT("A clip command must queue a transfer and keep both attachments unchanged at keypress."));
        return false;
    }
    return true;
}

bool AFerrataPlaytest::HasPendingClipTransfers() const
{
    return Pawn->IsClipTransferPending(0) || Pawn->IsClipTransferPending(1);
}

bool AFerrataPlaytest::CheckHeldClip(int32 Side, const TCHAR* Action)
{
    FVector Bones[2];
    if (!ReadHandBones(Bones)) return false;
    const FTransform Clip = Pawn->GetClipWorldPose(Side);
    const FVector Pin = Pawn->GetHarnessPin(Side);
    const FVector Eye = Clip.TransformPosition(FFerrataLanyard::HookEye());
    const FVector Grip = Clip.TransformPosition(FerrataCarabiner::SpinePoint()
        + UFerrataClimberArms::ClipGripKnuckleOffset(Side, Pawn->ClipWireGrip[Side]));
    const double KnuckleError = FVector::Distance(Bones[Side], Grip);
    const double Slack = Pawn->Lanyards[Side].GetRopeLength() - FVector::Distance(Pin, Eye);
    const bool bHeld = Pawn->IsClipInHand(Side) && Pawn->GetHandSupportRow(Side) == INDEX_NONE
        && KnuckleError <= 1.0 && Pawn->Simulation().State().clips[Side] < 0;
    Record(Action);
    const auto Entry = Actions.Last()->AsObject();
    Entry->SetNumberField(TEXT("heldClipKnuckleErrorCm"), KnuckleError);
    Entry->SetNumberField(TEXT("heldLanyardSlackCm"), Slack);
    Entry->SetBoolField(TEXT("passed"), bHeld);
    return bHeld;
}

void AFerrataPlaytest::MoveAlongRoute(const TCHAR* Name,int32 RouteDelta)
{
    const vf::MoveDirection Direction=Pawn->Simulation().NextDirection(RouteDelta);
    if (Pawn->IsWalkingSection() && (Direction.vertical != 0 || Direction.lateral != 0))
        Input(RouteDelta > 0 ? TEXT("walk_forward") : TEXT("walk_back"), RouteDelta > 0 ? &AFerrataPawn::MoveUp : &AFerrataPawn::MoveDown);
    else if (Direction.vertical>0) Input(Name,&AFerrataPawn::MoveUp);
    else if (Direction.vertical<0) Input(Name,&AFerrataPawn::MoveDown);
    else if (Direction.lateral>0) Input(Name,&AFerrataPawn::MoveRight);
    else if (Direction.lateral<0) Input(Name,&AFerrataPawn::MoveLeft);
    else Finish(false,TEXT("No authored move in the requested course direction."));
    if (Pawn->GetActiveCourse() >= FerrataCourses::Valdeon) NextActionAt = Now + 0.35;
}

void AFerrataPlaytest::Capture(const TCHAR* Name)
{
    const FString Shot(Name);
    const FString File = FPaths::Combine(OutputDirectory, Shot + TEXT(".png"));
    IFileManager::Get().Delete(*File);
    Screenshots.Add(File);
    FScreenshotRequest::RequestScreenshot(File, true, false);
    Record(FString(TEXT("screenshot_requested: ")) + Shot);
    const bool bRidgeShot = Shot == TEXT("04_ridge_fixed_view");
    if (Pawn && Pawn->Environment && (bRidgeShot || Shot == TEXT("04_wet_valley_panorama")))
    {
        if (const auto* Atmosphere = Pawn->Environment->FindComponentByClass<USkyAtmosphereComponent>())
            Actions.Last()->AsObject()->SetNumberField(TEXT("aerialPerspectiveScale"), Atmosphere->AerialPespectiveViewDistanceScale);
    }
    if (Pawn && Pawn->ScannedCliff && (Shot == TEXT("04_left_traverse_rock_grips") || Shot == TEXT("04_wet_rock_warning")))
    {
        const auto* Rock = FindObjectFast<UStaticMeshComponent>(Pawn->ScannedCliff, TEXT("ScannedLimestone"));
        if (const auto* Material = Rock ? Rock->GetMaterial(0) : nullptr)
        {
            const auto Entry = Actions.Last()->AsObject();
            float Value;
            if (Material->GetScalarParameterValue(FMaterialParameterInfo(TEXT("CliffReliefStrength")), Value))
                Entry->SetNumberField(TEXT("cliffReliefStrength"), Value);
            if (Material->GetScalarParameterValue(FMaterialParameterInfo(TEXT("Wetness")), Value))
                Entry->SetNumberField(TEXT("wallWetness"), Value);
        }
    }
    const bool bFixedVista = bRidgeBenchmarkRequested && VisualReviewCamera
        && (bRidgeShot || (bPastureCompareRequested && Shot.StartsWith(TEXT("04_pasture_"))));
    const bool bSceneryComparison = bSceneryCompareRequested
        && (Shot.StartsWith(TEXT("04_gear_")) || Shot.StartsWith(TEXT("04_valley_")));
    if (Pawn && (bFixedVista || bSceneryComparison))
    {
        const UCameraComponent* Camera = bFixedVista ? VisualReviewCamera->GetCameraComponent() : Pawn->Camera.Get();
        const FVector Eye = Camera->GetComponentLocation();
        const FRotator Aim = Camera->GetComponentRotation();
        const TSharedPtr<FJsonObject> Entry = Actions.Last()->AsObject();
        Entry->SetNumberField(TEXT("cameraXcm"), Eye.X);
        Entry->SetNumberField(TEXT("cameraYcm"), Eye.Y);
        Entry->SetNumberField(TEXT("cameraZcm"), Eye.Z);
        Entry->SetNumberField(TEXT("yawDegrees"), Aim.Yaw);
        Entry->SetNumberField(TEXT("pitchDegrees"), Aim.Pitch);
        Entry->SetNumberField(TEXT("rollDegrees"), Aim.Roll);
        Entry->SetNumberField(TEXT("fieldOfViewDegrees"), Camera->FieldOfView);
        Entry->SetBoolField(TEXT("playerVistaActive"), Pawn->bViewVista);
        if (Shot.StartsWith(TEXT("04_valley_")) && Pawn->Environment)
        {
            if (const auto* Fog = Pawn->Environment->FindComponentByClass<UExponentialHeightFogComponent>())
                Entry->SetNumberField(TEXT("secondaryFogDensity"), Fog->SecondFogData.FogDensity);
            if (const auto* Canopy = FindObjectFast<UInstancedStaticMeshComponent>(Pawn->Environment, TEXT("CamalenoValleyCanopy")))
                Entry->SetNumberField(TEXT("visibleValleyCanopyInstances"), Canopy->IsVisible() ? Canopy->GetInstanceCount() : 0);
            const auto* Terrain = FindObjectFast<UProceduralMeshComponent>(Pawn->Environment, TEXT("RealCamalenoGeography"));
            float SlopeRelief;
            if (Terrain && Terrain->GetMaterial(0)
                && Terrain->GetMaterial(0)->GetScalarParameterValue(FMaterialParameterInfo(TEXT("CamalenoSlopeRelief")), SlopeRelief))
                Entry->SetNumberField(TEXT("slopeReliefStrength"), SlopeRelief);
        }
        if (bFixedVista && Pawn->Environment)
        {
            auto* Terrain = FindObjectFast<UProceduralMeshComponent>(Pawn->Environment, TEXT("RealCamalenoGeography"));
            if (bPastureCompareRequested)
            {
                float PastureFinish;
                if (Terrain && Terrain->GetMaterial(0)
                    && Terrain->GetMaterial(0)->GetScalarParameterValue(FMaterialParameterInfo(TEXT("CamalenoPastureFinish")), PastureFinish))
                    Entry->SetNumberField(TEXT("pastureFinishStrength"), PastureFinish);
                if (const auto* Crowns = FindObjectFast<UInstancedStaticMeshComponent>(Pawn->Environment, TEXT("CamalenoPastureDressing")))
                    Entry->SetNumberField(TEXT("visiblePastureCrowns"), Crowns->IsVisible() ? Crowns->GetInstanceCount() : 0);
            }
            if (bRidgeShot && Terrain)
            {
                const FProcMeshSection* Detail = Terrain->GetProcMeshSection(1);
                Entry->SetNumberField(TEXT("ridgeTriangles"), Detail ? Detail->ProcIndexBuffer.Num() / 3 : 0);
                TArray<TSharedPtr<FJsonValue>> Samples;
                const FCollisionQueryParams Query(SCENE_QUERY_STAT(FerrataRidgeReview), true);
                for (const FVector2D Point : {FVector2D(-1500, -2500), FVector2D(-5200, -4400),
                        FVector2D(-9000, -14000), FVector2D(-80000, -420000), FVector2D(-20000, -490000)})
                {
                    FHitResult Hit;
                    if (Terrain->LineTraceComponent(Hit, FVector(Point.X, Point.Y, 300000), FVector(Point.X, Point.Y, -100000), Query))
                        Samples.Add(MakeShared<FJsonValueNumber>(Hit.ImpactPoint.Z));
                    else Samples.Add(MakeShared<FJsonValueNull>());
                }
                Entry->SetArrayField(TEXT("terrainProbeHeightsCm"), Samples);
            }
        }
    }
    NextActionAt = Now + 1.1;
}

bool AFerrataPlaytest::CaptureBridgeBank(const TCHAR* Name, const FVector& Bank, const FVector& OppositeBank)
{
    if (!FParse::Param(FCommandLine::Get(), TEXT("VFBridgeFittings"))) return false;
    if (Screenshots.Contains(FPaths::Combine(OutputDirectory, FString(Name) + TEXT(".png"))))
    {
        if (bBridgeBankCamera) RestorePlayerView();
        bBridgeBankCamera = false;
        return false;
    }
    if (bBridgeBankCamera)
    {
        Capture(Name);
        return true;
    }
    auto* Controller = Cast<APlayerController>(Pawn->GetController());
    if (!Controller) return false;
    const FVector Along = (OppositeBank - Bank).GetSafeNormal2D();
    const FVector Across = FVector::CrossProduct(FVector::UpVector, Along);
    const FVector Eye = Bank + Along * 245.0 + Across * 100.0 + FVector(0, 0, 138);
    const FRotator Aim = (Bank + FVector(0, 0, 43) - Eye).Rotation();
    if (!VisualReviewCamera) VisualReviewCamera = GetWorld()->SpawnActor<ACameraActor>(Eye, Aim);
    if (!VisualReviewCamera) return false;
    VisualReviewCamera->SetActorLocationAndRotation(Eye, Aim);
    VisualReviewCamera->GetCameraComponent()->SetFieldOfView(68);
    Controller->SetViewTarget(VisualReviewCamera);
    Pawn->SetActorHiddenInGame(true);
    bBridgeBankCamera = true;
    NextActionAt = Now + 0.5;
    return true;
}

bool AFerrataPlaytest::CaptureSceneryComparison(int32& Step, const TCHAR* Original, const TCHAR* Missing,
                                               TFunctionRef<bool(bool)> SetCandidate, bool bForce)
{
    if ((!bSceneryCompareRequested && !bForce) || Step >= 3) return false;
    if (Step == 1) Capture(Original);
    else if (SetCandidate(Step == 2)) NextActionAt = Now + 2.5;
    else Finish(false, Missing);
    ++Step;
    return true;
}

bool AFerrataPlaytest::CaptureCamalenoFooting()
{
    constexpr int32 Rows[] = {3, 12, 17};
    const TCHAR* Shots[] = {TEXT("footing_lower_steel"), TEXT("footing_rock_traverse"), TEXT("footing_upper_steel")};
    const auto& State = Pawn->Simulation().State();
    const int32 Checkpoint = CamalenoFootingStep / 3;
    if (Checkpoint >= UE_ARRAY_COUNT(Rows) || State.row != Rows[Checkpoint]) return false;

    switch (CamalenoFootingStep % 3)
    {
    case 0:
    {
        FFerrataFootContact Contacts[2];
        const bool bPosed = Pawn->GetHandReachPhase() == 0 && Pawn->ClimberArms->ReadFootContacts(Contacts);
        if (WaitForPoseToSettle(bPosed, CameraSettleDeadline)) return true;
        if (!bPosed)
        { Finish(false, TEXT("Camaleño boot poses were unavailable for the footing capture.")); return true; }
        Record(TEXT("camaleno_footing_contacts"));
        TArray<TSharedPtr<FJsonValue>> Feet;
        for (const FFerrataFootContact& Contact : Contacts)
        {
            const auto Foot = MakeShared<FJsonObject>();
            Foot->SetNumberField(TEXT("supportRow"), Contact.SupportRow);
            Foot->SetNumberField(TEXT("soleToSupportCm"), FVector::Distance(Contact.Sole, Contact.Support));
            Foot->SetNumberField(TEXT("rockClearanceCm"), Contact.RockClearanceCm);
            Foot->SetBoolField(TEXT("planted"), Contact.bPlanted);
            Foot->SetBoolField(TEXT("rock"), Contact.bRock);
            Feet.Add(MakeShared<FJsonValueObject>(Foot));
        }
        Actions.Last()->AsObject()->SetArrayField(TEXT("feet"), MoveTemp(Feet));
        Pawn->bFollowRouteView = false;
        Pawn->SetLookPreset(Pawn->FacingAt(State.row).Rotator().Yaw, -65.0f);
        NextActionAt = Now + 0.8;
        break;
    }
    case 1: Capture(Shots[Checkpoint]); break;
    case 2:
        Pawn->FocusRoute(true);
        NextActionAt = Now + 0.6;
        break;
    }
    ++CamalenoFootingStep;
    return true;
}

bool AFerrataPlaytest::RecordAmbienceAtCheckpoint()
{
    if (!Pawn || Pawn->Screen != EFerrataScreen::Climbing || HasPendingClipTransfers()) return false;
    const bool bSorrosal = Scenario == TEXT("sorrosal-section");
    const int32 Index = AmbienceCaptures.Num();
    if (Index >= (bSorrosal ? 2 : 1)) return false;
    const int32 Row = !bSorrosal ? 0 : Index == 0 ? vf::sorrosal::LadderMiddle : vf::sorrosal::TunnelMiddle;
    if (Pawn->Simulation().State().row != Row) return false;

    const FString Name = !bSorrosal ? TEXT("camaleno_mountain_air")
        : Index == 0 ? TEXT("sorrosal_ladder_waterfall") : TEXT("sorrosal_tunnel");
    const FString File = FPaths::Combine(OutputDirectory, Name + TEXT(".wav"));
    constexpr float Seconds = 4.0f;
    if (AmbienceCaptureStartedAt < 0.0)
    {
        IFileManager::Get().Delete(*File);
        UAudioMixerBlueprintLibrary::StartRecordingOutput(this, Seconds);
        AmbienceCaptureStartedAt = Now;
        Record(TEXT("ambience_capture_started: ") + Name);
        return true;
    }
    if (Now - AmbienceCaptureStartedAt < Seconds) return true;
    UAudioMixerBlueprintLibrary::StopRecordingOutput(this, EAudioRecordingExportType::WavFile, Name, OutputDirectory);
    AmbienceCaptures.Add(File);
    Record(TEXT("ambience_capture_saved: ") + Name);
    AmbienceCaptureStartedAt = -1.0;
    TArray<UAudioComponent*> Components;
    Pawn->GetComponents(Components);
    TArray<TSharedPtr<FJsonValue>> Sources;
    bool bPlayingBed = false;
    bool bPlayingWater = false;
    for (UAudioComponent* Source : Components)
    {
        if (!Source->ComponentHasTag(TEXT("Ambient")) || !Source->GetSound()) continue;
        const bool bPlaying = Source->IsPlaying() && Source->VolumeMultiplier > KINDA_SMALL_NUMBER;
        bPlayingBed |= bPlaying && Source->ComponentHasTag(TEXT("AmbientBed"));
        bPlayingWater |= bPlaying && Source->bAllowSpatialization && Source->ComponentHasTag(TEXT("AmbientWater"));
        TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
        Entry->SetStringField(TEXT("component"), Source->GetName());
        Entry->SetStringField(TEXT("sound"), Source->GetSound()->GetPathName());
        Entry->SetBoolField(TEXT("playing"), bPlaying);
        Entry->SetBoolField(TEXT("spatial"), Source->bAllowSpatialization);
        Entry->SetNumberField(TEXT("volume"), Source->VolumeMultiplier);
        Sources.Add(MakeShared<FJsonValueObject>(Entry));
    }
    Actions.Last()->AsObject()->SetArrayField(TEXT("ambientSources"), Sources);
    if (bSorrosal ? !bPlayingWater : !bPlayingBed)
    {
        Finish(false, TEXT("The expected recorded ambience source was not playing at the capture point."));
        return true;
    }
    return false;
}

void AFerrataPlaytest::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);
    Now = FPlatformTime::Seconds() - StartedAt;
    if (bFinished)
    {
        bool bAllWritten = true;
        for (const FString& File : Screenshots) bAllWritten &= IFileManager::Get().FileSize(*File) > 0;
        if (bRecordAmbience && bPassed)
        {
            bAllWritten &= AmbienceCaptures.Num() == (Scenario == TEXT("sorrosal-section") ? 2 : 1);
            for (const FString& File : AmbienceCaptures) bAllWritten &= IFileManager::Get().FileSize(*File) > 44;
        }
        if (Now - FinishedAt >= 1 && bAllWritten) WriteResultAndExit();
        else if (Now - FinishedAt > 10)
        {
            bPassed = false;
            ResultMessage += TEXT(" Expected native screenshot or audio output missing after ten seconds.");
            WriteResultAndExit();
        }
        return;
    }
    if (!Pawn)
    {
        Pawn = Cast<AFerrataPawn>(UGameplayStatics::GetPlayerPawn(this, 0));
        if (Pawn) AddTickPrerequisiteActor(Pawn);
    }
    if (Pawn && Pawn->Screen==EFerrataScreen::Climbing)
    {
        SampleLanyards();
        if (!bRockfallCaptured && (Scenario == TEXT("rockfall") || Scenario == TEXT("tremor")))
            CaptureRockfallFlight();
    }
    if (bRecordAmbience && RecordAmbienceAtCheckpoint()) return;
    if (Pawn && Pawn->Screen == EFerrataScreen::Climbing)
    {
        if (GameplayStartedAt < 0) GameplayStartedAt = Now;
        if (Now - GameplayStartedAt >= 3.0)
        {
            if (PreviousMeasuredFrameAt >= 0)
                FrameIntervalsMs.Add((Now - PreviousMeasuredFrameAt) * 1000.0);
            PreviousMeasuredFrameAt = Now;
        }
    }
    else PreviousMeasuredFrameAt = -1;
    const bool bSorrosalMap = Pawn && Pawn->GetActiveCourse() == FerrataCourses::Sorrosal;
    const bool bValdeonMap = Pawn && Pawn->GetActiveCourse() == FerrataCourses::Valdeon;
    const bool bLateCourse = Pawn && Pawn->GetActiveCourse() >= FerrataCourses::Socueva;
    const bool bFullValdeon = bValdeonMap && (bWholeCampaign || Scenario == TEXT("valdeon-section") || Scenario == TEXT("socueva-unlock"));
    if (Now > (bFullValdeon || bLateCourse ? 1240 : bSorrosalMap ? 300 : 180))
    {
        Finish(false, TEXT("Timed out before the expected gameplay state was reached."));
        return;
    }
    if (CanopyBenchmarkStage > 0 && CanopyBenchmarkStage < 4)
    {
        // This branch precedes all scenario actions. The review camera remains
        // fixed; neither input nor another screenshot is issued during sampling.
        if (!IsValid(VisualReviewCamera))
        { Finish(false,TEXT("Scenery benchmark lost its fixed review camera.")); return; }
        const APlayerController* ReviewController = Pawn ? Cast<APlayerController>(Pawn->GetController()) : nullptr;
        if (!ReviewController || ReviewController->GetViewTarget() != VisualReviewCamera.Get()
            || (CanopyBenchmarkStage >= 2 && (!VisualReviewCamera->GetActorLocation().Equals(CanopyCameraLocation,0.001)
                || !VisualReviewCamera->GetActorRotation().Equals(CanopyCameraRotation,0.001)
                || !FMath::IsNearlyEqual(VisualReviewCamera->GetCameraComponent()->FieldOfView,CanopyCameraFov,0.001f))))
        { Finish(false,TEXT("Scenery benchmark view changed during its fixed-camera window.")); return; }
        if (CanopyBenchmarkStage == 1)
        {
            if (!FScreenshotRequest::IsScreenshotRequested() && !Screenshots.IsEmpty()
                && IFileManager::Get().FileSize(*Screenshots.Last()) > 0)
            {
                CanopyWarmupStartedAt = Now;
                CanopyBenchmarkStage = 2;
                CanopyCameraLocation = VisualReviewCamera->GetActorLocation();
                CanopyCameraRotation = VisualReviewCamera->GetActorRotation();
                CanopyCameraFov = VisualReviewCamera->GetCameraComponent()->FieldOfView;
                Record(TEXT("canopy_benchmark_screenshot_complete_warmup_started"));
            }
        }
        else if (CanopyBenchmarkStage == 2 && Now-CanopyWarmupStartedAt >= CanopyWarmupSeconds)
        {
            CanopySamplingStartedAt = CanopyPreviousTickAt = Now;
            CanopyBenchmarkStage = 3;
            Record(TEXT("canopy_benchmark_fixed_view_sampling_started"));
        }
        else if (CanopyBenchmarkStage == 3)
        {
            CanopyFrameIntervalsMs.Add((Now-CanopyPreviousTickAt)*1000.0);
            CanopyPreviousTickAt = Now;
            if (Now-CanopySamplingStartedAt >= CanopySamplingSeconds)
            {
                CanopyBenchmarkStage = 4;
                Record(TEXT("canopy_benchmark_fixed_view_sampling_completed"));
            }
        }
        return;
    }
    if (Pawn && Scenario == TEXT("movement") && Stage >= 5)
    {
        if (!bInputBindingCheckDone && FParse::Param(FCommandLine::Get(),TEXT("VFInputBindingCheck")))
        {
            bInputBindingCheckDone = true;
            if (!RunInputBindingChecks()) { Finish(false,TEXT("Synthetic Unreal input-binding integration check failed.")); return; }
        }
        // Observe every rendered pose before action/screenshot delays can skip reach phases.
        SampleMovement();
        if (!bFinished) SampleClipProbe(DeltaSeconds);
        if (!bFinished) DriveMovement();
        return;
    }
    if (Pawn && Scenario == TEXT("transfer") && Stage >= 5)
    {
        if (bTrackTransfers && Pawn->Simulation().State().phase == vf::ClimbPhase::Climbing) SamplePhysicalTransfer();
        if (!bFinished) DriveTransferReplay();
        return;
    }
    if (Pawn && (bWholeCampaign || Scenario == TEXT("pandillo") || Scenario == TEXT("sorrosal") || Scenario == TEXT("sorrosal-section")
        || Scenario.StartsWith(TEXT("valdeon")) || Scenario.StartsWith(TEXT("socueva")) || Scenario.StartsWith(TEXT("penarruscos"))))
    {
        if (bTrackTransfers && Pawn->Simulation().State().phase == vf::ClimbPhase::Climbing) SamplePhysicalTransfer();
        if (!bFinished && bClipProbeActive) SampleClipProbe(DeltaSeconds);
        if (!bFinished && !bClipProbeActive && Now >= NextActionAt) DriveCampaign();
        return;
    }
    if (!Pawn || Now < NextActionAt) return;

    if (Scenario == TEXT("quit") && Stage >= 5)
    {
        if (Stage == 5 && SendReplayInput(&AFerrataPawn::Back).IsValid() && Pawn->Screen == EFerrataScreen::Paused)
        {
            Capture(TEXT("04_pause_quit"));
            ++Stage;
        }
        else if (Stage == 6 && Pawn->Screen == EFerrataScreen::Paused)
        {
            Record(TEXT("quit_from_pause_pressed"));
            SendReplayInput(&AFerrataPawn::QuitFromMenu);
            NextActionAt = Now + 2.0;
            ++Stage;
        }
        else Finish(false, TEXT("The configured menu and quit inputs did not close the game from pause."));
        return;
    }

    switch (Stage)
    {
        case 0:
            if (Pawn->Screen != EFerrataScreen::Region) { Finish(false, TEXT("Expected the initial region selection screen.")); return; }
            Capture(TEXT("01_region"));
            Stage = 1;
            break;
        case 1:
            Input(TEXT("confirm_region"), &AFerrataPawn::Confirm);
            Stage = 2;
            break;
        case 2:
            if (Pawn->Screen != EFerrataScreen::Courses) { Finish(false, TEXT("Region confirmation did not open course selection.")); return; }
            Capture(TEXT("02_courses"));
            Stage = 3;
            break;
        case 3:
            Input(TEXT("launch_camaleno"), &AFerrataPawn::Confirm);
            Stage = 4;
            break;
        case 4:
            if (Pawn->Screen != EFerrataScreen::Climbing) { Finish(false, TEXT("Course confirmation did not start climbing.")); return; }
            if (Scenario == TEXT("ascent") && FParse::Param(FCommandLine::Get(),TEXT("VFTransitionCheck"))
                && !CheckTransitionGeometry())
            { Finish(false,TEXT("Imported transition collision or matching terrain cut failed the authored-point queries.")); return; }
            if (CaptureSceneryComparison(CliffToneStep, TEXT("03_cliff_original_finish"),
                    TEXT("Cliff comparison requires the prepared Camaleño stone material."), [this](bool bCandidate) {
                    AActor* Cliff = UGameplayStatics::GetActorOfClass(this, AFerrataScannedCliff::StaticClass());
                    const auto* Rock = Cliff ? FindObjectFast<UStaticMeshComponent>(Cliff, TEXT("ScannedLimestone")) : nullptr;
                    return SetSceneryMaterialStrength(Rock, TEXT("CamalenoStoneFinish"), bCandidate);
                })) return;
            if (Scenario == TEXT("ascent") && GEngine)
                GEngine->Exec(GetWorld(), TEXT("InvestigateTexture T_QuarryCliffRaw"));
            Capture(TEXT("03_cliff_start"));
            Stage = 5;
            break;
        default:
            DriveClimb();
            break;
    }
}

bool AFerrataPlaytest::CheckTransitionGeometry()
{
    TransitionCheck = MakeShared<FJsonObject>();
    TransitionCheck->SetBoolField(TEXT("passed"),false);
    TransitionCheck->SetStringField(TEXT("method"),TEXT("Opt-in -VFTransitionCheck: transform exact authored triangle-centroid probes through the imported support component; trace its complex collision along the transformed normals. Check terrain absence at strictly interior footprint XY and original terrain presence just outside the rim. No shared-edge rays or gameplay state changes."));
    TransitionCheck->SetStringField(TEXT("limitation"),TEXT("Finite authored samples validate native imported query collision and terrain-cut registration, not universal watertightness, visible seam shading or player fall behavior. Protected/fatal scenarios remain separate."));
    const auto Fail = [this](const TCHAR* Reason) { TransitionCheck->SetStringField(TEXT("error"),Reason); return false; };
    if (!FParse::Param(FCommandLine::Get(),TEXT("VFUpperSection"))) return Fail(TEXT("VFTransitionCheck requires VFUpperSection."));
    AFerrataScannedCliff* Cliff = Cast<AFerrataScannedCliff>(UGameplayStatics::GetActorOfClass(this,AFerrataScannedCliff::StaticClass()));
    AFerrataEnvironment* Environment = Cast<AFerrataEnvironment>(UGameplayStatics::GetActorOfClass(this,AFerrataEnvironment::StaticClass()));
    UStaticMeshComponent* Support = nullptr;
    UProceduralMeshComponent* Terrain = nullptr;
    TArray<UStaticMeshComponent*> StaticMeshes;
    TArray<UProceduralMeshComponent*> ProceduralMeshes;
    if (Cliff) Cliff->GetComponents(StaticMeshes);
    if (Environment) Environment->GetComponents(ProceduralMeshes);
    for (UStaticMeshComponent* Component : StaticMeshes)
        if (Component->GetFName() == TEXT("UpperSectionJoinedTransition")) Support = Component;
    for (UProceduralMeshComponent* Component : ProceduralMeshes)
        if (Component->GetFName() == TEXT("RealCamalenoGeography")) Terrain = Component;
    if (!Support || !Support->GetStaticMesh() || !Support->IsPhysicsStateCreated()
        || Support->GetCollisionEnabled() != ECollisionEnabled::QueryOnly
        || Support->GetCollisionResponseToChannel(ECC_Visibility) != ECR_Block
        || !Terrain || !Terrain->IsPhysicsStateCreated() || Terrain->GetCollisionResponseToChannel(ECC_Visibility) != ECR_Block)
        return Fail(TEXT("Required support/terrain query physics or Visibility blocking is unavailable."));
    TransitionCheck->SetStringField(TEXT("importedMesh"),Support->GetStaticMesh()->GetPathName());
    TransitionCheck->SetBoolField(TEXT("supportQueryOnlyPhysics"),true);
    FString Source;
    TSharedPtr<FJsonObject> Footprint;
    if (!FFileHelper::LoadFileToString(Source,*(FPaths::ProjectContentDir()/TEXT("Geography/upper_section_rock_footprint.json")))
        || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Source),Footprint) || !Footprint)
        return Fail(TEXT("Cannot read authored transition footprint."));
    const TArray<TSharedPtr<FJsonValue>> *Samples=nullptr,*Outside=nullptr,*Bounds=nullptr;
    if (!Footprint->TryGetArrayField(TEXT("validation_support_samples"),Samples) || Samples->Num()<12 || Samples->Num()>128
        || !Footprint->TryGetArrayField(TEXT("validation_outside_terrain_samples"),Outside) || Outside->Num()<8 || Outside->Num()>128
        || !Footprint->TryGetArrayField(TEXT("rectangle_xy_cm"),Bounds) || Bounds->Num()!=4)
        return Fail(TEXT("Exact authored support/outside probes are missing or invalid; regenerate footprint before this opt-in check."));
    double B[4];
    for (int32 I=0; I<4; ++I)
        if (!(*Bounds)[I]->TryGetNumber(B[I]) || !FMath::IsFinite(B[I])) return Fail(TEXT("Invalid footprint rectangle."));
    if (!(B[0]<B[2] && B[1]<B[3])) return Fail(TEXT("Invalid footprint rectangle ordering."));
    const auto ReadVector = [](const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,FVector& Vector) {
        const TArray<TSharedPtr<FJsonValue>>* Values=nullptr;
        if (!Object || !Object->TryGetArrayField(Key,Values) || Values->Num()!=3) return false;
        for (int32 I=0; I<3; ++I)
            if (!(*Values)[I]->TryGetNumber(Vector[I]) || !FMath::IsFinite(Vector[I])) return false;
        return true;
    };
    const auto VectorJson = [](const FVector& Vector) {
        TArray<TSharedPtr<FJsonValue>> Values;
        for (int32 I=0; I<3; ++I) Values.Add(MakeShared<FJsonValueNumber>(Vector[I]));
        return Values;
    };
    const FTransform ImportedTransform = Support->GetComponentTransform();
    FCollisionQueryParams Query(SCENE_QUERY_STAT(FerrataTransitionCheck),true);
    TArray<TSharedPtr<FJsonValue>> Results;
    int32 MissingSupport=0,InteriorTerrainHits=0,OutsideFailures=0;
    double MaxTransformError=0,MaxSupportError=0,MaxOutsideError=0;
    for (const auto& Sample : *Samples)
    {
        if (Sample->Type != EJson::Object) return Fail(TEXT("Malformed support probe."));
        const auto Object = Sample->AsObject();
        FVector Expected,Local,LocalNormal;
        if (!ReadVector(Object,TEXT("position_cm"),Expected) || !ReadVector(Object,TEXT("mesh_local_position_cm"),Local)
            || !ReadVector(Object,TEXT("mesh_local_normal"),LocalNormal) || LocalNormal.IsNearlyZero())
            return Fail(TEXT("Support probe lacks canonical/imported-local position or normal."));
        if (!(Expected.X>B[0]+0.1 && Expected.X<B[2]-0.1 && Expected.Y>B[1]+0.1 && Expected.Y<B[3]-0.1))
            return Fail(TEXT("Support probe must be strictly inside the footprint, away from the shared edge."));
        const FVector World = ImportedTransform.TransformPosition(Local);
        const FVector Normal = ImportedTransform.TransformVectorNoScale(LocalNormal).GetSafeNormal();
        MaxTransformError=FMath::Max(MaxTransformError,FVector::Distance(World,Expected));
        FHitResult RockHit,TerrainHit;
        const bool bRockHit=Support->LineTraceComponent(RockHit,World+Normal*50,World-Normal*50,Query);
        const bool bTerrainHit=Terrain->LineTraceComponent(TerrainHit,Expected+FVector(0,0,100000),Expected-FVector(0,0,100000),Query);
        if (!bRockHit) ++MissingSupport;
        else MaxSupportError=FMath::Max(MaxSupportError,FVector::Distance(RockHit.ImpactPoint,World));
        if (bTerrainHit) ++InteriorTerrainHits;
        TSharedRef<FJsonObject> Result=MakeShared<FJsonObject>();
        Result->SetArrayField(TEXT("worldPositionCm"),VectorJson(World));
        Result->SetArrayField(TEXT("worldNormal"),VectorJson(Normal));
        Result->SetBoolField(TEXT("supportHit"),bRockHit);
        Result->SetBoolField(TEXT("terrainInsideCutHit"),bTerrainHit);
        if (bRockHit) Result->SetNumberField(TEXT("supportImpactErrorCm"),FVector::Distance(RockHit.ImpactPoint,World));
        Results.Add(MakeShared<FJsonValueObject>(Result));
    }
    TransitionCheck->SetArrayField(TEXT("supportProbes"),Results);
    Results.Reset();
    for (const auto& Sample : *Outside)
    {
        FVector Expected;
        if (Sample->Type != EJson::Object || !ReadVector(Sample->AsObject(),TEXT("position_cm"),Expected)
            || !(Expected.X<B[0]-0.1 || Expected.X>B[2]+0.1 || Expected.Y<B[1]-0.1 || Expected.Y>B[3]+0.1))
            return Fail(TEXT("Outside terrain probe must lie strictly outside the footprint."));
        FHitResult Hit;
        const bool bHit=Terrain->LineTraceComponent(Hit,Expected+FVector(0,0,100000),Expected-FVector(0,0,100000),Query);
        const double Error=bHit ? FVector::Distance(Hit.ImpactPoint,Expected) : 0;
        if (!bHit || Error>1) ++OutsideFailures;
        MaxOutsideError=FMath::Max(MaxOutsideError,Error);
        TSharedRef<FJsonObject> Result=MakeShared<FJsonObject>();
        Result->SetArrayField(TEXT("worldPositionCm"),VectorJson(Expected));
        Result->SetBoolField(TEXT("terrainHit"),bHit);
        if (bHit) Result->SetNumberField(TEXT("impactErrorCm"),Error);
        Results.Add(MakeShared<FJsonValueObject>(Result));
    }
    TransitionCheck->SetArrayField(TEXT("outsideTerrainProbes"),Results);
    TransitionCheck->SetNumberField(TEXT("missingSupportHits"),MissingSupport);
    TransitionCheck->SetNumberField(TEXT("interiorTerrainHits"),InteriorTerrainHits);
    TransitionCheck->SetNumberField(TEXT("outsideTerrainFailures"),OutsideFailures);
    TransitionCheck->SetNumberField(TEXT("maxTransformErrorCm"),MaxTransformError);
    TransitionCheck->SetNumberField(TEXT("maxSupportImpactErrorCm"),MaxSupportError);
    TransitionCheck->SetNumberField(TEXT("maxOutsideTerrainErrorCm"),MaxOutsideError);
    const bool bValid=MissingSupport==0 && InteriorTerrainHits==0 && OutsideFailures==0 && MaxTransformError<=1 && MaxSupportError<=1;
    TransitionCheck->SetBoolField(TEXT("passed"),bValid);
    Record(bValid ? TEXT("transition_import_and_terrain_cut_queries_passed") : TEXT("transition_import_and_terrain_cut_queries_failed"));
    return bValid;
}

bool AFerrataPlaytest::RunInputBindingChecks()
{
    APlayerController* Controller = Cast<APlayerController>(Pawn->GetController());
    UCameraComponent* View = Pawn->FindComponentByClass<UCameraComponent>();
    if (!Controller || !Controller->PlayerInput || !View || !Pawn->InputComponent || !Pawn->bPlaytest) return false;
    // Separate key state keeps synthetic events out of the real controller and
    // leaves the playtest save guard enabled throughout this replay.
    UPlayerInput* Replay = NewObject<UPlayerInput>(Controller,Controller->PlayerInput->GetClass(),NAME_None,RF_Transient);
    const TArray<UInputComponent*> Stack = {Pawn->InputComponent};
    TGuardValue<bool> AllowReplay(Pawn->bReplayLookInput,true);
    TGuardValue<bool> DisableSway(Pawn->bCameraSway,false);
    bool bAllPassed = true;
    const FInputDeviceId Device = FInputDeviceId::CreateFromInternalId(0);
    const auto Dispatch = [&](float Dt) {
        Replay->Tick(Dt);
        Replay->ProcessInputStack(Stack,Dt,false);
        Pawn->Tick(Dt);
    };
    const auto AxisFrame = [&](float Dt,float X,float Y,float MouseX=0,float MouseY=0) {
        for (const TPair<FKey,float>& Axis : {TPair<FKey,float>(EKeys::Gamepad_RightX,X),TPair<FKey,float>(EKeys::Gamepad_RightY,Y),
                TPair<FKey,float>(EKeys::MouseX,MouseX),TPair<FKey,float>(EKeys::MouseY,MouseY)})
            Replay->InputKey(FInputKeyEventArgs(nullptr,Device,Axis.Key,Axis.Value,Dt,1,FPlatformTime::Cycles64()));
        Dispatch(Dt);
    };
    const auto Reset = [&]() {
        Replay->FlushPressedKeys();
        if (Pawn->Screen == EFerrataScreen::Climbing) Pawn->Back();
        if (Pawn->Screen == EFerrataScreen::Paused) Pawn->Back();
        Pawn->Confirm(); // New isolated attempt through the existing menu commands.
        AxisFrame(1.f/60,0,0);
    };
    const auto Check = [&](const TCHAR* Name,bool bCheckPassed,double ValueA,double ValueB) {
        TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
        Entry->SetStringField(TEXT("name"),Name);
        Entry->SetBoolField(TEXT("passed"),bCheckPassed);
        Entry->SetNumberField(TEXT("observedA"),ValueA);
        Entry->SetNumberField(TEXT("observedB"),ValueB);
        InputBindingChecks.Add(MakeShared<FJsonValueObject>(Entry));
        bAllPassed &= bCheckPassed;
    };
    FRotator StickDelta[2], MouseDelta[2];
    const int32 Rates[] = {30,120};
    for (int32 I = 0; I < 2; ++I)
    {
        Reset();
        const FRotator Start = View->GetComponentRotation();
        for (int32 Frame = 0; Frame < Rates[I]; ++Frame) AxisFrame(1.f/Rates[I],0.75f,0.5f);
        StickDelta[I] = (View->GetComponentRotation()-Start).GetNormalized();
        Reset();
        const FRotator MouseStart = View->GetComponentRotation();
        for (int32 Frame = 0; Frame < Rates[I]; ++Frame) AxisFrame(1.f/Rates[I],0,0,120.f/Rates[I],-60.f/Rates[I]);
        MouseDelta[I] = (View->GetComponentRotation()-MouseStart).GetNormalized();
    }
    Check(TEXT("stick_yaw_one_second_30_vs_120_hz"),StickDelta[0].Yaw > 10 && FMath::Abs(StickDelta[0].Yaw-StickDelta[1].Yaw)<0.05,StickDelta[0].Yaw,StickDelta[1].Yaw);
    Check(TEXT("stick_pitch_one_second_30_vs_120_hz"),StickDelta[0].Pitch > 5 && FMath::Abs(StickDelta[0].Pitch-StickDelta[1].Pitch)<0.05,StickDelta[0].Pitch,StickDelta[1].Pitch);
    Check(TEXT("mouse_yaw_equal_total_delta_30_vs_120_hz"),FMath::Abs(MouseDelta[0].Yaw)>0.1 && FMath::Abs(MouseDelta[0].Yaw-MouseDelta[1].Yaw)<0.05,MouseDelta[0].Yaw,MouseDelta[1].Yaw);
    Check(TEXT("mouse_pitch_equal_total_delta_30_vs_120_hz"),FMath::Abs(MouseDelta[0].Pitch)>0.1 && FMath::Abs(MouseDelta[0].Pitch-MouseDelta[1].Pitch)<0.05,MouseDelta[0].Pitch,MouseDelta[1].Pitch);
    Reset();
    const FRotator DeadzoneStart = View->GetComponentRotation();
    for (int32 Frame = 0; Frame < 60; ++Frame) AxisFrame(1.f/60,0.2f,-0.2f);
    const FRotator DeadzoneDelta = (View->GetComponentRotation()-DeadzoneStart).GetNormalized();
    Check(TEXT("configured_gamepad_deadzone_0_2"),DeadzoneDelta.IsNearlyZero(0.01),DeadzoneDelta.Yaw,DeadzoneDelta.Pitch);
    Pawn->InspectGear();
    AxisFrame(1.f/60,0.2f,0.2f);
    const FRotator PresetBefore = View->GetComponentRotation();
    AxisFrame(1.f/60,0.75f,0);
    const FRotator PresetAfter = View->GetComponentRotation();
    AxisFrame(1.f/60,0,0);
    Check(TEXT("stick_adopts_visible_preset_without_pitch_jump"),PresetBefore.Pitch < DeadzoneStart.Pitch-0.1
        && PresetAfter.Yaw > PresetBefore.Yaw && PresetAfter.Yaw-PresetBefore.Yaw < 1
        && FMath::Abs(PresetAfter.Pitch-PresetBefore.Pitch)<0.01
        && View->GetComponentRotation().Equals(PresetAfter,0.01),PresetBefore.Pitch,PresetAfter.Pitch);
    AxisFrame(1.f/60,0.75f,0);
    const FRotator NoInputStart = View->GetComponentRotation();
    Pawn->Tick(0.1f); // Simulate a blocked input stack: consumed stick state must not persist.
    Check(TEXT("consumed_stick_does_not_repeat_without_input_dispatch"),View->GetComponentRotation().Equals(NoInputStart,0.01),NoInputStart.Yaw,View->GetComponentRotation().Yaw);
    for (float Direction : {1.f,-1.f})
    {
        for (int32 Frame = 0; Frame < 40; ++Frame) AxisFrame(0.25f,Direction,Direction);
        const FRotator Rotation = View->GetComponentRotation();
        Check(Direction > 0 ? TEXT("stick_positive_camera_clamps") : TEXT("stick_negative_camera_clamps"),
            FMath::Abs(Rotation.Yaw-Direction*165)<0.01 && FMath::Abs(Rotation.Pitch-Direction*80)<0.01,Rotation.Yaw,Rotation.Pitch);
    }
    Reset();
    const auto Button = [&](FKey Key,EInputEvent Event) {
        Replay->InputKey(FInputKeyEventArgs(nullptr,Device,Key,Event,FPlatformTime::Cycles64()));
        Dispatch(1.f/60);
    };
    Button(EKeys::Gamepad_Special_Left,IE_Pressed);
    const bool bPaused = Pawn->Screen == EFerrataScreen::Paused;
    const FRotator PausedView = View->GetComponentRotation();
    AxisFrame(0.25f,1,1);
    const bool bPauseHeldView = View->GetComponentRotation().Equals(PausedView,0.01);
    AxisFrame(1.f/60,0,0); // Release the stick while paused, before the confirm button resumes.
    Button(EKeys::Gamepad_Special_Left,IE_Released);
    Button(EKeys::Gamepad_Special_Right,IE_Pressed);
    const bool bResumed = Pawn->Screen == EFerrataScreen::Climbing;
    Button(EKeys::Gamepad_Special_Right,IE_Released);
    Pawn->Tick(0.1f);
    Check(TEXT("mapped_gamepad_menu_pauses_and_confirm_resumes"),bPaused && bPauseHeldView && bResumed
        && View->GetComponentRotation().Equals(PausedView,0.01),bPaused,bResumed);
    Reset();
    Record(TEXT("isolated_unreal_input_bindings_30_and_120_hz_checked"));
    Actions.Last()->AsObject()->SetStringField(TEXT("replayPlayerInputClass"),Replay->GetClass()->GetPathName());
    return bAllPassed;
}

bool AFerrataPlaytest::ReadHandBones(FVector (&Bones)[2])
{
    UFerrataClimberArms* Arms = Pawn->FindComponentByClass<UFerrataClimberArms>();
    if (!Arms || Arms->GetBoneIndex(TEXT("L_middle1")) == INDEX_NONE || Arms->GetBoneIndex(TEXT("R_middle1")) == INDEX_NONE)
    {
        Finish(false, TEXT("Movement test requires the authored skinned middle1 bones."));
        return false;
    }
    Bones[0] = Arms->GetBoneLocation(TEXT("L_middle1"));
    Bones[1] = Arms->GetBoneLocation(TEXT("R_middle1"));
    if (Bones[0].ContainsNaN() || Bones[1].ContainsNaN())
    {
        Finish(false, TEXT("Movement test observed invalid skinned bone positions."));
        return false;
    }
    return true;
}

namespace
{
const FVector RestKnuckleOffset(-2.8,0,0.6);
}

double AFerrataPlaytest::WorldGripError(int32 Hand,int32 Point,const FVector& Knuckle) const
{
    const vf::Hold* Hold=Pawn->Simulation().GetHold(Point);
    if (!Hold || Hold->kind==vf::HoldKind::Missing) return TNumericLimits<double>::Max();
    if (Hold->kind==vf::HoldKind::Rock) return 0.0; // Rock contacts use the skinned surface below.
    const FVector Center(Hold->position.x, Hold->position.y, Hold->position.z);
    const auto* Staple = Pawn->FittedHardware.Staples.Find(Point);
    const double HalfWidth = Staple ? Staple->GripWidthCm * 0.5 : 16.0;
    const FVector Local = Staple ? Staple->GripRotation().UnrotateVector(Knuckle - Center) : Knuckle - Center;
    const FVector Contact = Local - RestKnuckleOffset;
    return FVector(Contact.X, FMath::Max(0.0, FMath::Abs(Contact.Y) - HalfWidth), Contact.Z).Size();
}

void AFerrataPlaytest::BeginMovementProbe(const TCHAR* Name, void (AFerrataPawn::*Command)())
{
    if (!ReadHandBones(MovementStarts)) return;
    for (int32 Hand=0; Hand<2; ++Hand) MovementStartRows[Hand]=Pawn->GetHandSupportRow(Hand);
    MovementPoseVersion=Pawn->GetGearPoseVersion();
    const auto Before=Pawn->Simulation().State();
    Input(Name,Command);
    const auto& After=Pawn->Simulation().State();
    if (Before.row==After.row || After.phase!=vf::ClimbPhase::Climbing)
    {
        Finish(false,TEXT("Movement command did not reach the expected sound staple."));
        return;
    }
    for (int32 Hand=0; Hand<2; ++Hand)
    {
        const auto* Staple = Pawn->FittedHardware.Staples.Find(Pawn->GetHandReachGoalRow(Hand));
        const FVector KnuckleOffset = Staple ? Staple->GripRotation().RotateVector(RestKnuckleOffset) : RestKnuckleOffset;
        MovementGoals[Hand] = Pawn->GetHandReachGoal(Hand) + KnuckleOffset;
    }
    MovementName=Name;
    MovementLead=Pawn->GetHandReachLead();
    for (int32& Count:MovementPhaseSamples) Count=0;
    for (int32& Count:MovementIntermediateSamples) Count=0;
    MovementPlantedError=MovementGripError=MovementFinalError=0;
    bMovementHadSupport=true;
    bMovementExpectedReach=Pawn->GetHandReachPhase()!=0;
    MovementCommandInterval=Before.elapsed-MovementCommandElapsed;
    MovementCommandElapsed=Before.elapsed;
    bMovementProbeActive=true;
}

void AFerrataPlaytest::SampleMovement()
{
    if (!bMovementProbeActive || MovementPoseVersion==Pawn->GetGearPoseVersion()) return;
    MovementPoseVersion=Pawn->GetGearPoseVersion();
    FVector Bones[2];
    if (!ReadHandBones(Bones)) return;
    const int32 Phase=Pawn->GetHandReachPhase();
    const auto& Sim=Pawn->Simulation();
    if (Phase<0 || Phase>2 || Sim.State().phase!=vf::ClimbPhase::Climbing)
    { Finish(false,TEXT("Unexpected phase while measuring a hand reach.")); return; }

    ++MovementPhaseSamples[Phase];
    const int32 Left=Pawn->GetHandSupportRow(0), Right=Pawn->GetHandSupportRow(1);
    bMovementHadSupport &= Left!=INDEX_NONE || Right!=INDEX_NONE;
    for (int32 Hand=0; Hand<2; ++Hand)
    {
        const int32 SupportRow=Hand==0?Left:Right;
        if (SupportRow!=INDEX_NONE)
            MovementGripError=FMath::Max(MovementGripError,WorldGripError(Hand,SupportRow,Bones[Hand]));
        if (Phase==1 && Hand!=MovementLead && MovementStartRows[Hand]!=INDEX_NONE)
            MovementPlantedError=FMath::Max(MovementPlantedError,FVector::Distance(Bones[Hand],MovementStarts[Hand]));
        if (Phase==0)
            MovementFinalError=FMath::Max(MovementFinalError,FVector::Distance(Bones[Hand],MovementGoals[Hand]));
    }
    if (Phase>0)
    {
        const int32 Moving=Phase==1?MovementLead:1-MovementLead;
        if (FVector::Distance(Bones[Moving],MovementStarts[Moving])>2 &&
            FVector::Distance(Bones[Moving],MovementGoals[Moving])>2)
            ++MovementIntermediateSamples[Phase-1];
    }
    else
    {
        bObservedSplitGrip |= Left!=INDEX_NONE && Right!=INDEX_NONE && Left!=Right;
        CompleteMovementProbe();
    }
}

bool AFerrataPlaytest::CompleteMovementProbe(bool bInterrupted)
{
    const auto& State=Pawn->Simulation().State();
    const double Duration=State.elapsed-MovementCommandElapsed;
    const int32 Left=Pawn->GetHandSupportRow(0), Right=Pawn->GetHandSupportRow(1);
    const bool bReached=!bMovementExpectedReach || (MovementPhaseSamples[1]>0 && MovementIntermediateSamples[0]>0);
    const bool bValid=bReached && bMovementHadSupport && MovementPlantedError<=1.0 && MovementGripError<=1.0
        && (bInterrupted || (MovementFinalError<=1.0 && Duration<=0.60 && (Left==State.row || Right==State.row)));
    TSharedRef<FJsonObject> Check=MakeShared<FJsonObject>();
    Check->SetStringField(TEXT("name"),MovementName);
    Check->SetBoolField(TEXT("passed"),bValid);
    Check->SetBoolField(TEXT("interruptedIntentionally"),bInterrupted);
    Check->SetBoolField(TEXT("reachNeeded"),bMovementExpectedReach);
    Check->SetBoolField(TEXT("supportAtEverySample"),bMovementHadSupport);
    Check->SetNumberField(TEXT("leadHand"),MovementLead);
    Check->SetNumberField(TEXT("leftSupportRow"),Left);
    Check->SetNumberField(TEXT("rightSupportRow"),Right);
    Check->SetNumberField(TEXT("secondsSincePreviousCommand"),MovementCommandInterval);
    Check->SetNumberField(TEXT("observedDurationSeconds"),Duration);
    Check->SetNumberField(TEXT("reachSamples"),MovementPhaseSamples[1]);
    Check->SetNumberField(TEXT("matchSamples"),MovementPhaseSamples[2]);
    Check->SetNumberField(TEXT("reachIntermediateSamples"),MovementIntermediateSamples[0]);
    Check->SetNumberField(TEXT("matchIntermediateSamples"),MovementIntermediateSamples[1]);
    Check->SetNumberField(TEXT("maxPlantedHandErrorCm"),MovementPlantedError);
    Check->SetNumberField(TEXT("maxSupportedRungErrorCm"),MovementGripError);
    if (!bInterrupted) Check->SetNumberField(TEXT("finalLandingErrorCm"),MovementFinalError);
    MovementChecks.Add(MakeShared<FJsonValueObject>(Check));
    bMovementProbeActive=false;
    if (!bValid) Finish(false,FString::Printf(TEXT("Skinned hand movement check failed: %s. See movementChecks."),*MovementName));
    return bValid;
}

bool AFerrataPlaytest::WaitForPoseToSettle(bool bSettled, double& Deadline)
{
    // Fixed simulation steps can take longer than a wall-clock replay input interval.
    if (!bSettled)
    {
        if (Deadline == 0.0) Deadline = Now + 2.5;
        if (Now < Deadline)
        {
            NextActionAt = Now + 0.05;
            return true;
        }
    }
    Deadline = 0.0;
    return false;
}

bool AFerrataPlaytest::CheckSettledHands(const TCHAR* Name)
{
    const auto& Sim=Pawn->Simulation();
    if (WaitForPoseToSettle(Sim.State().phase != vf::ClimbPhase::Climbing || Pawn->GetHandReachPhase() == 0,
        HandSettleDeadline)) return false;
    FVector Bones[2];
    if (!ReadHandBones(Bones)) return false;
    const int32 Left=Pawn->GetHandSupportRow(0), Right=Pawn->GetHandSupportRow(1);
    const double Error=FMath::Max(WorldGripError(0,Left,Bones[0]),WorldGripError(1,Right,Bones[1]));
    bool bValid=Sim.State().phase==vf::ClimbPhase::Climbing && Pawn->GetHandReachPhase()==0
        && Error<=1.0 && (Left==Sim.State().row || Right==Sim.State().row);
    TSharedRef<FJsonObject> Check=MakeShared<FJsonObject>();
    Check->SetStringField(TEXT("name"),Name);
    Check->SetNumberField(TEXT("maxSettledBoneErrorCm"),Error);
    Check->SetNumberField(TEXT("leftSupportRow"),Left);
    Check->SetNumberField(TEXT("rightSupportRow"),Right);
    double SleeveSeparation[2] = {};
    const bool bConnectedSleeves = Pawn->ClimberArms->ReadSleeveSeparation(SleeveSeparation);
    bValid &= bConnectedSleeves && FMath::Max(SleeveSeparation[0], SleeveSeparation[1]) < 0.6;
    if (bConnectedSleeves)
    {
        Check->SetNumberField(TEXT("leftSleeveSeparationCm"), SleeveSeparation[0]);
        Check->SetNumberField(TEXT("rightSleeveSeparationCm"), SleeveSeparation[1]);
    }
    TArray<TSharedPtr<FJsonValue>> RockContacts;
    for (int32 Side = 0; Side < 2; ++Side)
    {
        const int32 Row = Side == 0 ? Left : Right;
        const vf::Hold* Hold = Sim.GetHold(Row);
        if (!Hold || Hold->kind != vf::HoldKind::Rock) continue;

        const FVector Authored = Pawn->GripContactForHold(*Hold, Side, 0);
        const FVector IntoWall = FRotator(0, Pawn->GripYawForRow(Row), 0).Vector();
        TArray<FVector> Triangles, Vertices;
        int32 Count = 0;
        double Penetration = 0.0;
        double ClosestGap = TNumericLimits<double>::Max();
        double ContactOffset = 0.0;
        const auto Sample = [&](const FVector& Point) {
            double Distance = 0.0;
            if (!Pawn->Environment->SampleClimbingSurface(Point, IntoWall, Distance, EFerrataSurfaceDetail::Handhold)) return;
            ++Count;
            Penetration = FMath::Max(Penetration, -Distance);
            const double Offset = FVector::VectorPlaneProject(Point - Authored, IntoWall).Size();
            if (Offset <= 12.0 && FMath::Abs(Distance) < ClosestGap)
            {
                ClosestGap = FMath::Abs(Distance);
                ContactOffset = Offset;
            }
        };
        if (Pawn->Environment && Pawn->ClimberArms->GetGloveSurface(Side, Triangles, &Vertices))
        {
            for (const FVector& Vertex : Vertices) Sample(Vertex);
            for (int32 Index = 0; Index < Triangles.Num(); Index += 3)
                Sample((Triangles[Index] + Triangles[Index + 1] + Triangles[Index + 2]) / 3.0);
        }
        const bool bContact = Count > 0 && ClosestGap <= 1.5 && Penetration <= 0.75;
        const auto Contact = MakeShared<FJsonObject>();
        Contact->SetNumberField(TEXT("side"), Side);
        Contact->SetNumberField(TEXT("supportRow"), Row);
        Contact->SetNumberField(TEXT("surfaceSamples"), Count);
        Contact->SetNumberField(TEXT("maxPenetrationCm"), Penetration);
        if (ClosestGap != TNumericLimits<double>::Max())
        {
            Contact->SetNumberField(TEXT("nearestRockGapCm"), ClosestGap);
            Contact->SetNumberField(TEXT("nearestContactOffsetCm"), ContactOffset);
        }
        Contact->SetBoolField(TEXT("passed"), bContact);
        RockContacts.Add(MakeShared<FJsonValueObject>(Contact));
        bValid &= bContact;
    }
    if (!RockContacts.IsEmpty()) Check->SetArrayField(TEXT("skinnedRockContacts"), MoveTemp(RockContacts));
    Check->SetBoolField(TEXT("passed"), bValid);
    if (bDetailedClipClearance && Pawn->ClimberArms)
    {
        using namespace UE::Geometry;
        TArray<TSharedPtr<FJsonValue>> ThumbPads;
        for (int32 Side = 0; Side < 2; ++Side)
        {
            const auto* Staple = Pawn->FittedHardware.Staples.Find(Side == 0 ? Left : Right);
            TArray<FVector> Pad;
            if (!Staple || !Staple->bDrawStaple || !Pawn->ClimberArms->GetThumbPadTriangles(Side, Pad) || Pad.IsEmpty()) continue;
            const FVector HalfSpan = Staple->GripRotation().RotateVector(FVector::RightVector) * (Staple->GripWidthCm * 0.5);
            const FSegment3d Bar(Staple->GripCenter - HalfSpan, Staple->GripCenter + HalfSpan);
            double ClosestSquared = TNumericLimits<double>::Max();
            FVector GripPoint = FVector::ZeroVector;
            for (int32 I = 0; I < Pad.Num(); I += 3)
            {
                const FTriangle3d Triangle(Pad[I], Pad[I + 1], Pad[I + 2]);
                FDistSegment3Triangle3d Distance(Bar, Triangle);
                const double Squared = Distance.GetSquared();
                if (!FMath::IsFinite(Squared) || Squared >= ClosestSquared) continue;
                ClosestSquared = Squared;
                GripPoint = Distance.TriangleClosest;
            }
            if (ClosestSquared == TNumericLimits<double>::Max()) continue;
            const auto Thumb = MakeShared<FJsonObject>();
            Thumb->SetNumberField(TEXT("side"), Side);
            Thumb->SetNumberField(TEXT("padToBarAxisCm"), FMath::Sqrt(ClosestSquared));
            Thumb->SetNumberField(TEXT("padBelowBarCm"), Staple->GripCenter.Z - GripPoint.Z);
            ThumbPads.Add(MakeShared<FJsonValueObject>(Thumb));
        }
        Check->SetArrayField(TEXT("stapleThumbPads"), MoveTemp(ThumbPads));
    }
    MovementChecks.Add(MakeShared<FJsonValueObject>(Check));
    if (!bValid) Finish(false,FString::Printf(TEXT("Hands missed their climbing contacts after %s."),Name));
    return bValid;
}

bool AFerrataPlaytest::CaptureMovementVisual(const TCHAR* Prefix, bool& bLeadCaptured, bool& bFollowerCaptured)
{
    // Visual-only pass: capture stalls never affect the completed movement measurements.
    const int32 Phase = Pawn->GetHandReachPhase();
    const double Elapsed = Pawn->Simulation().State().elapsed - MovementVisualStarted;
    if (Phase == 1 && Elapsed >= 0.07 && !bLeadCaptured)
    {
        Capture(*(FString(Prefix) + TEXT("_reach")));
        bLeadCaptured = true;
    }
    else if (Phase == 2 && Elapsed >= 0.25 && !bFollowerCaptured)
    {
        Capture(*(FString(Prefix) + TEXT("_match")));
        bFollowerCaptured = true;
    }
    return Phase == 0 && Now >= NextActionAt;
}

bool AFerrataPlaytest::CheckNeutralRungVisibility(const TCHAR* Name)
{
    const auto& Sim = Pawn->Simulation();
    const auto& State = Sim.State();
    APlayerController* Controller = Cast<APlayerController>(Pawn->GetController());
    const UCameraComponent* Camera = Pawn->FindComponentByClass<UCameraComponent>();
    double CameraLagCm = 0.0;
    if (const auto* Hold = Sim.GetHold(State.row); Hold && Camera && State.phase == vf::ClimbPhase::Climbing)
    {
        const FQuat Facing = Pawn->FacingAt(State.row);
        FVector SettledEye = Pawn->EyeForHold(*Hold)
            + Facing.RotateVector(FVector(0, State.lean * vf::ClimbSimulation::LeanOffset, 0));
        if (!Pawn->FittedStances.IsEmpty()) SettledEye = Pawn->KeepHarnessClear(SettledEye);
        SettledEye += Facing.GetForwardVector() * Pawn->GetTraverseLean();
        CameraLagCm = FVector::Distance(Camera->GetComponentLocation(), SettledEye);
    }
    if (State.phase == vf::ClimbPhase::Climbing
        && WaitForPoseToSettle(CameraLagCm <= 1.0 && Pawn->GetHandReachPhase() == 0, CameraSettleDeadline)) return false;
    int32 Width = 0, Height = 0;
    if (Controller) Controller->GetViewportSize(Width, Height);
    const FRotator View = Camera ? Camera->GetComponentRotation() : FRotator::ZeroRotator;
    const FRotator Focus=Pawn->RouteView();
    bool bValid = Controller && Camera && Width > 0 && Height > 0
        && State.phase == vf::ClimbPhase::Climbing && CameraLagCm <= 1.0 && Pawn->GetHandReachPhase() == 0
        && FMath::Abs(FRotator::NormalizeAxis(View.Yaw-Focus.Yaw)) <= 0.25
        && FMath::Abs(FRotator::NormalizeAxis(View.Pitch-Focus.Pitch)) <= 0.5;
    TSharedRef<FJsonObject> Check = MakeShared<FJsonObject>();
    Check->SetStringField(TEXT("name"), Name);
    Check->SetNumberField(TEXT("heldRow"), State.row);
    Check->SetNumberField(TEXT("viewportWidth"), Width);
    Check->SetNumberField(TEXT("viewportHeight"), Height);
    Check->SetNumberField(TEXT("cameraYawDegrees"), View.Yaw);
    Check->SetNumberField(TEXT("cameraPitchDegrees"), View.Pitch);
    Check->SetNumberField(TEXT("cameraDistanceFromSettledEyeCm"), CameraLagCm);
    const double RequiredTopMargin = Height * (50.0 / 1080.0);
    Check->SetNumberField(TEXT("requiredTopMarginPixels"), RequiredTopMargin);
    Check->SetNumberField(TEXT("requiredTopMarginNormalized"), 50.0 / 1080.0);
    TArray<TSharedPtr<FJsonValue>> Centers;
    for (int32 Offset = 0; Offset <= 1; ++Offset)
    {
        const vf::Hold* Hold = Pawn->Simulation().GetHold(State.row+Offset);
        FVector2D Pixel = FVector2D::ZeroVector;
        // BuildRoute places the horizontal grip center exactly at Hold.position.
        const bool bProjected = Hold && Controller && Controller->ProjectWorldLocationToScreen(
            FVector(Hold->position.x, Hold->position.y, Hold->position.z), Pixel);
        const bool bInside = bProjected && Pixel.X >= 0 && Pixel.X < Width && Pixel.Y >= 0 && Pixel.Y < Height;
        const bool bTopMargin = bInside && Pixel.Y >= RequiredTopMargin;
        const bool bSafe = Hold && Hold->kind != vf::HoldKind::Missing;
        bValid &= bSafe && bInside && bTopMargin;
        TSharedRef<FJsonObject> Center = MakeShared<FJsonObject>();
        Center->SetNumberField(TEXT("row"), State.row+Offset);
        Center->SetNumberField(TEXT("screenX"), Pixel.X);
        Center->SetNumberField(TEXT("screenY"), Pixel.Y);
        Center->SetNumberField(TEXT("normalizedScreenY"), Height > 0 ? Pixel.Y / Height : 0);
        Center->SetBoolField(TEXT("safeRungPresent"), bSafe);
        Center->SetBoolField(TEXT("projectedInsideViewport"), bInside);
        Center->SetBoolField(TEXT("hasRequiredTopMargin"), bTopMargin);
        Centers.Add(MakeShared<FJsonValueObject>(Center));
    }
    Check->SetBoolField(TEXT("passed"), bValid);
    Check->SetArrayField(TEXT("gripCenters"), Centers);
    Check->SetStringField(TEXT("limitation"), TEXT("Projection of two safe rung grip centers in the actual neutral settled view, with at least 50/1080 viewport-height top margin; does not establish freedom from geometry, hands or HUD occlusion."));
    RungViewportChecks.Add(MakeShared<FJsonValueObject>(Check));
    if (!bValid) Finish(false, TEXT("Neutral settled camera did not project both held and next safe rung grip centers inside the viewport with the required top margin."));
    return bValid;
}

void AFerrataPlaytest::BeginClipProbe(const TCHAR* Name, int32 Index)
{
    FVector Bones[2];
    if (!ReadHandBones(Bones)) return;
    ClipProbeName = Name;
    ClipProbeIndex = Index;
    ClipProbeMesh = nullptr;
    TArray<UProceduralMeshComponent*> Meshes;
    Pawn->GetComponents(Meshes);
    const FName MeshName(*FString::Printf(TEXT("Carabiner%d"), Index));
    for (UProceduralMeshComponent* Mesh : Meshes)
        if (Mesh->GetFName() == MeshName) ClipProbeMesh = Mesh;
    if (!ClipProbeMesh)
    { Finish(false, TEXT("Clip probe could not find the actual generated carabiner mesh.")); return; }
    ClipProbeStartPose = Pawn->GetClipWorldPose(Index);
    ClipProbeUncommandedLanyard = Pawn->Lanyards[Index];
    ClipProbePreviousAdjacent = Pawn->Lanyards[1 - Index];
    ClipProbeStartBone = Bones[Index];
    ClipProbeSupportBone = Bones[1-Index];
    ClipProbePoseVersion = Pawn->GetGearPoseVersion();
    ClipProbeStarted = Pawn->Simulation().State().elapsed;
    for (int32& Count : ClipPhaseSamples) Count = 0;
    ClipFirstFrameMotion = ClipFirstFrameRotation = 0;
    ClipFirstUnexpectedMotion = ClipFirstUnexpectedRotation = ClipFirstHandStep = 0;
    ClipContactError = ClipSupportError = ClipMaxGateAngle = ClipCarryTravel = 0;
    ClipMaxGateSeparation = ClipFinalGateSeparation = 0;
    ClipGateGeometrySamples = 0;
    ClipMaxThumbGap = ClipMaxThumbPenetration = ClipMaxThumbTipBend = 0;
    ClipMaxCarryWireDepth = ClipMaxOpenWireDepth = 0;
    ClipOpenWireSamples = 0;
    ClipPreviousThumbLocal.Reset();
    ClipPreviousThumbElapsed = ClipMaxThumbLocalStep = ClipMaxThumbLocalSpeed = 0;
    ClipThumbContinuitySamples = 0;
    ClipThumbSurfaceSamples = ClipThumbPatchTriangles = 0;
    ClipThumbPoseDiagnostics.Reset();
    ClipGloveClearanceSamples.Reset();
    ClipWorstThumbPose.Reset();
    bClipOtherAttached = true;
    bClipProbeStartedAttached = Pawn->Simulation().State().clips[Index] >= 0;
    bClipProbeActive = RequestClipTransfer(Name, Index);
}

void AFerrataPlaytest::SampleClipProbe(float DeltaSeconds)
{
    if (!bClipProbeActive || Pawn->GetGearPoseVersion() == ClipProbePoseVersion) return;
    ClipProbePoseVersion = Pawn->GetGearPoseVersion();
    FVector Bones[2];
    if (!ReadHandBones(Bones)) return;
    const FTransform Clip = Pawn->GetClipWorldPose(ClipProbeIndex);
    const int32 Phase = Pawn->GetClipVisualPhase(ClipProbeIndex);
    if (Phase == 0 && HasPendingClipTransfers())
    {
        ClipProbeStartPose = Clip;
        ClipProbeStartBone = Bones[ClipProbeIndex];
        ClipProbeUncommandedLanyard = Pawn->Lanyards[ClipProbeIndex];
        ClipProbePreviousAdjacent = Pawn->Lanyards[1 - ClipProbeIndex];
        return;
    }
    const FProcMeshSection* Gate = ClipProbeMesh->GetProcMeshSection(1);
    const FProcMeshSection* Body = ClipProbeMesh->GetProcMeshSection(0);
    // Tube emits ten vertices per ring. The body's first ring is the gate's closed top.
    if (!Gate || !Body || Gate->ProcVertexBuffer.Num() != 20 || Body->ProcVertexBuffer.Num() < 20)
    { Finish(false, TEXT("Clip probe requires the generated gate's two rings and the body's closed-top ring.")); return; }
    FVector GateTip = FVector::ZeroVector, ClosedTop = FVector::ZeroVector;
    for (int32 Vertex = 0; Vertex < 10; ++Vertex)
    {
        GateTip += FVector(Gate->ProcVertexBuffer[10+Vertex].Position);
        ClosedTop += FVector(Body->ProcVertexBuffer[Vertex].Position);
    }
    GateTip = Clip.TransformPosition(GateTip / 10);
    ClosedTop = Clip.TransformPosition(ClosedTop / 10);
    const double GateSeparation = FVector::Distance(GateTip, ClosedTop);
    ++ClipGateGeometrySamples;
    ClipFinalGateSeparation = GateSeparation;
    const bool bFirst = ClipPhaseSamples[0]+ClipPhaseSamples[1]+ClipPhaseSamples[2]+ClipPhaseSamples[3] == 0;
    if (bFirst)
    {
        const FVector Pin = Pawn->GetHarnessPin(ClipProbeIndex);
        const FVector Center = (Pin+Pawn->GetHarnessPin(1-ClipProbeIndex))*0.5;
        const auto& State = Pawn->Simulation().State();
        const int32 Other = 1 - ClipProbeIndex;
        const FFerrataLanyard* Adjacent = State.clips[Other] < 0 ? nullptr
            : ClipProbeIndex == 0 ? &ClipProbePreviousAdjacent : &Pawn->Lanyards[Other];
        const int32 Segment = State.clips[ClipProbeIndex];
        const auto* Span = Pawn->Environment ? Pawn->Environment->GetCableSpan(Segment) : nullptr;
        ClipFirstFrameMotion = FVector::Distance(Clip.GetLocation(),ClipProbeStartPose.GetLocation());
        ClipFirstFrameRotation = FMath::RadiansToDegrees(Clip.GetRotation().AngularDistance(ClipProbeStartPose.GetRotation()));
        ClipFirstHandStep = FVector::Distance(Bones[ClipProbeIndex], ClipProbeStartBone);
        if (bClipProbeStartedAttached)
        {
            const auto* Previous = Pawn->Environment ? Pawn->Environment->GetCableSpan(Segment - 1) : nullptr;
            const auto* Next = Pawn->Environment ? Pawn->Environment->GetCableSpan(Segment + 1) : nullptr;
            const FTransform Uncommanded = ClipProbeUncommandedLanyard.StepHook(
                FMath::Min(DeltaSeconds, 0.125f), Pin, Center, ClipProbeIndex, Span, false, Adjacent, Previous, Next);
            ClipFirstUnexpectedMotion = FVector::Distance(Clip.GetLocation(), Uncommanded.GetLocation());
            ClipFirstUnexpectedRotation = FMath::RadiansToDegrees(Clip.GetRotation().AngularDistance(Uncommanded.GetRotation()));
        }
        else
        {
            ClipFirstUnexpectedMotion = FVector::Distance(Clip.InverseTransformPosition(Bones[ClipProbeIndex]),
                ClipProbeStartPose.InverseTransformPosition(ClipProbeStartBone));
            ClipFirstUnexpectedRotation = ClipFirstFrameRotation;
        }
    }
    ++ClipPhaseSamples[Phase];
    ClipSupportError = FMath::Max(ClipSupportError, FVector::Distance(Bones[1-ClipProbeIndex], ClipProbeSupportBone));
    bClipOtherAttached &= Pawn->Simulation().State().clips[1-ClipProbeIndex] >= 0;
    SampleGloveClearance(Phase, Bones[ClipProbeIndex]);
    if (Phase == 2)
    {
        const FVector Offset = UFerrataClimberArms::ClipGripKnuckleOffset(ClipProbeIndex, Pawn->ClipWireGrip[ClipProbeIndex]);
        const FVector Expected = Clip.TransformPosition(FerrataCarabiner::SpinePoint() + Offset);
        ClipContactError = FMath::Max(ClipContactError, FVector::Distance(Bones[ClipProbeIndex], Expected));
        ClipMaxGateAngle = FMath::Max(ClipMaxGateAngle, static_cast<double>(Pawn->GetClipGateAngle(ClipProbeIndex)));
        ClipMaxGateSeparation = FMath::Max(ClipMaxGateSeparation, GateSeparation);
        ClipCarryTravel = FMath::Max(ClipCarryTravel, FVector::Distance(Clip.GetLocation(), ClipProbeStartPose.GetLocation()));
        UFerrataClimberArms* Arms = Pawn->FindComponentByClass<UFerrataClimberArms>();
        TArray<FVector> Pad;
        FFerrataThumbDiagnostic ThumbDiagnostic;
        const FProcMeshSection* Sleeve = ClipProbeMesh->GetProcMeshSection(2);
        if (!Arms || !Arms->GetThumbPadTriangles(ClipProbeIndex,Pad,&ThumbDiagnostic) || !Sleeve || Sleeve->ProcVertexBuffer.Num() != 20)
        { Finish(false, TEXT("Thumb surface check needs imported LOD0 CPU pad triangles and generated gate sleeve; rerun the arms importer.")); return; }
        ClipMaxThumbTipBend = FMath::Max(ClipMaxThumbTipBend, FMath::Abs(ThumbDiagnostic.Angles.W));
        const double ThumbElapsed = Pawn->Simulation().State().elapsed;
        TArray<FVector> LocalPad;
        for (const FVector& Point : Pad) LocalPad.Add(Clip.InverseTransformPosition(Point));
        double LocalStep = 0;
        const double PoseInterval = ThumbElapsed-ClipPreviousThumbElapsed;
        if (ClipPreviousThumbLocal.Num() == LocalPad.Num() && PoseInterval > 0.001)
        {
            for (int32 I = 0; I < LocalPad.Num(); ++I)
                LocalStep = FMath::Max(LocalStep,FVector::Distance(LocalPad[I],ClipPreviousThumbLocal[I]));
            ClipMaxThumbLocalStep = FMath::Max(ClipMaxThumbLocalStep,LocalStep);
            ClipMaxThumbLocalSpeed = FMath::Max(ClipMaxThumbLocalSpeed,LocalStep/PoseInterval);
            ++ClipThumbContinuitySamples;
        }
        ClipPreviousThumbLocal = MoveTemp(LocalPad);
        ClipPreviousThumbElapsed = ThumbElapsed;
        double Gap = TNumericLimits<double>::Max();
        FVector SleeveStart = FVector::ZeroVector, SleeveEnd = FVector::ZeroVector;
        for (int32 I = 0; I < 10; ++I)
        {
            SleeveStart += FVector(Sleeve->ProcVertexBuffer[I].Position);
            SleeveEnd += FVector(Sleeve->ProcVertexBuffer[I+10].Position);
        }
        SleeveStart = Clip.TransformPosition(SleeveStart/10);
        SleeveEnd = Clip.TransformPosition(SleeveEnd/10);
        const double Radius = FVector::Distance(Clip.TransformPosition(FVector(Sleeve->ProcVertexBuffer[0].Position)),SleeveStart);
        const FVector SleeveAxis = SleeveEnd-SleeveStart;
        const auto MeasurePenetration = [this,&SleeveStart,&SleeveAxis,Radius](const FVector& Point) {
            const double Along = FVector::DotProduct(Point-SleeveStart,SleeveAxis)/SleeveAxis.SizeSquared();
            if (Along < 0 || Along > 1) return;
            const double Depth = FMath::Max(0.0,Radius-FVector::Distance(Point,SleeveStart+Along*SleeveAxis));
            ClipMaxThumbPenetration = FMath::Max(ClipMaxThumbPenetration,Depth);
        };
        for (int32 P = 0; P+2 < Pad.Num(); P += 3)
        {
            MeasurePenetration((Pad[P]+Pad[P+1]+Pad[P+2])/3);
            for (int32 I = 0; I < 3; ++I)
            {
                MeasurePenetration(Pad[P+I]);
                MeasurePenetration((Pad[P+I]+Pad[P+(I+1)%3])*0.5);
            }
            for (int32 T = 0; T+2 < Sleeve->ProcIndexBuffer.Num(); T += 3)
            {
                FVector Triangle[3];
                for (int32 I = 0; I < 3; ++I)
                    Triangle[I] = Clip.TransformPosition(FVector(Sleeve->ProcVertexBuffer[Sleeve->ProcIndexBuffer[T+I]].Position));
                Gap = FMath::Min(Gap,TriangleSurfaceDistance(&Pad[P],Triangle));
            }
        }
        TSharedRef<FJsonObject> Pose = MakeShared<FJsonObject>();
        const auto PointField = [&Pose](const TCHAR* Name, const FVector& Point) {
            TSharedRef<FJsonObject> Value = MakeShared<FJsonObject>();
            Value->SetNumberField(TEXT("x"),Point.X); Value->SetNumberField(TEXT("y"),Point.Y); Value->SetNumberField(TEXT("z"),Point.Z);
            Pose->SetObjectField(Name,Value);
        };
        PointField(TEXT("solverPadCm"),ThumbDiagnostic.SolverPad);
        PointField(TEXT("ueDefaultSkinnedPadCm"),ThumbDiagnostic.DefaultSkinnedPad);
        PointField(TEXT("ueExplicitCurrentMatricesPadCm"),ThumbDiagnostic.ExplicitSkinnedPad);
        PointField(TEXT("solverTargetCm"),ThumbDiagnostic.Target);
        PointField(TEXT("wristCm"),ThumbDiagnostic.Wrist);
        PointField(TEXT("thumbBaseCm"),ThumbDiagnostic.ThumbBase);
        PointField(TEXT("gateSleeveStartCm"),SleeveStart);
        PointField(TEXT("gateSleeveEndCm"),SleeveEnd);
        Pose->SetNumberField(TEXT("gateSleeveRadiusCm"),Radius);
        Pose->SetNumberField(TEXT("surfaceGapCm"),Gap);
        Pose->SetNumberField(TEXT("clipRelativeThumbVertexStepCm"),LocalStep);
        Pose->SetNumberField(TEXT("thumbPoseIntervalSeconds"),ClipThumbContinuitySamples > 0 ? PoseInterval : 0);
        Pose->SetNumberField(TEXT("secondsSinceCommand"),Pawn->Simulation().State().elapsed-ClipProbeStarted);
        Pose->SetNumberField(TEXT("maxSolverVsDefaultSkinningCm"),ThumbDiagnostic.SolverVsDefaultCm);
        Pose->SetNumberField(TEXT("maxExplicitVsDefaultSkinningCm"),ThumbDiagnostic.ExplicitVsDefaultCm);
        Pose->SetNumberField(TEXT("maxSolverVsExplicitSkinningCm"),ThumbDiagnostic.SolverVsExplicitCm);
        Pose->SetNumberField(TEXT("maxBonePoseDifferenceCm"),ThumbDiagnostic.BonePositionDifferenceCm);
        Pose->SetNumberField(TEXT("maxBonePoseDifferenceDegrees"),ThumbDiagnostic.BoneRotationDifferenceDegrees);
        Pose->SetNumberField(TEXT("maxInverseBindMatrixDifference"),ThumbDiagnostic.InverseBindDifference);
        Pose->SetNumberField(TEXT("thumbBaseToTargetCm"),ThumbDiagnostic.BaseToTargetCm);
        Pose->SetNumberField(TEXT("thumbChainLengthCm"),ThumbDiagnostic.ChainLengthCm);
        Pose->SetNumberField(TEXT("solverPadToTargetCm"),FVector::Distance(ThumbDiagnostic.SolverPad,ThumbDiagnostic.Target));
        TArray<TSharedPtr<FJsonValue>> Angles;
        for (double Angle : {ThumbDiagnostic.Angles.X,ThumbDiagnostic.Angles.Y,ThumbDiagnostic.Angles.Z,ThumbDiagnostic.Angles.W})
            Angles.Add(MakeShared<FJsonValueNumber>(Angle));
        Pose->SetArrayField(TEXT("boundedThumbAnglesDegrees"),Angles);
        ClipThumbPoseDiagnostics.Add(MakeShared<FJsonValueObject>(Pose));
        if (!ClipWorstThumbPose || Gap >= ClipMaxThumbGap) ClipWorstThumbPose = Pose;
        ClipMaxThumbGap = FMath::Max(ClipMaxThumbGap,Gap);
        ClipThumbPatchTriangles = Pad.Num()/3;
        ++ClipThumbSurfaceSamples;
    }
    if (Phase == 0) CompleteClipProbe();
}

void AFerrataPlaytest::SampleGloveClearance(int32 Phase, const FVector& Knuckle)
{
    TArray<FClearanceTube> ClipBodies[2], ClipGates[2], Lanyards, Wire;
    for (int32 Side = 0; Side < 2; ++Side)
    {
        FVector Rope[FFerrataLanyard::RopePointCount];
        if (!ReadTubeCenters(*Pawn->Tethers[Side], 0, Rope)) return;
        const FTransform Clip = Pawn->GetClipWorldPose(Side);
        FVector Body[FerrataCarabiner::BodyPointCount];
        for (int32 Point = 0; Point < FerrataCarabiner::BodyPointCount; ++Point)
            Body[Point] = Clip.TransformPosition(FerrataCarabiner::BodyPoint(Point));
        const auto GatePose = FerrataCarabiner::GetGate(Pawn->GetClipGateAngle(Side));
        const FVector Gate[2] = {Clip.TransformPosition(GatePose.Hinge), Clip.TransformPosition(GatePose.Tip)};
        const FVector Sleeve[2] = {Clip.TransformPosition(GatePose.SleeveStart), Clip.TransformPosition(GatePose.SleeveEnd)};
        AppendClearanceTube(ClipBodies[Side], Body, FerrataCarabiner::BodyRadius);
        AppendClearanceTube(ClipGates[Side], Gate, FerrataCarabiner::GateRadius);
        AppendClearanceTube(ClipGates[Side], Sleeve, FerrataCarabiner::SleeveRadius);
        AppendClearanceTube(Lanyards, Rope, FFerrataLanyard::RopeRadiusCm);
    }
    const auto& State = Pawn->Simulation().State();
    const TSet<int32> NearbySpans{State.clips[0], State.clips[1], State.clipTargetSegment-1,
                                 State.clipTargetSegment, State.clipTargetSegment+1};
    for (int32 Index : NearbySpans)
    {
        const FFerrataCableSpan* Span = Pawn->Environment->GetCableSpan(Index);
        if (!Span) continue;
        FVector Centers[FFerrataCableSpan::Pieces+1];
        for (int32 Point = 0; Point <= FFerrataCableSpan::Pieces; ++Point)
            Centers[Point] = Span->Sample(static_cast<double>(Point) / FFerrataCableSpan::Pieces);
        AppendClearanceTube(Wire, Centers, Span->RadiusCm);
    }
    const auto Sample = MakeShared<FJsonObject>();
    Sample->SetNumberField(TEXT("phase"), Phase);
    Sample->SetNumberField(TEXT("secondsSinceCommand"), State.elapsed-ClipProbeStarted);
    Sample->SetStringField(TEXT("clipGeometryMethod"), TEXT("Modeled frame, gate and sleeve tubes in the live clip pose. Webbing centerlines are read from the rendered mesh."));
    const bool bExportPose = Phase > 0 && bDetailedClipClearance
        && FParse::Param(FCommandLine::Get(), TEXT("VFGloveSurfaceExport"));
    const bool bExportDetach = bExportPose && Phase == 1 && ClipProbeIndex == 1 && bClipProbeStartedAttached
        && Pawn->ClipGripBlend[1] >= 0.948f && Pawn->ClipGripBlend[1] <= 0.962f;
    const bool bExportBindMesh = bExportPose && Phase == 2 && ClipPhaseSamples[2] == 1;
    const bool bExportVertices = bExportBindMesh || bExportDetach
        || (bExportPose && Phase == 2 && ClipOpenWireSamples == 0 && Pawn->GetClipGateAngle(ClipProbeIndex) >= 18.0);
    if (bExportDetach && !bLateDetachCaptured)
    {
        bLateDetachCaptured = true;
        const double ResumeAt = NextActionAt;
        Capture(TEXT("04_measured_right_detach_reach"));
        Actions.Last()->AsObject()->SetNumberField(TEXT("clipGripBlend"), Pawn->ClipGripBlend[1]);
        NextActionAt = ResumeAt;
    }
    if (Phase > 0 && bDetailedClipClearance)
    {
        const FTransform Clip = Pawn->GetClipWorldPose(ClipProbeIndex);
        const auto PointField = [&Sample, &Clip](const TCHAR* Name, const FVector& WorldPoint) {
            const FVector Local = Clip.InverseTransformPosition(WorldPoint);
            TArray<TSharedPtr<FJsonValue>> Coordinates;
            for (double Axis : {Local.X, Local.Y, Local.Z}) Coordinates.Add(MakeShared<FJsonValueNumber>(Axis));
            Sample->SetArrayField(Name, MoveTemp(Coordinates));
        };
        const auto RotationField = [&Sample](const TCHAR* Name, const FQuat& Rotation) {
            TArray<TSharedPtr<FJsonValue>> Coordinates;
            for (double Axis : {Rotation.X, Rotation.Y, Rotation.Z, Rotation.W}) Coordinates.Add(MakeShared<FJsonValueNumber>(Axis));
            Sample->SetArrayField(Name, MoveTemp(Coordinates));
        };
        const FVector HandTarget = Pawn->HandPoseTargets[ClipProbeIndex];
        PointField(TEXT("handTargetInClipSpaceCm"), HandTarget);
        PointField(TEXT("middleKnuckleInClipSpaceCm"), Knuckle);
        PointField(TEXT("cameraInClipSpaceCm"), Pawn->Camera->GetComponentLocation());
        PointField(TEXT("armsOriginInClipSpaceCm"), Pawn->ClimberArms->GetComponentLocation());
        RotationField(TEXT("bodyFacingInClipSpace"), Clip.GetRotation().Inverse() * Pawn->BodyFacing);
        RotationField(TEXT("clipRotationInWorld"), Clip.GetRotation());
        Sample->SetNumberField(TEXT("handGripYawDegrees"), Pawn->HandGripYaw[ClipProbeIndex]);
        Sample->SetNumberField(TEXT("handRockBlend"), Pawn->HandRockBlend[ClipProbeIndex]);
        Sample->SetNumberField(TEXT("handReachRelease"), Pawn->HandRelease[ClipProbeIndex]);
        Sample->SetNumberField(TEXT("gateAngleDegrees"), Pawn->GetClipGateAngle(ClipProbeIndex));
        const FVector IntoWall = Pawn->BodyFacing.GetForwardVector();
        double FaceDistance;
        if (Pawn->Environment->SampleClimbingSurface(HandTarget, IntoWall, FaceDistance))
            Sample->SetNumberField(TEXT("handTargetClearanceFromCliffCm"), FaceDistance);
        if (Pawn->Environment->SampleClimbingSurface(Knuckle, IntoWall, FaceDistance))
            Sample->SetNumberField(TEXT("middleKnuckleClearanceFromCliffCm"), FaceDistance);
        const FVector* ExportHandTarget = bExportPose ? &HandTarget : nullptr;
        Sample->SetArrayField(TEXT("nearbyWireInClipSpace"), NearbyClipSpaceTubes(Wire, Clip, ExportHandTarget));
        // Keep both complete chains when replaying the imported glove pose.
        Sample->SetArrayField(TEXT("nearbyLanyardsInClipSpace"), NearbyClipSpaceTubes(Lanyards, Clip, ExportHandTarget, bExportPose));
        if (bExportPose)
        {
            TArray<TSharedPtr<FJsonValue>> Lengths, TargetLengths;
            for (const FFerrataLanyard& Tether : Pawn->Lanyards)
            {
                Lengths.Add(MakeShared<FJsonValueNumber>(Tether.GetRopeLength()));
                TargetLengths.Add(MakeShared<FJsonValueNumber>(Tether.GetRopeTargetLength()));
            }
            Sample->SetArrayField(TEXT("lanyardArcLengthsCm"), MoveTemp(Lengths));
            Sample->SetArrayField(TEXT("lanyardTargetLengthsCm"), MoveTemp(TargetLengths));
        }
        Sample->SetArrayField(TEXT("nearbyOtherClipBodyInClipSpace"),
            NearbyClipSpaceTubes(ClipBodies[1 - ClipProbeIndex], Clip, ExportHandTarget));
        Sample->SetArrayField(TEXT("nearbyOtherClipGateInClipSpace"),
            NearbyClipSpaceTubes(ClipGates[1 - ClipProbeIndex], Clip, ExportHandTarget));
    }
    TArray<TSharedPtr<FJsonValue>> Gloves;
    for (int32 Side = 0; Side < 2; ++Side)
    {
        TArray<FVector> Skin, NativeVertices;
        UFerrataClimberArms& Arms = *Pawn->ClimberArms;
        const bool bExportThisHand = bExportPose && Side == ClipProbeIndex;
        if (!Arms.GetGloveSurface(Side, Skin, bExportThisHand && bExportVertices ? &NativeVertices : nullptr)) return;
        if (bExportThisHand)
        {
            const FTransform Clip = Pawn->GetClipWorldPose(Side);
            const auto Row = [](std::initializer_list<double> Values) {
                TArray<TSharedPtr<FJsonValue>> Result;
                Result.Reserve(Values.size());
                for (double Value : Values) Result.Add(MakeShared<FJsonValueNumber>(Value));
                return MakeShared<FJsonValueArray>(MoveTemp(Result));
            };
            TArray<TSharedPtr<FJsonValue>> BonePose;
            for (const FTransform& Bone : Arms.GetComponentSpaceTransforms())
            {
                const FTransform Local = (Bone * Arms.GetComponentTransform()).GetRelativeTransform(Clip);
                const FVector P = Local.GetLocation(), Scale = Local.GetScale3D();
                const FQuat Q = Local.GetRotation();
                BonePose.Add(Row({P.X, P.Y, P.Z, Q.X, Q.Y, Q.Z, Q.W, Scale.X, Scale.Y, Scale.Z}));
            }
            Sample->SetArrayField(TEXT("renderedGloveBonePoseInClipSpace"), MoveTemp(BonePose));
            Sample->SetArrayField(TEXT("ownClipFrameTubesInClipSpace"), NearbyClipSpaceTubes(ClipBodies[Side], Clip));
            Sample->SetArrayField(TEXT("ownClipGateTubesInClipSpace"), NearbyClipSpaceTubes(ClipGates[Side], Clip));
            if (bExportVertices)
            {
                TArray<TSharedPtr<FJsonValue>> Vertices;
                Vertices.Reserve(NativeVertices.Num());
                for (const FVector& Point : NativeVertices)
                {
                    const FVector Local = Clip.InverseTransformPosition(Point);
                    Vertices.Add(Row({Local.X, Local.Y, Local.Z}));
                }
                Sample->SetArrayField(TEXT("renderedGloveVerticesInClipSpaceCm"), MoveTemp(Vertices));
            }
            if (bExportBindMesh)
            {
                FFerrataGloveBindMesh Mesh;
                if (Arms.ReadGloveBindMesh(Side, Mesh))
                {
                    const auto Topology = MakeShared<FJsonObject>();
                    TArray<TSharedPtr<FJsonValue>> Names, Parents, Triangles, ThumbPad, Vertices;
                    for (FName Name : Mesh.BoneNames) Names.Add(MakeShared<FJsonValueString>(Name.ToString()));
                    for (int32 Parent : Mesh.BoneParents) Parents.Add(MakeShared<FJsonValueNumber>(Parent));
                    for (const FIntVector& T : Mesh.Triangles) Triangles.Add(Row({double(T.X), double(T.Y), double(T.Z)}));
                    for (const FIntVector& T : Mesh.ThumbPadTriangles) ThumbPad.Add(Row({double(T.X), double(T.Y), double(T.Z)}));
                    for (const auto& Influences : Mesh.VertexInfluences)
                    {
                        TArray<TSharedPtr<FJsonValue>> Weights;
                        for (const auto& Influence : Influences)
                        {
                            const FVector& P = Influence.BoneLocalPosition;
                            Weights.Add(Row({double(Influence.Bone), Influence.Weight, P.X, P.Y, P.Z}));
                        }
                        Vertices.Add(MakeShared<FJsonValueArray>(MoveTemp(Weights)));
                    }
                    Topology->SetArrayField(TEXT("boneNames"), MoveTemp(Names));
                    Topology->SetArrayField(TEXT("boneParents"), MoveTemp(Parents));
                    Topology->SetArrayField(TEXT("triangles"), MoveTemp(Triangles));
                    Topology->SetArrayField(TEXT("thumbPadTriangles"), MoveTemp(ThumbPad));
                    Topology->SetArrayField(TEXT("vertexInfluences"), MoveTemp(Vertices));
                    Sample->SetObjectField(TEXT("nativeGloveBindMesh"), Topology);
                }
            }
        }
        const FBox Bounds(Skin);
        const auto Glove = MakeShared<FJsonObject>();
        Glove->SetNumberField(TEXT("side"), Side);
        Glove->SetNumberField(TEXT("clipGripBlend"), Pawn->ClipGripBlend[Side]);
        int32 FrameTriangleContacts = 0;
        Glove->SetNumberField(TEXT("ownFrameDepthCm"),
            GlovePenetration(Skin, Bounds, ClipBodies[Side], nullptr, &FrameTriangleContacts));
        Glove->SetNumberField(TEXT("ownFrameTrianglesOver2mm"), FrameTriangleContacts);
        Glove->SetNumberField(TEXT("ownGateDepthCm"), GlovePenetration(Skin, Bounds, ClipGates[Side]));
        Glove->SetNumberField(TEXT("otherClipDepthCm"), FMath::Max(GlovePenetration(Skin, Bounds, ClipBodies[1-Side]),
                                                                 GlovePenetration(Skin, Bounds, ClipGates[1-Side])));
        Glove->SetNumberField(TEXT("lanyardDepthCm"), GlovePenetration(Skin, Bounds, Lanyards));
        FVector WireContact = FVector::ZeroVector;
        const double WireDepth = GlovePenetration(Skin, Bounds, Wire, &WireContact);
        Glove->SetNumberField(TEXT("wireDepthCm"), WireDepth);
        if (Side == ClipProbeIndex && Phase == 2)
        {
            ClipMaxCarryWireDepth = FMath::Max(ClipMaxCarryWireDepth, WireDepth);
            if (Pawn->GetClipGateAngle(Side) >= 18.0)
            {
                ++ClipOpenWireSamples;
                ClipMaxOpenWireDepth = FMath::Max(ClipMaxOpenWireDepth, WireDepth);
            }
        }
        if (bDetailedClipClearance && WireDepth > 0.0)
        {
            const FVector Local = Pawn->GetClipWorldPose(Side).InverseTransformPosition(WireContact);
            TArray<TSharedPtr<FJsonValue>> Contact;
            for (double Axis : {Local.X, Local.Y, Local.Z}) Contact.Add(MakeShared<FJsonValueNumber>(Axis));
            Glove->SetArrayField(TEXT("deepestWireContactInClipSpace"), MoveTemp(Contact));
        }
        Gloves.Add(MakeShared<FJsonValueObject>(Glove));
    }
    Sample->SetArrayField(TEXT("gloves"), Gloves);
    ClipGloveClearanceSamples.Add(MakeShared<FJsonValueObject>(Sample));
}

bool AFerrataPlaytest::CompleteClipProbe()
{
    const double Duration = Pawn->Simulation().State().elapsed - ClipProbeStarted;
    const bool bAttached = Pawn->Simulation().State().clips[ClipProbeIndex] >= 0;
    const bool bHandEndedInExpectedState = bClipProbeStartedAttached
        ? ClipPhaseSamples[1] > 0 && Pawn->IsClipInHand(ClipProbeIndex) && Pawn->GetHandSupportRow(ClipProbeIndex) == INDEX_NONE
        : ClipPhaseSamples[3] > 0 && !Pawn->IsClipInHand(ClipProbeIndex);
    const bool bValid = bHandEndedInExpectedState && ClipPhaseSamples[2] >= 2
        && ClipFirstUnexpectedMotion <= 0.5 && ClipFirstUnexpectedRotation <= 0.5
        && ClipFirstHandStep <= 12 && ClipFirstFrameMotion <= 12
        && ClipContactError <= 1 && ClipSupportError <= 1 && bClipOtherAttached
        && ClipMaxGateAngle > 10 && ClipCarryTravel > 5 && ClipMaxGateSeparation > 1 && ClipGateGeometrySamples >= 2
        && ClipThumbSurfaceSamples >= 2 && ClipGloveClearanceSamples.Num() >= ClipPhaseSamples[2]
        && ClipMaxThumbGap <= 0.5 && ClipMaxThumbPenetration <= 0.2
        && ClipMaxThumbTipBend <= 45.0 && ClipOpenWireSamples >= 2 && ClipMaxCarryWireDepth <= 0.1
        && ClipFinalGateSeparation <= 0.1
        && bClipProbeStartedAttached != bAttached;
    TSharedRef<FJsonObject> Check = MakeShared<FJsonObject>();
    Check->SetStringField(TEXT("name"), ClipProbeName);
    Check->SetNumberField(TEXT("courseIndex"), Pawn->GetActiveCourse());
    Check->SetNumberField(TEXT("row"), Pawn->Simulation().State().row);
    Check->SetNumberField(TEXT("lean"), Pawn->Simulation().State().lean);
    Check->SetNumberField(TEXT("clipIndex"), ClipProbeIndex);
    Check->SetBoolField(TEXT("passed"), bValid);
    Check->SetBoolField(TEXT("attachedAtStart"), bClipProbeStartedAttached);
    Check->SetBoolField(TEXT("attachedAfterTransfer"), bAttached);
    Check->SetBoolField(TEXT("clipHeldAfterTransfer"), Pawn->IsClipInHand(ClipProbeIndex));
    Check->SetNumberField(TEXT("firstClipFrameMotionCm"), ClipFirstFrameMotion);
    Check->SetNumberField(TEXT("firstClipFrameRotationDegrees"), ClipFirstFrameRotation);
    Check->SetNumberField(TEXT("firstClipUnexpectedMotionCm"), ClipFirstUnexpectedMotion);
    Check->SetNumberField(TEXT("firstClipUnexpectedRotationDegrees"), ClipFirstUnexpectedRotation);
    Check->SetStringField(TEXT("firstClipReference"), bClipProbeStartedAttached
        ? TEXT("The isolated lanyard advances one frame with the live placement and its neighboring cable. Motion is compared with that prediction.")
        : TEXT("The same glove must keep its grip on the first reattachment frame. Motion is the difference between successive clip-local knuckle positions."));
    Check->SetNumberField(TEXT("firstHandPoseStepCm"), ClipFirstHandStep);
    Check->SetNumberField(TEXT("maxCarryKnuckleErrorCm"), ClipContactError);
    Check->SetNumberField(TEXT("maxPlantedOtherHandErrorCm"), ClipSupportError);
    Check->SetBoolField(TEXT("otherClipStayedAttached"), bClipOtherAttached);
    Check->SetNumberField(TEXT("carryPoseSamples"), ClipPhaseSamples[2]);
    Check->SetNumberField(TEXT("maxGateAngleDegrees"), ClipMaxGateAngle);
    Check->SetNumberField(TEXT("maxGeneratedGateOpeningCm"), ClipMaxGateSeparation);
    Check->SetNumberField(TEXT("finalGeneratedGateGapCm"), ClipFinalGateSeparation);
    Check->SetNumberField(TEXT("generatedGatePoseSamples"), ClipGateGeometrySamples);
    Check->SetNumberField(TEXT("maxThumbPadSurfaceGapCm"), ClipMaxThumbGap);
    Check->SetNumberField(TEXT("maxSampledThumbPadPenetrationCm"), ClipMaxThumbPenetration);
    Check->SetNumberField(TEXT("maxThumbTipBendFromRestDegrees"), ClipMaxThumbTipBend);
    Check->SetNumberField(TEXT("openGateWireClearanceSamples"), ClipOpenWireSamples);
    Check->SetNumberField(TEXT("maxGloveWireDepthDuringCarryCm"), ClipMaxCarryWireDepth);
    Check->SetNumberField(TEXT("maxOpenGateGloveWireDepthCm"), ClipMaxOpenWireDepth);
    Check->SetNumberField(TEXT("maxClipRelativeThumbVertexStepCm"),ClipMaxThumbLocalStep);
    Check->SetNumberField(TEXT("maxClipRelativeThumbVertexSpeedCmPerSecond"),ClipMaxThumbLocalSpeed);
    Check->SetNumberField(TEXT("thumbContinuityIntervals"),ClipThumbContinuitySamples);
    Check->SetStringField(TEXT("thumbContinuityLimitation"),TEXT("Observed displacement of matching imported skin vertices between carry poses in carabiner coordinates; excludes rigid clip transport. Diagnostic only until a motion bound is calibrated; does not measure reach/return or unsampled frames."));
    Check->SetNumberField(TEXT("thumbSurfacePoseSamples"), ClipThumbSurfaceSamples);
    Check->SetNumberField(TEXT("thumbPadTriangleCount"), ClipThumbPatchTriangles);
    Check->SetArrayField(TEXT("thumbPoseDiagnostics"),ClipThumbPoseDiagnostics);
    Check->SetStringField(TEXT("gloveClearanceMethod"),
        TEXT("Continuous distances from the skinned render triangles to the modeled tube centerline segments and their radii."));
    Check->SetArrayField(TEXT("gloveClearanceSamples"), ClipGloveClearanceSamples);
    if (ClipWorstThumbPose) Check->SetObjectField(TEXT("thumbWorstGapPose"),ClipWorstThumbPose);
    Check->SetStringField(TEXT("thumbPatchSelection"), TEXT("Imported LOD0: thumb3 weight >= .5, distal segment fraction .25 to 1.25, reference normal facing the palm; no synthetic contact vertices."));
    Check->SetNumberField(TEXT("carryTravelCm"), ClipCarryTravel);
    Check->SetNumberField(TEXT("observedDurationSeconds"), Duration);
    Check->SetStringField(TEXT("limitation"), TEXT("Knuckle/spine and generated-gate checks plus selective UE CPU-skinned thumb-pad triangles versus generated sleeve triangles. Gap is triangle-to-triangle. Penetration samples pad vertices, edge midpoints and triangle centers against the sleeve radius."));
    MovementChecks.Add(MakeShared<FJsonValueObject>(Check));
    bClipProbeActive = false;
    bClipProbesPassed &= bValid;
    if (!bValid && !bDetailedClipClearance)
    {
        // Preserve the failed measured result, then replay visually without collecting more quantitative samples.
        ClipFailureMessage = FString::Printf(TEXT("Clip visual contact/continuity check failed: %s"), *ClipProbeName);
        Input(TEXT("inspect_gear_for_failed_thumb_visual"),&AFerrataPawn::InspectGear);
        if (!RequestClipTransfer(TEXT("restore_clip_for_failed_thumb_replay"), ClipProbeIndex)) return false;
        NextActionAt = Now;
        ClipFailureVisualStep = 1;
    }
    return bValid;
}

void AFerrataPlaytest::DriveMovement()
{
    if (ClipFailureVisualStep > 0)
    {
        if (ClipFailureVisualStep == 1 && !HasPendingClipTransfers() && Now >= NextActionAt)
        {
            if (!RequestClipTransfer(TEXT("reproduce_failed_thumb_transfer_visual_only"), ClipProbeIndex)) return;
            ClipFailureVisualStep = 2;
        }
        else if (ClipFailureVisualStep == 2 && Pawn->GetClipVisualPhase(ClipProbeIndex) == 2
            && Pawn->GetClipGateAngle(ClipProbeIndex) > 5)
        {
            Capture(TEXT("04_thumb_contact_failure_carry"));
            ClipFailureVisualStep = 3;
        }
        else if ((ClipFailureVisualStep == 3 || ClipFailureVisualStep == 2)
            && !HasPendingClipTransfers() && Now >= NextActionAt)
            Finish(false,ClipFailureMessage);
        return;
    }
    if (!bMovementInitialized)
    {
        if (Now < NextActionAt || !CheckSettledHands(TEXT("initial_staple_grip"))) return;
        bMovementInitialized = true;
    }
    if (MovementStep == 3 && bMovementProbeActive && MovementIntermediateSamples[0] > 0)
    {
        if (!CompleteMovementProbe(true)) return;
        Input(TEXT("release_during_hand_reach"), &AFerrataPawn::ReleaseHold);
        MovementStep = 4;
        return;
    }
    if (MovementStep == 9 && MovementRapidCount < EarlyVisibilityRow
        && Pawn->Simulation().State().elapsed - MovementCommandElapsed >= 0.25)
    {
        if (bMovementProbeActive && !CompleteMovementProbe(true)) return;
        const FString Name = FString::Printf(TEXT("sustained_up_%d"), MovementRapidCount+1);
        BeginMovementProbe(*Name, &AFerrataPawn::MoveUp);
        ++MovementRapidCount;
        return;
    }
    if (MovementStep == 11)
    {
        if (!CaptureMovementVisual(TEXT("04_movement"), bMovementLeadCaptured, bMovementFollowerCaptured)) return;
        MovementStep = 12;
    }
    if (MovementStep == 18)
    {
        if (!CaptureMovementVisual(TEXT("04_neutral_up"), bNeutralUpCaptured[0], bNeutralUpCaptured[1])) return;
        MovementStep = 19;
    }
    if (MovementStep == 21)
    {
        if (!CaptureMovementVisual(TEXT("04_neutral_down"), bNeutralDownCaptured[0], bNeutralDownCaptured[1])) return;
        MovementStep = 35;
    }
    if (MovementStep == 13 && Pawn->GetHandReachPhase() > 0
        && Pawn->Simulation().State().elapsed - MovementVisualStarted >= 0.07)
    {
        if (!RequestClipTransfer(TEXT("detach_left_during_reach"), 0)) return;
        NextActionAt = Now + 0.08;
        MovementStep = 14;
        return;
    }
    if (MovementStep == 14 && Now >= NextActionAt)
    {
        if (!Pawn->IsClipTransferPending(0))
        { Finish(false,TEXT("Repeated clip input did not reach an active transfer.")); return; }
        if (!RequestClipTransfer(TEXT("queue_reattach_left_during_transfer"), 0)) return;
        NextActionAt = Now;
        MovementStep = 15;
        return;
    }
    const int32 VisualSide = MovementStep == 27 ? 0 : MovementStep == 32 ? 1 : INDEX_NONE;
    if (VisualSide != INDEX_NONE && Pawn->GetClipVisualPhase(VisualSide) == 2)
    {
        const double Gate = Pawn->GetClipGateAngle(VisualSide);
        if (Gate <= 1 && !bClosedGripCaptured[VisualSide])
        {
            bClosedGripCaptured[VisualSide] = true;
            const double ResumeAt = NextActionAt;
            Capture(VisualSide == 0 ? TEXT("04_clip_left_closed_grip") : TEXT("04_clip_right_closed_grip"));
            NextActionAt = ResumeAt;
            return;
        }
        if (Gate > 5)
        {
            Capture(VisualSide == 0 ? TEXT("04_clip_carry_contact") : TEXT("04_clip_right_carry_contact"));
            ++MovementStep;
            return;
        }
    }
    if (MovementStep == 34 && !bLatePickupCaptured && Pawn->GetClipVisualPhase(1) == 1
        && Pawn->ClipGripBlend[1] >= 0.93f && Pawn->ClipGripBlend[1] < 1.f)
    {
        bLatePickupCaptured = true;
        const double ResumeAt = NextActionAt;
        Capture(TEXT("04_clip_right_late_pickup"));
        Actions.Last()->AsObject()->SetNumberField(TEXT("clipGripBlend"), Pawn->ClipGripBlend[1]);
        NextActionAt = ResumeAt;
        return;
    }
    if (bMovementProbeActive || bClipProbeActive || HasPendingClipTransfers() || Now < NextActionAt) return;
    if (MovementStep == 0)
    {
        const TCHAR* Names[] = {TEXT("measure_up"), TEXT("measure_second_up"), TEXT("measure_down"), TEXT("measure_up_after_reversal")};
        void (AFerrataPawn::*Commands[])() = {&AFerrataPawn::MoveUp, &AFerrataPawn::MoveUp, &AFerrataPawn::MoveDown, &AFerrataPawn::MoveUp};
        if (MovementMove < 4)
        {
            BeginMovementProbe(Names[MovementMove], Commands[MovementMove]);
            ++MovementMove;
        }
        else
        {
            BeginMovementProbe(TEXT("fall_interrupt_prefix_up"), &AFerrataPawn::MoveUp);
            MovementStep = 3;
        }
    }
    else if (MovementStep == 3)
        Finish(false, TEXT("No intermediate pose observed before the fall-interruption check."));
    else if (MovementStep == 4)
    {
        const auto& State = Pawn->Simulation().State();
        if (State.phase == vf::ClimbPhase::Falling) return;
        if (State.phase != vf::ClimbPhase::Arrested || Pawn->GetHandReachPhase() != 0 || State.falls != 1)
        { Finish(false, TEXT("Fall did not cancel the staged reach and arrest safely.")); return; }
        Input(TEXT("recover_after_interrupted_reach"), &AFerrataPawn::Recover);
        MovementStep = 5;
    }
    else if (MovementStep == 5)
    {
        if (!CheckSettledHands(TEXT("recovery_resets_targets"))) return;
        Input(TEXT("pause_before_restart"), &AFerrataPawn::Back);
        MovementStep = 6;
    }
    else if (MovementStep == 6)
    {
        if (Pawn->Screen != EFerrataScreen::Paused) { Finish(false,TEXT("Expected pause before restart.")); return; }
        Input(TEXT("return_to_courses"), &AFerrataPawn::Back);
        MovementStep = 7;
    }
    else if (MovementStep == 7)
    {
        if (Pawn->Screen != EFerrataScreen::Courses) { Finish(false,TEXT("Expected courses before restart.")); return; }
        Input(TEXT("restart_after_interrupted_reach"), &AFerrataPawn::Confirm);
        MovementStep = 8;
    }
    else if (MovementStep == 8)
    {
        if (!CheckSettledHands(TEXT("restart_resets_targets"))) return;
        const auto& State = Pawn->Simulation().State();
        if (State.row != 0 || State.lean != 0 || State.falls != 0 || Pawn->Simulation().AttachedCount() != 2)
        { Finish(false,TEXT("Restart did not restore initial simulation state.")); return; }
        BeginMovementProbe(TEXT("sustained_up_1"), &AFerrataPawn::MoveUp);
        MovementRapidCount = 1;
        MovementStep = 9;
    }
    else if (MovementStep == 9)
    {
        if (MovementRapidCount != EarlyVisibilityRow)
        { Finish(false,TEXT("Sustained input stopped before the required rapid advances.")); return; }
        const auto& State = Pawn->Simulation().State();
        if (State.row != EarlyVisibilityRow || State.lean != 0 || State.falls != 0 || Pawn->Simulation().AttachedCount() != 2
            || !bObservedSplitGrip)
        { Finish(false,TEXT("Sustained-input checks ended at an unexpected simulation state.")); return; }
        // Restart left the ordinary gameplay camera neutral; do not invoke gear inspection yet.
        if (!CheckNeutralRungVisibility(TEXT("movement_early_neutral_rungs"))) return;
        if (!CheckSettledHands(TEXT("sustained_inputs_settle_latest_hold"))) return;
        Capture(TEXT("04_neutral_settled_early"));
        MovementStep = 17;
    }
    else if (MovementStep == 10)
    {
        if (const UCameraComponent* Camera = Pawn->FindComponentByClass<UCameraComponent>())
        {
            MovementInspectionView = Camera->GetComponentRotation();
            const FVector ClipCenter = (Pawn->GetClipWorldPose(0).GetLocation() + Pawn->GetClipWorldPose(1).GetLocation()) * 0.5;
            FRotator GearAim = (ClipCenter - Camera->GetComponentLocation()).Rotation();
            GearAim.Pitch = FMath::Clamp(GearAim.Pitch, -80.0, 80.0);
            bMovementInspectionViewObserved = Pawn->bInspectGear
                && FMath::Abs(FRotator::NormalizeAxis(MovementInspectionView.Yaw - GearAim.Yaw)) <= 0.25
                && FMath::Abs(FRotator::NormalizeAxis(MovementInspectionView.Pitch - GearAim.Pitch)) <= 0.5;
            if (WaitForPoseToSettle(bMovementInspectionViewObserved, CameraSettleDeadline)) return;
        }
        Input(TEXT("visual_reach_down"), &AFerrataPawn::MoveDown);
        MovementVisualStarted = Pawn->Simulation().State().elapsed;
        MovementStep = 11;
    }
    else if (MovementStep == 12)
    {
        const UCameraComponent* Camera = Pawn->FindComponentByClass<UCameraComponent>();
        const FRotator View = Camera ? Camera->GetComponentRotation() : FRotator::ZeroRotator;
        const FRotator Focus=Pawn->RouteView();
        const bool bCameraReturned = Camera && bMovementInspectionViewObserved
            && !Pawn->bInspectGear && Pawn->bFollowRouteView && Pawn->HeadPeek.Size() <= 0.2
            && FMath::Abs(FRotator::NormalizeAxis(View.Yaw-Focus.Yaw)) <= 0.25
            && FMath::Abs(FRotator::NormalizeAxis(View.Pitch-Focus.Pitch)) <= 0.5;
        if (bMovementInspectionViewObserved && WaitForPoseToSettle(bCameraReturned, CameraSettleDeadline)) return;
        TSharedRef<FJsonObject> Check = MakeShared<FJsonObject>();
        Check->SetStringField(TEXT("name"), TEXT("movement_exits_inspection_camera"));
        Check->SetBoolField(TEXT("passed"), bCameraReturned);
        Check->SetNumberField(TEXT("inspectionYawDegrees"), MovementInspectionView.Yaw);
        Check->SetNumberField(TEXT("inspectionPitchDegrees"), MovementInspectionView.Pitch);
        Check->SetNumberField(TEXT("settledYawDegrees"), View.Yaw);
        Check->SetNumberField(TEXT("settledPitchDegrees"), View.Pitch);
        Check->SetBoolField(TEXT("inspectionAimedAtGear"), bMovementInspectionViewObserved);
        Check->SetNumberField(TEXT("remainingHeadPeekCm"), Pawn->HeadPeek.Size());
        MovementChecks.Add(MakeShared<FJsonValueObject>(Check));
        if (!bCameraReturned)
        { Finish(false,TEXT("Accepted movement did not return the actual camera from gear inspection to normal gameplay framing.")); return; }
        Input(TEXT("start_reach_for_repeated_clip_input"), &AFerrataPawn::MoveDown);
        MovementVisualStarted = Pawn->Simulation().State().elapsed;
        MovementStep = 13;
    }
    else if (MovementStep == 13)
        Finish(false,TEXT("Clip-during-reach check did not observe an active reach."));
    else if (MovementStep == 15)
    {
        if (!CheckSettledHands(TEXT("repeated_clip_during_reach_resets_targets"))) return;
        if (Pawn->Simulation().AttachedCount() != 2)
        { Finish(false,TEXT("The queued reattach did not restore both clips after the reach.")); return; }
        Input(TEXT("return_to_visual_finish_hold"), &AFerrataPawn::MoveUp);
        NextActionAt = Now + 0.7;
        MovementStep = 16;
    }
    else if (MovementStep == 16)
    {
        if (!CheckSettledHands(TEXT("final_visual_hold_settled"))) return;
        BeginClipProbe(TEXT("clip_detach_carry_contact"));
        MovementStep = 22;
    }
    else if (MovementStep == 17)
    {
        Input(TEXT("neutral_visual_up"), &AFerrataPawn::MoveUp);
        MovementVisualStarted = Pawn->Simulation().State().elapsed;
        MovementStep = 18;
    }
    else if (MovementStep == 19)
    {
        Input(TEXT("neutral_visual_reversal"), &AFerrataPawn::MoveDown);
        MovementStep = 20;
    }
    else if (MovementStep == 20)
    {
        Input(TEXT("neutral_visual_down"), &AFerrataPawn::MoveDown);
        MovementVisualStarted = Pawn->Simulation().State().elapsed;
        MovementStep = 21;
    }
    else if (MovementStep == 35)
    {
        if ((!bNeutralDownCaptured[0] && !bNeutralDownCaptured[1]) || (!bNeutralUpCaptured[0] && !bNeutralUpCaptured[1]))
            Record(TEXT("neutral_visual_motion_frame_missing; measured_reach_checks_separate"));
        Input(TEXT("return_to_inspection_start"),&AFerrataPawn::MoveUp);
        MovementStep=36;
    }
    else if (MovementStep == 36)
    {
        Input(TEXT("inspect_gear_for_movement_visuals"), &AFerrataPawn::InspectGear);
        MovementStep = 10;
    }
    else if (MovementStep == 22)
    {
        BeginClipProbe(TEXT("clip_attach_carry_contact"));
        MovementStep = 23;
    }
    else if (MovementStep == 23)
    {
        if (!CheckSettledHands(TEXT("clip_contact_checks_return_to_rung"))) return;
        BeginClipProbe(TEXT("clip_right_detach_carry_contact"), 1);
        MovementStep = 30;
    }
    else if (MovementStep == 30)
    {
        BeginClipProbe(TEXT("clip_right_attach_carry_contact"), 1);
        MovementStep = 31;
    }
    else if (MovementStep == 31)
    {
        if (!CheckSettledHands(TEXT("clip_right_checks_return_to_rung"))) return;
        Input(TEXT("inspect_gear_for_clip_visual"), &AFerrataPawn::InspectGear);
        MovementStep = 26;
    }
    else if (MovementStep == 26)
    {
        if (!RequestClipTransfer(TEXT("visual_only_clip_detach"), 0)) return;
        MovementStep = 27;
    }
    else if (MovementStep == 27)
        Finish(false, TEXT("No carry pose observed for the separate clipping visual capture."));
    else if (MovementStep == 28)
    {
        if (!RequestClipTransfer(TEXT("restore_clip_after_visual_capture"), 0)) return;
        MovementStep = 29;
    }
    else if (MovementStep == 29)
    {
        if (!CheckSettledHands(TEXT("clip_visual_pass_return_to_rung"))) return;
        if (!RequestClipTransfer(TEXT("visual_only_right_clip_detach"), 1)) return;
        MovementStep = 32;
    }
    else if (MovementStep == 32)
        Finish(false, TEXT("No carry pose observed for the separate right clipping visual capture."));
    else if (MovementStep == 33)
    {
        if (!RequestClipTransfer(TEXT("restore_right_clip_after_visual_capture"), 1)) return;
        MovementStep = 34;
    }
    else if (MovementStep == 34)
    {
        if (!CheckSettledHands(TEXT("clip_right_visual_pass_return_to_rung"))) return;
        const auto& State = Pawn->Simulation().State();
        Finish(bClipProbesPassed && State.row == EarlyVisibilityRow-1 && State.lean == 0 && State.falls == 0 && Pawn->Simulation().AttachedCount() == 2,
            bClipProbesPassed ? TEXT("Measured planted hands on separate staples, rapid input, reversal, fall recovery, queued clipping during movement and both gloves' carry contact.")
                : TEXT("One or more measured glove transfers failed contact or continuity."));
    }
}

void AFerrataPlaytest::CaptureRockfallFlight()
{
    if (!Pawn->Environment || !Pawn->Camera) return;
    const auto& Event = Pawn->Environment->GetRockfallEvent();
    const bool bAftershock = Scenario == TEXT("tremor");
    if (!Event.bActive || Event.Age < (bAftershock ? 0.43 : 0.62)
        || Event.Age > (bAftershock ? 0.67 : 1.10)) return;
    auto* Controller = Cast<APlayerController>(Pawn->GetController());
    if (!Controller) return;
    int32 Width = 0, Height = 0;
    Controller->GetViewportSize(Width, Height);
    const FTransform& Section = Pawn->Environment->GetActorTransform();
    const FVector Eye = Pawn->Camera->GetComponentLocation();
    const FCollisionQueryParams Visibility(SCENE_QUERY_STAT(FerrataReplayRockfall), true, Pawn);
    int32 VisibleFragments = 0;
    for (int32 I = 0; I < FerrataRockfall::MainFragments; ++I)
    {
        const auto& Fragment = Event.Fragments[I];
        if (!Fragment.bVisible || Fragment.bSettled) continue;
        const FVector Center = Section.TransformPosition(Fragment.Position);
        FVector2D Pixel;
        if (Controller->ProjectWorldLocationToScreen(Center, Pixel)
            && Pixel.X >= 0 && Pixel.Y >= 0 && Pixel.X < Width && Pixel.Y < Height
            && !GetWorld()->LineTraceTestByChannel(Eye, Center, ECC_Visibility, Visibility))
            ++VisibleFragments;
    }
    if (VisibleFragments < 2) return;
    bRockfallCaptured = true;
    const double ResumeInputAt = NextActionAt;
    Capture(bAftershock ? TEXT("04_aftershock_debris") : TEXT("04_rockfall_through_the_stance"));
    NextActionAt = ResumeInputAt;
    const TSharedPtr<FJsonObject> Entry = Actions.Last()->AsObject();
    Entry->SetNumberField(TEXT("rockfallAgeSeconds"), Event.Age);
    Entry->SetNumberField(TEXT("unoccludedMainFragmentsInView"), VisibleFragments);
    Entry->SetNumberField(TEXT("sampledRockfallOrigins"), Event.FittedOrigins);
}

bool AFerrataPlaytest::CheckRockfallFinished()
{
    const auto& Event = Pawn->Environment->GetRockfallEvent();
    if (Event.bActive) { NextActionAt = Now + 0.1; return false; }
    if (!bRockfallCaptured || Event.Impacts < 1 || Event.ChipsReleased < 1
        || Algo::AnyOf(Event.Fragments, [](const auto& Fragment) { return Fragment.bVisible; }))
    {
        Finish(false, TEXT("Expected visible moving rock, surface impacts, breakup, and cleanup after the warned hazard."));
        return false;
    }
    Record(TEXT("rockfall_fragments_contacted_surfaces_and_cleared"));
    const TSharedPtr<FJsonObject> Entry = Actions.Last()->AsObject();
    Entry->SetNumberField(TEXT("rockfallAgeSeconds"), Event.Age);
    Entry->SetNumberField(TEXT("rockfallSurfaceImpacts"), Event.Impacts);
    Entry->SetNumberField(TEXT("rockfallBreakupChips"), Event.ChipsReleased);
    return true;
}

bool AFerrataPlaytest::CheckInsectVisual(bool bActive)
{
    const auto* Environment = Cast<AFerrataEnvironment>(UGameplayStatics::GetActorOfClass(this, AFerrataEnvironment::StaticClass()));
    if (!Environment) { Finish(false, TEXT("Missing environment during insect visual check.")); return false; }
    TArray<UInstancedStaticMeshComponent*> Components;
    Environment->GetComponents(Components);
    int32 Checked = 0;
    for (const auto* Component : Components)
    {
        const bool bBody = Component->GetFName() == TEXT("InsectBodies");
        if (!bBody && Component->GetFName() != TEXT("InsectWings")) continue;
        if (Component->GetInstanceCount() != (bActive ? (bBody ? 8 : 16) : 0)
            || Component->IsVisible() != bActive)
        { Finish(false, TEXT("Insect instances were missing during the warning or remained after it ended.")); return false; }
        ++Checked;
    }
    if (Checked != 2) { Finish(false, TEXT("Missing insect body/wing components.")); return false; }
    Record(bActive ? TEXT("insect_instances_visible") : TEXT("insect_instances_cleared"));
    return true;
}

void AFerrataPlaytest::CaptureTransferGate(int32 Side, const FVector& AperturePoint)
{
    APlayerController* Controller = Cast<APlayerController>(Pawn->GetController());
    int32 Width = 0, Height = 0;
    FVector2D GatePixel;
    if (Controller) Controller->GetViewportSize(Width, Height);
    const bool bProjected = Controller && Controller->GetViewTarget() == Pawn
        && Pawn->bInspectGear && Width > 0 && Height > 0
        && Controller->ProjectWorldLocationToScreen(AperturePoint, GatePixel);
    const FVector2D GateInViewport = bProjected ? FVector2D(GatePixel.X / Width, GatePixel.Y / Height) : FVector2D(-1, -1);
    if (!bProjected || GateInViewport.X < 0.1 || GateInViewport.X > 0.9
        || GateInViewport.Y < 0.1 || GateInViewport.Y > 0.8)
    {
        Finish(false, TEXT("The ordinary gear inspection view did not frame the active gate."));
        return;
    }
    const FVector Eye = Pawn->Camera->GetComponentLocation();
    const FRotator Aim = Pawn->Camera->GetComponentRotation();
    const bool bClothesBlock = MeshBlocksSight(Pawn->ClimberArms->GetClothesMesh(), Eye, AperturePoint);
    const bool bHarnessBlocks = MeshBlocksSight(Pawn->Harness, Eye, AperturePoint);
    bOpenGateVisible[Side] = !bClothesBlock && !bHarnessBlocks;
    Record(TEXT("open_gate_framed_by_gear_inspection"));
    const TSharedPtr<FJsonObject> Entry = Actions.Last()->AsObject();
    Entry->SetNumberField(TEXT("side"), Side);
    Entry->SetNumberField(TEXT("cameraXcm"),Eye.X);
    Entry->SetNumberField(TEXT("cameraYcm"),Eye.Y);
    Entry->SetNumberField(TEXT("cameraZcm"),Eye.Z);
    Entry->SetNumberField(TEXT("gateXcm"),AperturePoint.X);
    Entry->SetNumberField(TEXT("gateYcm"),AperturePoint.Y);
    Entry->SetNumberField(TEXT("gateZcm"),AperturePoint.Z);
    Entry->SetNumberField(TEXT("yawDegrees"),Aim.Yaw);
    Entry->SetNumberField(TEXT("pitchDegrees"),Aim.Pitch);
    Entry->SetNumberField(TEXT("fieldOfViewDegrees"),Pawn->Camera->FieldOfView);
    Entry->SetNumberField(TEXT("gateViewportX"),GateInViewport.X);
    Entry->SetNumberField(TEXT("gateViewportY"),GateInViewport.Y);
    Entry->SetBoolField(TEXT("clothesBlockGate"), bClothesBlock);
    Entry->SetBoolField(TEXT("harnessBlocksGate"), bHarnessBlocks);
    Capture(Side == 0 ? TEXT("04_wire_at_open_gate") : TEXT("04_right_wire_at_open_gate"));
}

void AFerrataPlaytest::SamplePhysicalTransfer()
{
    const uint32 PoseVersion = Pawn->GetGearPoseVersion();
    if (TransferPoseVersion == PoseVersion) return;
    TransferPoseVersion = PoseVersion;
    const auto& State = Pawn->Simulation().State();
    int32 Side = INDEX_NONE, Phase = 0, SpanIndex = INDEX_NONE;
    for (int32 I = 0; I < 2; ++I)
    {
        const int32 VisualPhase = Pawn->GetClipVisualPhase(I);
        const int32 WireSpan = Pawn->GetClipTransferSpan(I);
        if (VisualPhase == 0 || WireSpan == INDEX_NONE) continue;
        if (Side != INDEX_NONE)
        { Finish(false,TEXT("Queued clip commands animated both hands at once.")); return; }
        Side = I;
        Phase = VisualPhase;
        SpanIndex = WireSpan;
    }
    for (int32 I = 0; I < 2; ++I)
        if (I != Side && State.clips[I] != TransferCommittedSegments[I])
        { Finish(false,TEXT("Attachment changed without an active rendered gate transfer.")); return; }

    FPhysicalTransfer& Transfer = PhysicalTransfer;
    if (Side == INDEX_NONE)
    {
        if (Transfer.Side != INDEX_NONE && !Transfer.bCommitted && !HasPendingClipTransfers())
            Finish(false,TEXT("The gate returned to idle without completing the requested transfer."));
        if (Transfer.bCommitted) Transfer = {};
        return;
    }
    if (Transfer.Side != Side || Transfer.Span != SpanIndex || (Transfer.bCommitted && Phase == 1 && Transfer.Phase != 1))
    {
        if (Transfer.Side != INDEX_NONE && !Transfer.bCommitted)
        { Finish(false,TEXT("Another transfer started before the active gate had committed.")); return; }
        Transfer = {};
        Transfer.Side = Side;
        Transfer.Span = SpanIndex;
        Transfer.bAttaching = TransferCommittedSegments[Side] < 0;
        Transfer.Started = State.elapsed;
    }
    Transfer.Phase = Phase;
    if (Transfer.bCommitted) return;

    const FFerrataCableSpan* Span = Pawn->Environment ? Pawn->Environment->GetCableSpan(SpanIndex) : nullptr;
    UProceduralMeshComponent& Mesh = *Pawn->Gear[Side];
    const FProcMeshSection* Gate = Mesh.GetProcMeshSection(1);
    const FProcMeshSection* Body = Mesh.GetProcMeshSection(0);
    constexpr int32 RingSize = 10;
    if (!Span || !Gate || !Body || Gate->ProcVertexBuffer.Num() != 2*RingSize || Body->ProcVertexBuffer.Num() < RingSize)
    { Finish(false,TEXT("The gate crossing probe requires the actual cable span and rendered carabiner rings.")); return; }
    const auto RingCenter = [](const FProcMeshSection& Section, int32 Offset)
    {
        FVector Center = FVector::ZeroVector;
        for (int32 I = 0; I < RingSize; ++I)
            Center += FVector(Section.ProcVertexBuffer[Offset+I].Position);
        return Center / RingSize;
    };
    const FVector Hinge = RingCenter(*Gate,0), Lip = RingCenter(*Body,0);
    const FVector Chord = Lip-Hinge;
    const FVector Outside = FVector::CrossProduct(Chord,FVector::ForwardVector).GetSafeNormal();
    FTransferGateSample Current;
    Current.GateOpening = FVector::Distance(RingCenter(*Gate,RingSize),Lip);
    const FTransform Clip = Pawn->GetClipWorldPose(Side);
    FVector A = Clip.InverseTransformPosition(Span->Sample(0));
    double Nearest = FMath::Square(14.0);
    for (int32 I = 1; I <= FFerrataCableSpan::Pieces; ++I)
    {
        const FVector B = Clip.InverseTransformPosition(Span->Sample(static_cast<double>(I)/FFerrataCableSpan::Pieces));
        if ((A.X <= 0 && B.X >= 0) || (A.X >= 0 && B.X <= 0))
        {
            const FVector AB = B-A;
            if (!FMath::IsNearlyZero(AB.X))
            {
                const FVector Point = A + AB * (-A.X/AB.X);
                const double Score = FVector::DistSquared(Point,(Hinge+Lip)*0.5);
                if (Score < Nearest)
                {
                    Nearest = Score;
                    Current.bCableInPlane = true;
                    Current.CablePoint = Point;
                    Current.CableAxis = AB.GetSafeNormal();
                    Current.SignedDistance = FVector::DotProduct(Point-Hinge,Outside);
                }
            }
        }
        A = B;
    }

    const double CableRadius = Span->RadiusCm;
    const double OpenMouth = 2*CableRadius+0.05;
    const bool bChanged = State.clips[Side] != TransferCommittedSegments[Side];
    const bool bOpen = Current.bCableInPlane && Current.GateOpening >= OpenMouth;
    const double Direction = Transfer.bAttaching ? -1.0 : 1.0;
    if (bOpen)
    {
        const FVector Station = Clip.TransformPosition(Current.CablePoint);
        if (Transfer.OpenSamples == 0) Transfer.ThreadingStation = Station;
        Transfer.MaxThreadingDrift = FMath::Max(Transfer.MaxThreadingDrift, FVector::Distance(Station, Transfer.ThreadingStation));
        ++Transfer.OpenSamples;
        if (!bChanged && Direction*Current.SignedDistance < 0) Transfer.bOpenedBeforeCommit = true;
    }
    const FTransferGateSample& Last = Transfer.Last;
    if (bOpen && Last.bCableInPlane && Last.GateOpening >= OpenMouth
        && Direction*Last.SignedDistance < 0 && Direction*Current.SignedDistance >= 0)
    {
        const double Fraction = Last.SignedDistance / (Last.SignedDistance-Current.SignedDistance);
        const FVector Crossing = FMath::Lerp(Last.CablePoint,Current.CablePoint,Fraction);
        const FVector Axis = FMath::Lerp(Last.CableAxis,Current.CableAxis,Fraction).GetSafeNormal();
        const double Along = FVector::DotProduct(Crossing-Hinge,Chord)/Chord.SizeSquared();
        if (Along > 0 && Along < 1 && FMath::Abs(Axis.X) >= 0.8 && FMath::Abs(Last.GateOpening-Current.GateOpening) <= 0.1)
        {
            Transfer.CrossingClearance = CableClearanceAtGate(Mesh,Crossing,Axis,CableRadius);
            if (TransferStep == ETransferReplayStep::CheckBurst && !Transfer.bAttaching && Transfer.CrossingClearance > 0.025)
            {
                CaptureTransferGate(Side, Clip.TransformPosition(Crossing));
                if (bFinished) return;
            }
        }
    }
    Transfer.Last = Current;
    if (!bChanged) return;

    // For an oblique wire the footprint in the plane can be larger than its radius.
    const double RequiredSide = CableRadius/FMath::Max(0.5,FMath::Abs(Current.CableAxis.X)) - 0.02;
    const bool bCorrectSide = Current.bCableInPlane && Direction*Current.SignedDistance >= RequiredSide;
    const bool bCorrectGate = Transfer.bAttaching ? Current.GateOpening <= 0.1 : bOpen;
    const int32 ExpectedSpan = Transfer.bAttaching ? SpanIndex : INDEX_NONE;
    bool bOrder = true;
    if (TransferStep == ETransferReplayStep::CheckBurst)
    {
        bOrder = BurstCommits < 4 && Side == BurstCommits/2 && Transfer.bAttaching == (BurstCommits%2 == 1);
        ++BurstCommits;
    }
    const bool bPass = Transfer.bOpenedBeforeCommit && Transfer.CrossingClearance > 0.025 && Transfer.MaxThreadingDrift < 0.25
        && bCorrectSide && bCorrectGate && bOrder && State.clips[Side] == ExpectedSpan;
    TSharedRef<FJsonObject> Evidence = MakeShared<FJsonObject>();
    Evidence->SetBoolField(TEXT("passed"),bPass);
    Evidence->SetNumberField(TEXT("courseIndex"),Pawn->GetActiveCourse());
    Evidence->SetNumberField(TEXT("side"),Side);
    Evidence->SetNumberField(TEXT("span"),SpanIndex);
    Evidence->SetBoolField(TEXT("attaching"),Transfer.bAttaching);
    Evidence->SetNumberField(TEXT("cableDiameterCm"),2*CableRadius);
    Evidence->SetBoolField(TEXT("commandOrderCorrect"),bOrder);
    Evidence->SetBoolField(TEXT("observedOpenGateBeforeCommit"),Transfer.bOpenedBeforeCommit);
    Evidence->SetNumberField(TEXT("openGatePoseSamples"),Transfer.OpenSamples);
    Evidence->SetNumberField(TEXT("crossingClearanceCm"),Transfer.CrossingClearance);
    Evidence->SetNumberField(TEXT("maxCableStationDriftCm"),Transfer.MaxThreadingDrift);
    Evidence->SetNumberField(TEXT("signedCableDistanceAtCommitCm"),Current.SignedDistance);
    Evidence->SetNumberField(TEXT("requiredClearSideDistanceCm"),RequiredSide);
    Evidence->SetNumberField(TEXT("gateOpeningAtCommitCm"),Current.GateOpening);
    Evidence->SetNumberField(TEXT("secondsFromFirstRenderedFrame"),State.elapsed-Transfer.Started);
    PhysicalTransferChecks.Add(MakeShared<FJsonValueObject>(Evidence));
    if (!bPass)
    { Finish(false,TEXT("Clip engagement did not follow the rendered cable crossing, gate position or command order.")); return; }
    TransferCommittedSegments[Side] = State.clips[Side];
    Transfer.bCommitted = true;
    Record(Transfer.bAttaching ? TEXT("observed_closed_attachment") : TEXT("observed_cable_cleared_gate"));
}

void AFerrataPlaytest::DriveTransferReplay()
{
    const auto& Sim = Pawn->Simulation();
    const auto& State = Sim.State();
    switch (TransferStep)
    {
        case ETransferReplayStep::Approach:
            if (Now < NextActionAt) return;
            if (State.phase != vf::ClimbPhase::Climbing || State.falls != 0 || Sim.AttachedCount() != 2)
            { Finish(false,TEXT("The gate replay could not begin on a sound hold with two seated clips.")); return; }
            if (State.row < ProtectedReleaseRow)
            {
                MoveAlongRoute(TEXT("approach_gate_replay_hold"));
                return;
            }
            for (int32 Side = 0; Side < 2; ++Side) TransferCommittedSegments[Side] = State.clips[Side];
            bTrackTransfers = true;
            Input(TEXT("inspect_gates"),&AFerrataPawn::InspectGear);
            TransferStep = bRestartedTransferReplay ? ETransferReplayStep::DetachBoth : ETransferReplayStep::QueueBurst;
            return;

        case ETransferReplayStep::QueueBurst:
            if (Now < NextActionAt) return;
            if (!RequestClipTransfer(TEXT("burst_Q_detach"),0) || !RequestClipTransfer(TEXT("burst_Q_attach"),0)
                || !RequestClipTransfer(TEXT("burst_E_detach"),1) || !RequestClipTransfer(TEXT("burst_E_attach"),1)) return;
            if (!Pawn->IsClipTransferPending(0) || !Pawn->IsClipTransferPending(1))
            { Finish(false,TEXT("The rapid Q/Q/E/E burst did not retain work for both clips.")); return; }
            TransferStep = ETransferReplayStep::CheckBurst;
            return;

        case ETransferReplayStep::CheckBurst:
            if (bRecordTransferFrames && !FScreenshotRequest::IsScreenshotRequested())
            {
                // Use the normal gear view and keep the numbered gate evidence captures.
                const FString Frame = FString::Printf(TEXT("clip_frame_%06llu.png"), GFrameCounter);
                FScreenshotRequest::RequestScreenshot(FPaths::Combine(OutputDirectory, Frame), true, false);
            }
            if (HasPendingClipTransfers()) return;
            if (BurstCommits != 4 || Sim.AttachedCount() != 2 || State.falls != 0)
            { Finish(false,TEXT("The four queued commands did not detach and reattach each clip in order.")); return; }
            if (!bOpenGateVisible[0] || !bOpenGateVisible[1])
            { Finish(false,TEXT("Climber clothing or the harness blocked the open gate in the gear inspection view.")); return; }
            Record(TEXT("rapid_Q_Q_E_E_committed_in_order"));
            Capture(TEXT("04_gear_at_rest"));
            TransferStep = ETransferReplayStep::DetachBoth;
            return;

        case ETransferReplayStep::DetachBoth:
            if (HasPendingClipTransfers() || Now < NextActionAt) return;
            if (!RequestClipTransfer(TEXT("unclip_left_for_engagement_fall"),0)
                || !RequestClipTransfer(TEXT("unclip_right_for_engagement_fall"),1)) return;
            TransferStep = ETransferReplayStep::BeginAttach;
            return;

        case ETransferReplayStep::BeginAttach:
            if (HasPendingClipTransfers()) return;
            if (Sim.AttachedCount() != 0)
            { Finish(false,TEXT("Expected two detached clips before the engagement-fall test.")); return; }
            if (!RequestClipTransfer(TEXT("begin_unprotected_reattach"),0)) return;
            TransferStep = ETransferReplayStep::Release;
            return;

        case ETransferReplayStep::Release:
            if (bRestartedTransferReplay)
            {
                if (State.clips[0] < 0 && Pawn->IsClipTransferPending(0)) return;
                if (State.clips[0] < 0 || State.clips[1] >= 0 || Pawn->GetClipGateAngle(0) > 0.1)
                { Finish(false,TEXT("The protected release must occur on the first closed engagement of the left clip alone.")); return; }
                bReleasedProtected = true;
                Input(TEXT("release_after_closed_engagement"),&AFerrataPawn::ReleaseHold);
            }
            else
            {
                if (Sim.AttachedCount() != 0 || !Pawn->IsClipTransferPending(0))
                { Finish(false,TEXT("The pre-engagement release did not find a pending transfer with zero attachments.")); return; }
                const FTransferGateSample& Gate = PhysicalTransfer.Last;
                const auto* Span = Pawn->Environment->GetCableSpan(PhysicalTransfer.Span);
                if (!Span || PhysicalTransfer.Side != 0 || !Gate.bCableInPlane || PhysicalTransfer.CrossingClearance <= 0.025
                    || Gate.SignedDistance >= 0 || Gate.GateOpening < 2*Span->RadiusCm) return;
                if (!RequestClipTransfer(TEXT("queue_right_reattach_before_fall"),1)) return;
                Input(TEXT("release_before_gate_engagement"),&AFerrataPawn::ReleaseHold);
                const TSharedPtr<FJsonObject> Evidence = Actions.Last()->AsObject();
                Evidence->SetNumberField(TEXT("signedCableDistanceAtReleaseCm"),Gate.SignedDistance);
                Evidence->SetNumberField(TEXT("gateOpeningAtReleaseCm"),Gate.GateOpening);
                Evidence->SetNumberField(TEXT("crossingClearanceCm"),PhysicalTransfer.CrossingClearance);
            }
            if (State.phase != vf::ClimbPhase::Falling)
            { Finish(false,TEXT("Releasing the hold did not start the engagement test fall.")); return; }
            TransferStep = ETransferReplayStep::ObserveFall;
            return;

        case ETransferReplayStep::ObserveFall:
            if ((!bReleasedProtected && Sim.AttachedCount() != 0)
                || (bReleasedProtected && (State.clips[0] < 0 || State.clips[1] >= 0)))
            { Finish(false,TEXT("A pending command changed the committed attachments after the fall began.")); return; }
            if (State.phase == vf::ClimbPhase::Falling)
            {
                if (Pawn->GetGearPoseVersion() != TransferPoseVersion && HasPendingClipTransfers())
                    Finish(false,TEXT("The first rendered fall pose kept pending clip work."));
                return;
            }
            if (HasPendingClipTransfers() || State.falls != 1)
            { Finish(false,TEXT("The fall did not cancel all pending clip work.")); return; }
            if (bReleasedProtected)
            {
                if (State.phase != vf::ClimbPhase::Arrested || State.clips[0] < 0 || State.clips[1] >= 0)
                { Finish(false,TEXT("The freshly closed attachment failed to arrest the fall.")); return; }
                if (LanyardSamples.Loaded == 0) return;
                Finish(PhysicalTransferChecks.Num() == 9,TEXT("Queued Q/Q/E/E transferred in order. Open unengaged clips gave no protection, and the closed engaged clip arrested the later fall."));
            }
            else
            {
                if (State.phase != vf::ClimbPhase::Dead || Sim.AttachedCount() != 0)
                { Finish(false,TEXT("A pending attachment incorrectly protected the fall before engagement.")); return; }
                Capture(TEXT("04_fall_before_engagement"));
                TransferStep = ETransferReplayStep::Restart;
            }
            return;

        case ETransferReplayStep::Restart:
            if (Now < NextActionAt) return;
            bTrackTransfers = false;
            PhysicalTransfer = {};
            bRestartedTransferReplay = true;
            Input(TEXT("restart_for_closed_engagement_fall"),&AFerrataPawn::Confirm);
            TransferStep = ETransferReplayStep::Approach;
            return;
    }
}

bool AFerrataPlaytest::SaveCampaignCheckpoint(int32 NextCourse) const
{
    TSharedRef<FJsonObject> Cue = MakeShared<FJsonObject>();
    Cue->SetNumberField(TEXT("nextCourse"), NextCourse);
    Cue->SetArrayField(TEXT("actions"), Actions);
    Cue->SetArrayField(TEXT("gates"), PhysicalTransferChecks);
    TArray<TSharedPtr<FJsonValue>> Images;
    for (const FString& Image : Screenshots)
    {
        if (IFileManager::Get().FileSize(*Image) <= 0) return false;
        Images.Add(MakeShared<FJsonValueString>(FPaths::GetCleanFilename(Image)));
    }
    Cue->SetArrayField(TEXT("captures"), Images);
    FString JSON;
    FJsonSerializer::Serialize(Cue, TJsonWriterFactory<>::Create(&JSON));
    return FFileHelper::SaveStringToFile(JSON, *FPaths::Combine(OutputDirectory, TEXT("unlock.json")));
}

bool AFerrataPlaytest::LoadCampaignCheckpoint()
{
    FString JSON;
    TSharedPtr<FJsonObject> Cue;
    const TArray<TSharedPtr<FJsonValue>> *PriorActions = nullptr, *Images = nullptr, *Gates = nullptr;
    double NextCourse = INDEX_NONE;
    if (!FFileHelper::LoadFileToString(JSON, *FPaths::Combine(OutputDirectory, TEXT("unlock.json")))
        || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(JSON), Cue) || !Cue
        || !Cue->TryGetNumberField(TEXT("nextCourse"), NextCourse) || NextCourse != Pawn->GetActiveCourse()
        || !Cue->TryGetArrayField(TEXT("actions"), PriorActions) || !Cue->TryGetArrayField(TEXT("captures"), Images)
        || !Cue->TryGetArrayField(TEXT("gates"), Gates) || PriorActions->IsEmpty() || Images->IsEmpty()) return false;
    for (const auto& Path : *Images)
    {
        const FString Filename = Path->AsString();
        if (Filename.IsEmpty() || FPaths::GetCleanFilename(Filename) != Filename) return false;
        Screenshots.Add(FPaths::Combine(OutputDirectory, Filename));
    }
    Actions = *PriorActions;
    PhysicalTransferChecks = *Gates;
    EarlierGateChecks = PhysicalTransferChecks.Num();
    return true;
}

void AFerrataPlaytest::DriveCampaign()
{
    const auto& Sim = Pawn->Simulation();
    const auto& State = Sim.State();
    const UFerrataProgress* Progress = Pawn->Progress;
    if (!Progress) { Finish(false, TEXT("Campaign progression subsystem is missing.")); return; }
    if (Pawn->GetActiveCourse() == FerrataCourses::Penarruscos)
    {
        DrivePenarruscos();
        return;
    }
    if (Pawn->GetActiveCourse() == FerrataCourses::Socueva)
    {
        DriveSocueva();
        return;
    }
    if (Pawn->GetActiveCourse() == FerrataCourses::Valdeon)
    {
        DriveValdeon();
        return;
    }
    if (Pawn->GetActiveCourse() == FerrataCourses::Sorrosal)
    {
        DriveSorrosal();
        return;
    }
    const bool bFullCampaign = bWholeCampaign || Scenario == TEXT("sorrosal") || Scenario == TEXT("valdeon");

    if (Pawn->GetActiveCourse() == FerrataCourses::Camaleno)
    {
        switch (Stage)
        {
        case 0:
            IFileManager::Get().Delete(*FPaths::Combine(OutputDirectory, TEXT("unlock.json")));
            if (Pawn->Screen != EFerrataScreen::Region || Progress->CanEnter(FerrataCourses::Pandillo))
            { Finish(false, TEXT("A fresh game must begin in the region selector with Pandillo locked.")); return; }
            if (bWholeCampaign)
            {
                if (Progress->GetStatus(FerrataCourses::Camaleno) != EFerrataCourseStatus::Available)
                { Finish(false, TEXT("Camaleño must be available to a fresh climber.")); return; }
                for (int32 Course = FerrataCourses::Pandillo; Course < FerrataCourses::Count; ++Course)
                    if (Progress->GetStatus(Course) != EFerrataCourseStatus::Locked)
                    { Finish(false, TEXT("Only Camaleño may be available in the fresh campaign.")); return; }
            }
            Capture(TEXT("01_northern_spain"));
            break;
        case 1: Input(TEXT("confirm_region"), &AFerrataPawn::Confirm); break;
        case 2: Input(TEXT("select_locked_pandillo"), &AFerrataPawn::MoveDown); break;
        case 3:
            if (Pawn->SelectedCourse != FerrataCourses::Pandillo)
            { Finish(false, TEXT("The second course did not appear in order in the selector.")); return; }
            Input(TEXT("try_locked_pandillo"), &AFerrataPawn::Confirm);
            if (Pawn->bCourseTravelPending || Pawn->Screen != EFerrataScreen::Courses || Pawn->MenuMessage.IsEmpty())
            { Finish(false, TEXT("Pandillo must reject entry before first completion.")); return; }
            Capture(TEXT("02_pandillo_locked"));
            break;
        case 4: Input(TEXT("select_camaleno"), &AFerrataPawn::MoveUp); break;
        case 5:
            Input(TEXT("launch_camaleno"), &AFerrataPawn::Confirm);
            if (bFullCampaign)
            {
                for (int32 Side = 0; Side < 2; ++Side) TransferCommittedSegments[Side] = State.clips[Side];
                bTrackTransfers = true;
            }
            break;
        case 6:
            if (State.phase == vf::ClimbPhase::Complete && Pawn->Screen == EFerrataScreen::Result)
            {
                const int32 Expected = 4 * (static_cast<int32>(Sim.Anchors().size()) - 2);
                if (!Progress->CanEnter(FerrataCourses::Pandillo) || Progress->CanEnter(FerrataCourses::Sorrosal)
                    || Progress->GetBestSeconds(FerrataCourses::Camaleno) <= 0
                    || (bFullCampaign && PhysicalTransferChecks.Num() != Expected))
                { Finish(false, TEXT("Camaleño completion must unlock Pandillo and leave Sorrosal locked after safe transfers.")); return; }
                Capture(TEXT("03_camaleno_completed"));
            }
            else
            {
                if (Pawn->Screen != EFerrataScreen::Climbing || State.phase != vf::ClimbPhase::Climbing)
                    Finish(false, TEXT("The replay could not complete the first course without a fall."));
                else Navigate();
                return;
            }
            break;
        case 7: Input(TEXT("return_to_courses"), &AFerrataPawn::Back); break;
        case 8: Input(TEXT("select_unlocked_pandillo"), &AFerrataPawn::MoveDown); break;
        case 9: Capture(TEXT("04_pandillo_unlocked")); break;
        case 10:
            Record(TEXT("select_pandillo_for_level_travel"));
            if (!SaveCampaignCheckpoint(FerrataCourses::Pandillo)) { Finish(false, TEXT("The first course unlock replay evidence was incomplete.")); return; }
            Input(TEXT("start_unlocked_pandillo"), &AFerrataPawn::Confirm);
            if (!Pawn->bCourseTravelPending) { Finish(false, TEXT("The unlocked course could not be opened.")); return; }
            break;
        default: return; // The next map starts its own replay actor.
        }
        ++Stage;
        return;
    }

    if (Stage == 0)
    {
        const FFerrataCableSpan* Cable = Pawn->Environment ? Pawn->Environment->GetCableSpan(0) : nullptr;
        if (!LoadCampaignCheckpoint() || !Progress->IsCompleted(FerrataCourses::Camaleno)
            || Progress->IsCompleted(FerrataCourses::Pandillo) || Progress->CanEnter(FerrataCourses::Sorrosal)
            || Pawn->Screen != EFerrataScreen::Climbing || !Cable || !FMath::IsNearlyEqual(Cable->RadiusCm, 0.50)
            || !Pawn->Environment->IsFittedSceneReady())
        { Finish(false, TEXT("Level travel did not start the researched Pandillo course with retained progress and its 10 mm cable.")); return; }
        bool bWaterfallBuilt = false;
        TArray<UProceduralMeshComponent*> Meshes;
        Pawn->Environment->GetComponents(Meshes);
        for (const UProceduralMeshComponent* Mesh : Meshes)
            if (Mesh->GetFName() == TEXT("AgualtoWaterfall") && Mesh->GetNumSections() > 0) bWaterfallBuilt = true;
        if (!bWaterfallBuilt)
        { Finish(false, TEXT("The Agualto waterfall did not load in the playable scene.")); return; }
        for (int32 Side = 0; Side < 2; ++Side) TransferCommittedSegments[Side] = State.clips[Side];
        bTrackTransfers = true;
        if (Scenario == TEXT("pandillo") && FParse::Param(FCommandLine::Get(), TEXT("VFClipClearanceDetail")))
        {
            bDetailedClipClearance = true;
            bPandilloRightClipCheck = true;
            const auto* Wall = FindObjectFast<UProceduralMeshComponent>(Pawn->Environment, TEXT("PandilloRockFace"));
            if (const auto* Material = Wall ? Wall->GetMaterial(0) : nullptr)
            {
                Record(TEXT("pandillo_clearance_scene"));
                Actions.Last()->AsObject()->SetStringField(TEXT("wallMaterial"), Material->GetPathName());
            }
        }
        Capture(TEXT("05_pandillo_departure"));
        Stage = 1;
        return;
    }
    if (Stage == 1 && State.phase == vf::ClimbPhase::Complete && Pawn->Screen == EFerrataScreen::Result)
    {
        const int32 ExpectedTransfers = 4 * (static_cast<int32>(Sim.Anchors().size()) - 2);
        if (State.falls != 0 || !bTraverseCaptured || !bPandilloDescentCaptured || VistaCaptureStep != 6
            || PhysicalTransferChecks.Num() - EarlierGateChecks != ExpectedTransfers || !Progress->IsCompleted(FerrataCourses::Pandillo)
            || Progress->GetBestSeconds(FerrataCourses::Pandillo) <= 0 || !Progress->CanEnter(FerrataCourses::Sorrosal)
            || Progress->CanEnter(FerrataCourses::Valdeon))
        { Finish(false, TEXT("Pandillo completion lacked the traverse, descent, physical clip transfers, or separate course record.")); return; }
        if (!bFullCampaign)
        {
            Finish(true, TEXT("Camaleño completion unlocked Pandillo. Traversed both equipped walls, the ledge and descent with measured clip passages and separate course records."));
            return;
        }
        Stage = 2;
        Capture(TEXT("10_pandillo_completed"));
        return;
    }
    if (Stage >= 2)
    {
        switch (Stage)
        {
        case 2: Input(TEXT("return_to_courses"), &AFerrataPawn::Back); break;
        case 3: Input(TEXT("select_unlocked_sorrosal"), &AFerrataPawn::MoveDown); break;
        case 4: Capture(TEXT("11_sorrosal_unlocked")); break;
        case 5:
            Record(TEXT("select_sorrosal_for_level_travel"));
            if (Pawn->SelectedCourse != FerrataCourses::Sorrosal || !SaveCampaignCheckpoint(FerrataCourses::Sorrosal))
            { Finish(false, TEXT("Sorrosal selection or unlock checkpoint was incomplete.")); return; }
            Input(TEXT("start_unlocked_sorrosal"), &AFerrataPawn::Confirm);
            if (!Pawn->bCourseTravelPending) { Finish(false, TEXT("The unlocked Sorrosal map did not open.")); return; }
            break;
        default: return;
        }
        ++Stage;
        return;
    }
    if (State.phase != vf::ClimbPhase::Climbing || State.falls != 0)
    { Finish(false, TEXT("Unexpected fall or termination while climbing Pandillo.")); return; }

    if ((State.row == vf::pandillo::LedgeStart - 4 && VistaCaptureStep < 3)
        || (State.row == vf::pandillo::Crest && VistaCaptureStep < 6))
    {
        if (VistaCaptureStep % 3 == 1)
            Capture(VistaCaptureStep == 1 ? TEXT("06_pandillo_valley") : TEXT("08_pandillo_waterfall"));
        else Input(TEXT("toggle_pandillo_vista"), &AFerrataPawn::ViewVista);
        ++VistaCaptureStep;
        return;
    }
    if (bPandilloRightClipCheck && State.row == vf::pandillo::LedgeStart - 4 && PandilloRightClipStep < 6)
    {
        DrivePandilloRightClip();
        return;
    }
    if (State.row == vf::pandillo::LedgeStart + 4 && !bTraverseCaptured)
    {
        if (!CheckSettledHands(TEXT("pandillo_ledge_hand_contact"))) return;
        Capture(TEXT("07_pandillo_traverse"));
        bTraverseCaptured = true;
        return;
    }
    if (State.row == vf::pandillo::DescentStart + 2 && !bPandilloDescentCaptured)
    {
        if (Sim.NextDirection(1).vertical != -1 || !CheckSettledHands(TEXT("pandillo_downclimb_hand_contact"))) return;
        Capture(TEXT("09_pandillo_descent"));
        bPandilloDescentCaptured = true;
        return;
    }
    Navigate();
}

void AFerrataPlaytest::DrivePandilloRightClip()
{
    const auto& Sim = Pawn->Simulation();
    const auto& State = Sim.State();
    const int32 Target = Sim.SegmentAt(State.row);
    const auto RequestRightTransfer = [this](const TCHAR* Name)
    {
        if (!bDetailedClipClearance) return RequestClipTransfer(Name, 1);
        BeginClipProbe(Name, 1);
        return !bFinished;
    };
    switch (PandilloRightClipStep)
    {
    case 0:
        if (!Sim.AtAnchor() || State.clips[0] != Target - 1 || State.clips[1] != Target - 1)
        { Finish(false, TEXT("The right-first test needs both clips on the incoming wire.")); return; }
        Input(TEXT("inspect_pandillo_right_clip"), &AFerrataPawn::InspectGear);
        break;
    case 1:
        if (!RequestRightTransfer(TEXT("release_pandillo_right_before_left"))) return;
        break;
    case 2:
        if (HasPendingClipTransfers()) return;
        if (State.clips[0] != Target - 1 || State.clips[1] >= 0)
        { Finish(false, TEXT("The left clip must stay attached to the incoming wire during the right release.")); return; }
        PandilloRightClipFreedAt = State.elapsed;
        break;
    case 3:
        if (State.elapsed < PandilloRightClipFreedAt + 1.0) return;
        bPandilloRightClipHeld = CheckHeldClip(1, TEXT("pandillo_right_clip_held"));
        Capture(TEXT("06_pandillo_right_clip_held"));
        break;
    case 4:
        if (!bPandilloRightClipHeld)
        { Finish(false, TEXT("The right glove did not keep its grip on the detached Pandillo clip.")); return; }
        if (!RequestRightTransfer(TEXT("attach_pandillo_right_before_left"))) return;
        break;
    case 5:
        if (HasPendingClipTransfers()) return;
        if (State.clips[1] != Target)
        { Finish(false, TEXT("The right clip did not engage the next span.")); return; }
        Input(TEXT("finish_pandillo_right_clip_inspection"), &AFerrataPawn::InspectGear);
        break;
    }
    ++PandilloRightClipStep;
}

void AFerrataPlaytest::DriveSorrosal()
{
    namespace Layout = vf::sorrosal;
    const auto& Sim = Pawn->Simulation();
    const auto& State = Sim.State();
    UFerrataProgress* Progress = Pawn->Progress;
    const bool bLocalReview = Scenario == TEXT("sorrosal-section");
    const bool bUnlocksValdeon = bWholeCampaign || Scenario == TEXT("valdeon");
    if (Stage == 0)
    {
        if (bLocalReview && Pawn->Screen == EFerrataScreen::Region)
        {
            // The section-only replay uses the same isolated game instance as the other automated runs.
            if (!Progress->RecordCompletion(FerrataCourses::Camaleno, 120.0f)
                || !Progress->RecordCompletion(FerrataCourses::Pandillo, 120.0f))
            { Finish(false, TEXT("Could not initialize isolated review progress.")); return; }
            Input(TEXT("seed_review_prerequisites_and_confirm_region"), &AFerrataPawn::Confirm);
            return;
        }
        if (bLocalReview && Pawn->Screen == EFerrataScreen::Courses)
        {
            Input(TEXT("start_sorrosal_section"), &AFerrataPawn::Confirm);
            if (Pawn->Screen != EFerrataScreen::Climbing) Finish(false, TEXT("Sorrosal could not start from the native menu."));
            return;
        }
        if ((!bLocalReview && !LoadCampaignCheckpoint()) || !Progress->CanEnter(FerrataCourses::Sorrosal)
            || Progress->IsCompleted(FerrataCourses::Sorrosal) || Pawn->Screen != EFerrataScreen::Climbing
            || !Pawn->Environment || !Pawn->Environment->IsFittedSceneReady() || !Pawn->Environment->GetCableSpan(0))
        { Finish(false, TEXT("Sorrosal did not load its fitted route, geology, water and retained progression.")); return; }
        for (int32 Side = 0; Side < 2; ++Side) TransferCommittedSegments[Side] = State.clips[Side];
        bTrackTransfers = true;
        Capture(TEXT("12_sorrosal_approach"));
        Stage = 1;
        return;
    }

    if (State.phase == vf::ClimbPhase::Complete && (Pawn->Screen == EFerrataScreen::Result
        || (bUnlocksValdeon && ScenarioStep >= 7)))
    {
        const int32 Expected = 4 * (static_cast<int32>(Sim.Anchors().size()) - 2);
        if (State.falls != 0 || ScenarioStep < 6 || PhysicalTransferChecks.Num() - EarlierGateChecks != Expected
            || (!bLocalReview && !bSorrosalCrosswindBraced)
            || !Progress->IsCompleted(FerrataCourses::Sorrosal) || !Progress->CanEnter(FerrataCourses::Valdeon)
            || Progress->CanEnter(FerrataCourses::Valdeon + 1)
            || Progress->GetBestSeconds(FerrataCourses::Sorrosal) <= 0)
        { Finish(false, TEXT("Sorrosal completion lacked feature evidence, verified transfers or separate best time.")); return; }
        if (ScenarioStep == 6)
        {
            ++ScenarioStep;
            NextActionAt = Now + 0.8;
            return;
        }
        if (bUnlocksValdeon)
        {
            switch (ScenarioStep++)
            {
            case 7: Input(TEXT("return_to_courses"), &AFerrataPawn::Back); return;
            case 8: Input(TEXT("select_unlocked_valdeon"), &AFerrataPawn::MoveDown); return;
            case 9: Capture(TEXT("17_valdeon_unlocked")); return;
            case 10:
                Record(TEXT("select_valdeon_for_level_travel"));
                if (Pawn->SelectedCourse != FerrataCourses::Valdeon || !SaveCampaignCheckpoint(FerrataCourses::Valdeon))
                { Finish(false, TEXT("Valdeón selection or unlock checkpoint was incomplete.")); return; }
                Input(TEXT("start_unlocked_valdeon"), &AFerrataPawn::Confirm);
                if (!Pawn->bCourseTravelPending) Finish(false, TEXT("The unlocked Valdeón map did not open."));
                return;
            default: return;
            }
        }
        Finish(true, bLocalReview
            ? TEXT("Sorrosal completed through the fixed ladder, enclosed tunnel and cable bridge with measured gate transfers.")
            : TEXT("Camaleño, Pandillo and Sorrosal completed in order. Verified the ladder, tunnel, cable bridge and gate transfers."));
        return;
    }
    if (State.phase != vf::ClimbPhase::Climbing || State.falls != 0)
    { Finish(false, TEXT("Unexpected fall or termination in the Sorrosal replay.")); return; }

    if (State.hazard == vf::HazardKind::Wind)
    {
        if (!Layout::IsBridge(State.row) || Sim.AttachedCount() != 2)
        { Finish(false, TEXT("Sorrosal crosswind must arrive on the cable bridge with both clips attached.")); return; }
        if (!State.braced)
        {
            Input(TEXT("brace_on_sorrosal_bridge"), &AFerrataPawn::Brace);
            bSorrosalCrosswindBraced = State.braced;
        }
        return;
    }

    if (State.row == Layout::LadderMiddle && ScenarioStep < 4)
    {
        switch (ScenarioStep)
        {
        case 0:
        {
            const FFerrataStaplePlacement* Rung = Pawn->FittedHardware.Staples.Find(State.row);
            if (!Rung || Rung->bDrawStaple)
            { Finish(false, TEXT("The fixed ladder did not supply its own native rung geometry.")); return; }
            if (!CheckSettledHands(TEXT("sorrosal_ladder_rung"))) return;
            Capture(TEXT("13_sorrosal_ladder"));
            break;
        }
        case 1: Input(TEXT("look_across_sorrosal_waterfall"), &AFerrataPawn::ViewVista); break;
        case 2:
        {
            const bool bFacingFalls = Pawn->bViewVista && Pawn->Camera->GetComponentRotation().Equals(Pawn->VistaView(), 0.8);
            if (WaitForPoseToSettle(bFacingFalls, CameraSettleDeadline)) return;
            if (!bFacingFalls)
            { Finish(false, TEXT("The climber's waterfall view did not settle on the upper drop.")); return; }
            if (FParse::Param(FCommandLine::Get(), TEXT("VFSorrosalFlowCheck")))
            {
                const float Expected = State.condition == vf::AttemptCondition::Wet ? 0.68f : 0.02f;
                for (const FName Part : {FName(TEXT("SorrosalUpperFall")), FName(TEXT("SorrosalLowerFall")),
                    FName(TEXT("SorrosalShelfPool")), FName(TEXT("SorrosalUpperSpray"))})
                {
                    const auto* Mesh = FindObjectFast<UProceduralMeshComponent>(Pawn->Environment, Part);
                    float Wetness = 0.0f;
                    if (!Mesh || !Mesh->GetMaterial(0) || !Mesh->GetMaterial(0)->GetScalarParameterValue(
                            FMaterialParameterInfo(TEXT("Wetness")), Wetness) || !FMath::IsNearlyEqual(Wetness, Expected))
                    { Finish(false, TEXT("Sorrosal water did not receive the current weather.")); return; }
                }
                Record(TEXT("sorrosal_water_responds_to_weather"));
                Actions.Last()->AsObject()->SetNumberField(TEXT("waterWetness"), Expected);
            }
            Capture(TEXT("14_sorrosal_waterfall"));
            break;
        }
        case 3: Input(TEXT("return_to_sorrosal_ladder"), &AFerrataPawn::ViewVista); break;
        }
        ++ScenarioStep;
        return;
    }
    if (State.row == Layout::TunnelMiddle && ScenarioStep == 4)
    {
        const FVector Eye = Pawn->Camera->GetComponentLocation();
        FHitResult Roof;
        FCollisionQueryParams Query(SCENE_QUERY_STAT(FerrataTunnelRoof), true, Pawn);
        if (!Pawn->TunnelLamp->IsVisible() || !GetWorld()->LineTraceSingleByChannel(Roof, Eye, Eye + FVector(0, 0, 300),
            ECC_Visibility, Query) || !Roof.GetComponent() || Roof.GetComponent()->GetFName() != TEXT("SorrosalTunnel"))
        { Finish(false, TEXT("The middle of the tunnel requires an enclosed rock roof and the playable headlamp.")); return; }
        Record(TEXT("sorrosal_tunnel_roof_hit"));
        Actions.Last()->AsObject()->SetNumberField(TEXT("roofClearanceCm"), Roof.Distance);
        Capture(TEXT("15_sorrosal_tunnel"));
        ++ScenarioStep;
        return;
    }
    if (State.row == Layout::BridgeFirst && CaptureBridgeBank(TEXT("sorrosal_near_bank_fittings"),
        ToUnrealVector(Layout::BridgeNear), ToUnrealVector(Layout::BridgeFar))) return;
    if (State.row == Layout::BridgeLast && CaptureBridgeBank(TEXT("sorrosal_far_bank_fittings"),
        ToUnrealVector(Layout::BridgeFar), ToUnrealVector(Layout::BridgeNear))) return;
    if (State.row == Layout::BridgeMiddle && ScenarioStep == 5)
    {
        const auto Foot = Layout::WalkingFloor(State.row);
        const FVector Center(Foot.x, Foot.y, Foot.z);
        const FVector Eye = Pawn->Camera->GetComponentLocation();
        FHitResult Cable;
        FCollisionQueryParams Query(SCENE_QUERY_STAT(FerrataBridgeFooting), true, Pawn);
        if (FVector::DistSquared2D(Eye, Center) > FMath::Square(22.0)
            || !GetWorld()->SweepSingleByChannel(Cable, Center + FVector(0,0,28), Center - FVector(0,0,10),
                FQuat::Identity, ECC_Visibility, FCollisionShape::MakeSphere(3.0), Query)
            || !Cable.GetComponent() || Cable.GetComponent()->GetFName() != TEXT("SorrosalBridge"))
        { Finish(false, TEXT("The climber did not cross over the actual cable bridge footing.")); return; }
        Record(TEXT("sorrosal_bridge_foot_cable_hit"));
        Actions.Last()->AsObject()->SetNumberField(TEXT("eyeAboveFootingCm"), Eye.Z - Cable.ImpactPoint.Z);
        Capture(TEXT("16_sorrosal_cable_bridge"));
        ++ScenarioStep;
        return;
    }
    Navigate();
}

bool AFerrataPlaytest::CheckValdeonBridge(int32 Bridge)
{
    namespace Route = vf::valdeon;
    const auto& State = Pawn->Simulation().State();
    const double Station = Route::BridgeT(State.row);
    const double Deflection = Pawn->Environment->GetBridgeDeflection(Bridge);
    const auto Foot = Route::BridgeDeck(Bridge, Station, 0, Deflection);
    const FVector Center(Foot.x, Foot.y, Foot.z);
    const UProceduralMeshComponent* Deck = Pawn->Environment->GetBridgeDeck(Bridge);
    FCollisionQueryParams Query(SCENE_QUERY_STAT(ValdeonTreadSupport), true, Pawn);
    FHitResult Tread;
    if (!Deck || Deflection < 1.0 || Route::BridgeIndex(State.row) != Bridge
        || FVector::Dist2D(Pawn->CameraPosition, Center) > 24.0
        || !GetWorld()->SweepSingleByChannel(Tread, Center + FVector(0, 0, 30), Center - FVector(0, 0, 12),
            FQuat::Identity, ECC_Visibility, FCollisionShape::MakeSphere(4.0), Query)
        || Tread.GetComponent() != Deck || FMath::Abs(Tread.ImpactPoint.Z - Center.Z) > 7.0)
    {
        Finish(false, TEXT("The loaded Valdeón deck did not support the climber at its measured tread height."));
        return false;
    }

    const int32 Count = Route::Bridge(Bridge).tread_count;
    const double GapT = (FMath::FloorToInt32(Station * Count) + 1) / static_cast<double>(Count);
    const auto GapP = Route::BridgeDeck(Bridge, GapT, 0, Deflection);
    const FVector Gap(GapP.x, GapP.y, GapP.z);
    FHitResult BetweenTreads;
    if (GetWorld()->LineTraceSingleByChannel(BetweenTreads, Gap + FVector(0, 0, 22), Gap - FVector(0, 0, 16),
            ECC_Visibility, Query) && BetweenTreads.GetComponent() == Deck)
    {
        Finish(false, TEXT("Bridge footing collision blocks the visible gap between treads."));
        return false;
    }

    const int32 Span = Pawn->Simulation().SegmentAt(State.row);
    const FFerrataCableSpan* Cable = Pawn->Environment->GetCableSpan(Span);
    const auto Safety = Route::BridgeSafety(Bridge, Station);
    if (!Cable || !FMath::IsNearlyEqual(Cable->VerticalSagCm, Route::Bridge(Bridge).safety_sag)
        || FVector::Distance(Cable->Sample(Station), FVector(Safety.x, Safety.y, Safety.z)) > 2.0
        || State.clips[0] != Span || State.clips[1] != Span)
    {
        Finish(false, TEXT("Both clips must follow the bridge's separately anchored safety rope."));
        return false;
    }

    Record(Bridge == 0 ? TEXT("valdeon_timber_tread_and_gap") : TEXT("valdeon_grating_tread_and_gap"));
    TSharedPtr<FJsonObject> Evidence = Actions.Last()->AsObject();
    Evidence->SetNumberField(TEXT("deckDeflectionCm"), Deflection);
    Evidence->SetNumberField(TEXT("eyeAboveTreadCm"), Pawn->CameraPosition.Z - Tread.ImpactPoint.Z);
    Evidence->SetNumberField(TEXT("safetyAboveTreadCm"), Cable->Sample(Station).Z - Tread.ImpactPoint.Z);
    if (Bridge == 0)
    {
        Query.AddIgnoredComponent(Deck);
        FHitResult Bottom;
        if (!GetWorld()->LineTraceSingleByChannel(Bottom, Center - FVector(0, 0, 130), Center - FVector(0, 0, 4000),
                ECC_Visibility, Query) || Center.Z - Bottom.ImpactPoint.Z < 2500)
        {
            Finish(false, TEXT("The Cares is not visible through the open bridge span at believable depth."));
            return false;
        }
        Evidence->SetNumberField(TEXT("caresBedBelowDeckCm"), Center.Z - Bottom.ImpactPoint.Z);
        TArray<UProceduralMeshComponent*> Surfaces;
        Pawn->Environment->GetComponents(Surfaces);
        UProceduralMeshComponent* River = nullptr;
        for (UProceduralMeshComponent* Surface : Surfaces)
            if (Surface->GetFName() == TEXT("ValdeonCaresRiver")) { River = Surface; break; }
        const FProcMeshSection* Water = River ? River->GetProcMeshSection(0) : nullptr;
        if (!Water || !River->IsVisible() || Water->ProcIndexBuffer.Num() < 3)
        {
            Finish(false, TEXT("The Cares water surface is missing from the rendered scene."));
            return false;
        }
        const FVector A(Water->ProcVertexBuffer[Water->ProcIndexBuffer[0]].Position);
        const FVector B(Water->ProcVertexBuffer[Water->ProcIndexBuffer[1]].Position);
        const FVector C(Water->ProcVertexBuffer[Water->ProcIndexBuffer[2]].Position);
        if (FVector::CrossProduct(C - A, B - A).Z <= 0)
        {
            Finish(false, TEXT("The river surface winding would face away from the bridge."));
            return false;
        }
        Evidence->SetBoolField(TEXT("riverFacesUpward"), true);
    }
    return true;
}

void AFerrataPlaytest::DriveValdeonFalls()
{
    namespace Route = vf::valdeon;
    const auto& Sim = Pawn->Simulation();
    const auto& State = Sim.State();
    if (State.row < Route::BridgeMiddle(0)) { Navigate(); return; }
    if (HasPendingClipTransfers()) return;
    switch (ScenarioStep)
    {
    case 0:
        if (!CheckValdeonBridge(0)) return;
        Input(TEXT("lean_off_wet_timber"), &AFerrataPawn::MoveRight);
        break;
    case 1:
        Input(TEXT("misstep_on_wet_timber_while_attached"), &AFerrataPawn::MoveUp);
        if (State.phase != vf::ClimbPhase::Falling || State.falls != 1 || Sim.AttachedCount() != 2)
        { Finish(false, TEXT("The wet bridge misstep did not start a protected fall.")); return; }
        break;
    case 2:
        if (State.phase == vf::ClimbPhase::Falling) return;
        if (State.phase != vf::ClimbPhase::Arrested || State.fallDistance < 25 || State.fallDistance > 130)
        { Finish(false, TEXT("Bridge fall did not arrest locally below the sagging cable.")); return; }
        if (LanyardSamples.Loaded < 10) return;
        Capture(TEXT("22_wet_bridge_local_arrest"));
        break;
    case 3: Input(TEXT("recover_to_wet_tread"), &AFerrataPawn::Recover); break;
    case 4: if (!RequestClipTransfer(TEXT("unclip_left_on_bridge"), 0)) return; break;
    case 5: if (!RequestClipTransfer(TEXT("unclip_right_on_bridge"), 1)) return; break;
    case 6:
        if (Sim.AttachedCount() != 0 || State.phase != vf::ClimbPhase::Climbing)
        { Finish(false, TEXT("Standing on a sound tread must be safe while unclipped.")); return; }
        Capture(TEXT("23_stand_unclipped_on_bridge"));
        break;
    case 7: MoveAlongRoute(TEXT("step_centrally_while_unclipped")); break;
    case 8:
        if (State.row != Route::BridgeMiddle(0) + 1 || State.phase != vf::ClimbPhase::Climbing || State.falls != 1)
        { Finish(false, TEXT("A centred step on a wet tread should be safe while unclipped.")); return; }
        Input(TEXT("lean_beyond_bridge_tread"), &AFerrataPawn::MoveLeft);
        break;
    case 9:
        Input(TEXT("misstep_on_wet_timber_unprotected"), &AFerrataPawn::MoveUp);
        if (State.phase != vf::ClimbPhase::Falling || State.falls != 2 || Sim.AttachedCount() != 0)
        { Finish(false, TEXT("The unclipped fall must follow the loss of wet footing.")); return; }
        break;
    case 10:
        if (State.phase == vf::ClimbPhase::Falling) return;
        Finish(State.phase == vf::ClimbPhase::Dead && State.fallDistance >= 2000.0,
            TEXT("A wet bridge slip arrested locally when clipped. Unclipped standing and a centred step were safe until a second misstep led to a fatal fall."));
        return;
    default: return;
    }
    ++ScenarioStep;
}

bool AFerrataPlaytest::SetValdeonCrestReviewCamera()
{
    const int32 CrestRow = vf::valdeon::CrestRow();
    const vf::Hold* Crest = Pawn->Simulation().GetHold(CrestRow);
    APlayerController* Controller = Cast<APlayerController>(Pawn->GetController());
    TArray<UProceduralMeshComponent*> Surfaces;
    Pawn->Environment->GetComponents(Surfaces);
    UProceduralMeshComponent* const* Walls = Surfaces.FindByPredicate([](const UProceduralMeshComponent* Surface)
        { return Surface->GetFName() == TEXT("ValdeonLimestone"); });
    const FProcMeshSection* Rear = Walls ? (*Walls)->GetProcMeshSection(1) : nullptr;
    if (!Crest || !Controller || !Rear || Rear->ProcIndexBuffer.IsEmpty() || Rear->bEnableCollision)
    {
        Finish(false, TEXT("The long wall needs a separate visible rear section while retaining the climb collision."));
        return false;
    }
    const FVector Eye = Pawn->EyeForHold(*Crest);
    VisualReviewCamera = GetWorld()->SpawnActor<ACameraActor>(Eye, FRotator(-6, -148, 0));
    if (!VisualReviewCamera)
    {
        Finish(false, TEXT("Could not reproduce the crest sightline."));
        return false;
    }
    VisualReviewCamera->GetCameraComponent()->SetFieldOfView(78.0f);
    Controller->SetViewTarget(VisualReviewCamera);
    Record(TEXT("valdeon_crest_render_only_probe"));
    Actions.Last()->AsObject()->SetNumberField(TEXT("rearTriangles"), Rear->ProcIndexBuffer.Num() / 3);
    return true;
}

void AFerrataPlaytest::DriveValdeon()
{
    namespace Route = vf::valdeon;
    const auto& Sim = Pawn->Simulation();
    const auto& State = Sim.State();
    UFerrataProgress* Progress = Pawn->Progress;
    const bool bCampaign = bWholeCampaign || Scenario == TEXT("valdeon");
    const bool bUnlocksSocueva = bWholeCampaign || Scenario == TEXT("socueva-unlock");
    const bool bFull = Scenario == TEXT("valdeon-section") || bUnlocksSocueva;
    if (Stage == 0)
    {
        if (!bCampaign && Pawn->Screen == EFerrataScreen::Region)
        {
            if (bUnlocksSocueva && Progress->CanEnter(FerrataCourses::Socueva))
            { Finish(false, TEXT("Socueva must remain locked in a fresh profile.")); return; }
            if (bUnlocksSocueva) IFileManager::Get().Delete(*FPaths::Combine(OutputDirectory, TEXT("unlock.json")));
            for (int32 Prior = FerrataCourses::Camaleno; Prior < FerrataCourses::Valdeon; ++Prior)
                if (!Progress->RecordCompletion(Prior, 120.0f))
                { Finish(false, TEXT("Valdeón isolated progress fixture could not start.")); return; }
            Input(TEXT("seed_review_prerequisites_and_confirm_region"), &AFerrataPawn::Confirm);
            return;
        }
        if (!bCampaign && Pawn->Screen == EFerrataScreen::Courses)
        {
            Input(TEXT("start_valdeon_section"), &AFerrataPawn::Confirm);
            if (Pawn->Screen != EFerrataScreen::Climbing) Finish(false, TEXT("Valdeón did not start from its menu."));
            return;
        }
        if ((bCampaign && !LoadCampaignCheckpoint()) || Pawn->Screen != EFerrataScreen::Climbing
            || !Progress->CanEnter(FerrataCourses::Valdeon) || Progress->IsCompleted(FerrataCourses::Valdeon)
            || !Pawn->Environment || !Pawn->Environment->IsFittedSceneReady())
        { Finish(false, TEXT("Valdeón did not load the native course and retained progression.")); return; }
        for (int32 Side = 0; Side < 2; ++Side) TransferCommittedSegments[Side] = State.clips[Side];
        bTrackTransfers = true;
        Capture(TEXT("18_valdeon_cares_entrance"));
        Stage = 1;
        return;
    }
    if (Scenario == TEXT("valdeon-falls")) { DriveValdeonFalls(); return; }

    if (State.phase == vf::ClimbPhase::Complete
        && (Pawn->Screen == EFerrataScreen::Result || (bUnlocksSocueva && ScenarioStep >= 15)))
    {
        const int32 Expected = 4 * (static_cast<int32>(Sim.Anchors().size()) - 2);
        const bool bCompleted = bFull && State.falls == 0 && ScenarioStep >= 14
            && PhysicalTransferChecks.Num() - EarlierGateChecks == Expected
            && Progress->GetBestSeconds(FerrataCourses::Valdeon) > 0;
        if (bUnlocksSocueva)
        {
            if (!bCompleted || !Progress->CanEnter(FerrataCourses::Socueva) || Progress->IsCompleted(FerrataCourses::Socueva)
                || (bWholeCampaign && Progress->CanEnter(FerrataCourses::Penarruscos)))
            { Finish(false, TEXT("Valdeón's finish did not open Socueva in order.")); return; }
            switch (ScenarioStep++)
            {
            case 14: Capture(TEXT("27_valdeon_completion")); return;
            case 15: Input(TEXT("return_to_courses_after_valdeon"), &AFerrataPawn::Back); return;
            case 16: Input(TEXT("select_unlocked_socueva"), &AFerrataPawn::MoveDown); return;
            case 17: Capture(TEXT("28_socueva_unlocked")); return;
            case 18:
                if (Pawn->SelectedCourse != FerrataCourses::Socueva || !SaveCampaignCheckpoint(FerrataCourses::Socueva))
                { Finish(false, TEXT("The Socueva selection or unlock checkpoint was incomplete.")); return; }
                Input(TEXT("start_unlocked_socueva"), &AFerrataPawn::Confirm);
                if (!Pawn->bCourseTravelPending) Finish(false, TEXT("The unlocked Socueva map did not open."));
                return;
            default: return;
            }
        }
        Finish(bCompleted && ScenarioStep == 14,
            TEXT("Valdeón completed both bridges, mixed wall contacts, the K4 overhang and final ridge with measured transfers."));
        return;
    }
    if (State.phase != vf::ClimbPhase::Climbing || State.falls != 0)
    { Finish(false, TEXT("Unexpected fall or termination on the Valdeón climb.")); return; }

    if (bValdeonWalkHeld)
    {
        if (State.elapsed - WalkInputStartedAt < 0.88) return;
        Input(TEXT("valdeon_release_walk_input"), &AFerrataPawn::EndForwardInput);
        bValdeonWalkHeld = false;
        if (State.row < ValdeonWalkStart + 2 || Route::BridgeIndex(State.row) != 0 || Sim.AttachedCount() != 2)
        { Finish(false, TEXT("Holding the walk input did not advance multiple treads with both clips seated.")); return; }
        Record(TEXT("valdeon_held_walk_advanced_treads"));
        Actions.Last()->AsObject()->SetNumberField(TEXT("advancedRows"), State.row - ValdeonWalkStart);
    }
    else if (State.row == Route::BridgeFirst(0) + 4 && ValdeonWalkStart == INDEX_NONE)
    {
        ValdeonWalkStart = State.row;
        WalkInputStartedAt = State.elapsed;
        bValdeonWalkHeld = true;
        Input(TEXT("valdeon_hold_walk_input"), &AFerrataPawn::BeginForwardInput);
        NextActionAt = Now;
        return;
    }

    const int32 BridgeIndex = Route::BridgeIndex(State.row);
    if (BridgeIndex >= 0)
    {
        const auto& Bridge = Route::Bridge(BridgeIndex);
        const FVector Near = ToUnrealVector(Bridge.near), Far = ToUnrealVector(Bridge.far);
        if (State.row == Route::BridgeFirst(BridgeIndex) && CaptureBridgeBank(BridgeIndex == 0
            ? TEXT("valdeon_timber_near_bank_fittings") : TEXT("valdeon_grating_near_bank_fittings"), Near, Far)) return;
        if (State.row == Route::BridgeLast(BridgeIndex) && CaptureBridgeBank(BridgeIndex == 0
            ? TEXT("valdeon_timber_far_bank_fittings") : TEXT("valdeon_grating_far_bank_fittings"), Far, Near)) return;
    }
    const int32 Visits[] = {Route::BridgeMiddle(0), Route::BridgeMiddle(0), Route::BridgeMiddle(0), Route::WallRow(),
        Route::BridgeMiddle(1), Route::BridgeMiddle(1), Route::BridgeMiddle(1), Route::CrestRow(), Route::CrestRow(),
        Route::CrestRow(), Route::OverhangRow(), Route::RidgeRow(), Route::RidgeRow(), Route::RidgeRow()};
    if (!bFull && ScenarioStep >= 4)
    {
        if (Scenario == TEXT("valdeon-preview") && FParse::Param(FCommandLine::Get(), TEXT("VFValdeonCrestProbe")))
        {
            if (VistaCaptureStep == 0)
            {
                if (!SetValdeonCrestReviewCamera()) return;
                ++VistaCaptureStep;
                NextActionAt = Now + 0.55;
                return;
            }
            if (VistaCaptureStep == 1)
            {
                ++VistaCaptureStep;
                Capture(TEXT("24_valdeon_recovery_crest"));
                return;
            }
        }
        Finish(PhysicalTransferChecks.Num() - EarlierGateChecks >= 8,
            bCampaign ? TEXT("Valdeón unlocked through campaign progression, crossed the timber bridge and reached fitted limestone holds.")
                      : TEXT("Valdeón's rendered first-span replay crossed the timber bridge and reached fitted limestone holds."));
        return;
    }
    if (ScenarioStep < UE_ARRAY_COUNT(Visits) && State.row == Visits[ScenarioStep])
    {
        switch (ScenarioStep)
        {
        case 0:
        case 4:
            if (!CheckValdeonBridge(ScenarioStep == 0 ? 0 : 1)) return;
            Input(TEXT("view_below_valdeon_bridge"), &AFerrataPawn::ViewVista);
            break;
        case 1: Capture(TEXT("19_cares_below_timber")); break;
        case 5: Capture(TEXT("21_valdeon_open_grating")); break;
        case 2:
        case 6:
        case 7:
        case 9:
        case 11:
        case 13: Input(TEXT("valdeon_vista_toggle"), &AFerrataPawn::ViewVista); break;
        case 3:
            if (!CheckSettledHands(TEXT("valdeon_fitted_staple_contact"))) return;
            Capture(TEXT("20_valdeon_first_wall"));
            break;
        case 8: Capture(TEXT("24_valdeon_recovery_crest")); break;
        case 10: Capture(TEXT("25_valdeon_k4_overhang")); break;
        case 12: Capture(TEXT("26_valdeon_ridge")); break;
        }
        ++ScenarioStep;
        return;
    }
    const vf::Hold* Current = Sim.GetHold(State.row);
    const vf::Hold* Next = Sim.GetHold(State.row + 1);
    if (Current && Next && Current->gripLoad <= 1.1 && Next->gripLoad > 1.38 && State.stamina < 93.0)
    {
        NextActionAt = Now + .6;
        return;
    }
    Navigate();
}

bool AFerrataPlaytest::CheckFittedStance(const TCHAR* Name)
{
    const auto& Sim = Pawn->Simulation();
    const vf::Hold& Hold = *Sim.GetHold(Sim.State().row);
    const FCollisionQueryParams Query(SCENE_QUERY_STAT(FittedStance), true, Pawn);
    const bool bPenarruscos = Pawn->GetActiveCourse() == FerrataCourses::Penarruscos;
    Record(Name);
    const auto Entry = Actions.Last()->AsObject();
    bool bValid = true;
    if (Sim.IsWalking(Hold.row))
    {
        const FVector Foot = ToUnrealVector(bPenarruscos ? vf::penarruscos::WalkingFloor(Hold.row)
                                                       : vf::socueva::WalkingFloor(Hold.row));
        FHitResult Hit;
        const bool bHit = GetWorld()->LineTraceSingleByChannel(Hit, Foot + FVector(0, 0, 75),
            Foot - FVector(0, 0, 75), ECC_Visibility, Query);
        const double Error = bHit ? FMath::Abs(Hit.ImpactPoint.Z - Foot.Z) : 75.0;
        const double EyeHeight = Pawn->CameraPosition.Z - Foot.Z;
        Entry->SetNumberField(TEXT("footingErrorCm"), Error);
        Entry->SetNumberField(TEXT("eyeAboveFootingCm"), EyeHeight);
        bValid = bHit && Error < 20.0 && FMath::Abs(EyeHeight - 174.0) < 20.0;
    }
    else
    {
        const FFerrataStaplePlacement* Staple = Pawn->FittedHardware.Staples.Find(Hold.row);
        FVector Forward = Pawn->FacingAt(Hold.row).GetForwardVector();
        if (Staple && Staple->bDrawStaple) Forward = Staple->GripRotation().GetForwardVector();
        bValid = Hold.kind == vf::HoldKind::Rock || (Staple && Staple->bDrawStaple);
        for (int32 Side = 0; Side < 2; ++Side)
        {
            const double Offset = Staple
                ? (Side == 0 ? -1.0 : 1.0) * (Staple->GripWidthCm * 0.5 + (bPenarruscos ? 7.0 : 0.0)) : 0.0;
            const FVector Contact = Staple ? Staple->GripCenter + Staple->GripRotation().RotateVector(FVector(0, Offset, 0))
                : Pawn->GripContactForHold(Hold, Side, 0.0);
            FHitResult Hit;
            const bool bHit = GetWorld()->LineTraceSingleByChannel(Hit, Contact - Forward * 3.0,
                Contact + Forward * (Staple ? 125.0 : 20.0), ECC_Visibility, Query);
            const double Inset = bHit ? Hit.Distance - 3.0 : -1.0;
            Entry->SetNumberField(Side == 0 ? TEXT("leftRockInsetCm") : TEXT("rightRockInsetCm"), Inset);
            const double Embed = Staple ? (Side == 0 ? Staple->LeftDepthCm : Staple->RightDepthCm) : 0.0;
            bValid &= bHit && (Staple ? Inset > 10.0 && Embed - Inset > 0.0 && Embed - Inset < 25.0
                                      : Inset >= -2.0 && Inset < 14.0);
        }
    }
    if (bPenarruscos && vf::penarruscos::HasSplitFooting(Hold.row))
    {
        const auto Beds = vf::penarruscos::Footings(Hold.row);
        for (int32 Side = 0; Side < 2; ++Side)
        {
            const FVector Foot = ToUnrealVector(Beds[Side].contact);
            FHitResult Hit;
            const bool bHit = GetWorld()->LineTraceSingleByChannel(Hit, Foot + FVector(0, 0, 12),
                Foot - FVector(0, 0, 12), ECC_Visibility, Query);
            const double Error = bHit ? FMath::Abs(Hit.ImpactPoint.Z - Foot.Z) : 12.0;
            Entry->SetNumberField(Side == 0 ? TEXT("leftFootingErrorCm") : TEXT("rightFootingErrorCm"), Error);
            bValid &= bHit && Error < 6.0;
        }
        Entry->SetNumberField(TEXT("splitFootingSeparationCm"),
            FVector::Dist(ToUnrealVector(Beds[0].contact), ToUnrealVector(Beds[1].contact)));
    }
    Entry->SetBoolField(TEXT("geometryPassed"), bValid);
    if (!bValid) Finish(false, FString::Printf(TEXT("Fitted foothold or rock placement failed at row %d (%s)."), Hold.row, Name));
    return bValid;
}

void AFerrataPlaytest::DriveSocueva()
{
    namespace Route = vf::socueva;
    const auto& Sim = Pawn->Simulation();
    const auto& State = Sim.State();
    UFerrataProgress* Progress = Pawn->Progress;
    const bool bCampaign = bWholeCampaign || Scenario == TEXT("socueva-unlock");
    const bool bUnlocksPenarruscos = bWholeCampaign || Scenario == TEXT("penarruscos-unlock");
    const bool bFull = Scenario == TEXT("socueva-section") || bUnlocksPenarruscos;
    if (Stage == 0)
    {
        if (!bCampaign && Pawn->Screen == EFerrataScreen::Region)
        {
            if (Progress->CanEnter(FerrataCourses::Socueva))
            { Finish(false, TEXT("Socueva was available before Valdeón's completion.")); return; }
            if (bUnlocksPenarruscos)
                IFileManager::Get().Delete(*FPaths::Combine(OutputDirectory, TEXT("unlock.json")));
            for (int32 Prior = FerrataCourses::Camaleno; Prior < FerrataCourses::Socueva; ++Prior)
                if (!Progress->RecordCompletion(Prior, 120.0f))
                { Finish(false, TEXT("Socueva's isolated review could not set previous completions.")); return; }
            Input(TEXT("socueva_seed_review_prerequisites_and_confirm_region"), &AFerrataPawn::Confirm);
            return;
        }
        if (!bCampaign && Pawn->Screen == EFerrataScreen::Courses)
        {
            if (bUnlocksPenarruscos && !bPenarruscosLockVerified)
            {
                if (Pawn->SelectedCourse == FerrataCourses::Socueva)
                {
                    Input(TEXT("select_locked_penarruscos"), &AFerrataPawn::MoveDown);
                    return;
                }
                Input(TEXT("try_locked_penarruscos"), &AFerrataPawn::Confirm);
                if (Pawn->SelectedCourse != FerrataCourses::Penarruscos || Progress->CanEnter(FerrataCourses::Penarruscos)
                    || Pawn->bCourseTravelPending || !Pawn->MenuMessage.Contains(TEXT("SOCUEVA")))
                { Finish(false, TEXT("Peñarruscos must reject entry before Socueva is completed.")); return; }
                bPenarruscosLockVerified = true;
                Capture(TEXT("29_penarruscos_locked"));
                return;
            }
            if (Pawn->SelectedCourse == FerrataCourses::Penarruscos)
            {
                Input(TEXT("return_to_socueva_selection"), &AFerrataPawn::MoveUp);
                return;
            }
            Input(TEXT("start_socueva_section"), &AFerrataPawn::Confirm);
            if (Pawn->Screen != EFerrataScreen::Climbing) Finish(false, TEXT("Socueva did not start from its menu."));
            return;
        }
        if ((bCampaign && !LoadCampaignCheckpoint()) || Pawn->Screen != EFerrataScreen::Climbing
            || !Progress->CanEnter(FerrataCourses::Socueva) || Progress->IsCompleted(FerrataCourses::Socueva)
            || !Pawn->Environment || !Pawn->Environment->IsFittedSceneReady())
        { Finish(false, TEXT("Socueva did not load the fitted course with the expected progression.")); return; }
        if (bWholeCampaign)
        {
            bPenarruscosLockVerified = Progress->GetStatus(FerrataCourses::Penarruscos) == EFerrataCourseStatus::Locked;
            if (!bPenarruscosLockVerified)
            { Finish(false, TEXT("Peñarruscos must remain locked while entering Socueva.")); return; }
        }
        for (int32 Side = 0; Side < 2; ++Side) TransferCommittedSegments[Side] = State.clips[Side];
        bTrackTransfers = true;
        Capture(TEXT("30_socueva_approach"));
        Stage = 1;
        return;
    }
    if (Scenario == TEXT("socueva-wet")) { DriveWetReach(); return; }

    struct FVisit { int32 Row; const TCHAR* Image; bool bVista; };
    const FVisit Visits[] = {
        {Route::ForkRow(), TEXT("32_socueva_k4_k5_fork"), true},
        {Route::OverhangRow(), TEXT("33_socueva_k5_overhang"), false},
        {Route::TraverseRow(), TEXT("34_socueva_exposed_traverse"), false},
        {Route::MeadowRow(), TEXT("35_socueva_first_meadow"), true},
        {Route::SecondWallRow(), TEXT("36_socueva_second_wall"), false},
        {Route::RightExitRow(), TEXT("37_socueva_right_exit"), false},
        {Route::UpperSlopeRow(), TEXT("38_socueva_upper_slope"), true},
        {Route::FinalWallRow(), TEXT("39_socueva_final_step"), false},
    };
    const int32 VisitCount = UE_ARRAY_COUNT(Visits);
    if (State.phase == vf::ClimbPhase::Complete
        && (Pawn->Screen == EFerrataScreen::Result || (bUnlocksPenarruscos && ScenarioStep > VisitCount)))
    {
        const int32 Expected = 4 * (static_cast<int32>(Sim.Anchors().size()) - 2);
        const bool bCompleted = bFull && State.falls == 0 && ScenarioStep >= VisitCount && SocuevaWalkStart != INDEX_NONE
            && PhysicalTransferChecks.Num() - EarlierGateChecks == Expected && Progress->GetBestSeconds(FerrataCourses::Socueva) > 0;
        if (bUnlocksPenarruscos)
        {
            if (!bCompleted || !bPenarruscosLockVerified || Progress->GetStatus(FerrataCourses::Penarruscos) != EFerrataCourseStatus::Available)
            { Finish(false, TEXT("Socueva's finish did not open Peñarruscos in order.")); return; }
            switch (ScenarioStep++ - VisitCount)
            {
            case 0: Capture(TEXT("40_socueva_completion")); return;
            case 1: Input(TEXT("return_to_courses_after_socueva"), &AFerrataPawn::Back); return;
            case 2: Input(TEXT("select_unlocked_penarruscos"), &AFerrataPawn::MoveDown); return;
            case 3: Capture(TEXT("41_penarruscos_unlocked")); return;
            case 4:
                if (Pawn->SelectedCourse != FerrataCourses::Penarruscos)
                { Finish(false, TEXT("Peñarruscos selection did not retain the expected course.")); return; }
                Record(TEXT("penarruscos_available_before_map_travel"));
                if (!SaveCampaignCheckpoint(FerrataCourses::Penarruscos))
                { Finish(false, TEXT("Could not save the Peñarruscos unlock checkpoint.")); return; }
                Input(TEXT("start_unlocked_penarruscos"), &AFerrataPawn::Confirm);
                if (!Pawn->bCourseTravelPending) Finish(false, TEXT("The unlocked Peñarruscos map did not open."));
                return;
            default: return;
            }
        }
        Finish(bCompleted && ScenarioStep == VisitCount,
            TEXT("Socueva completed all three walls and the Buzulucueva finish with measured footing, grip load and clip transfers."));
        return;
    }
    if (State.phase != vf::ClimbPhase::Climbing || State.falls != 0)
    { Finish(false, TEXT("Unexpected fall or termination on the Socueva climb.")); return; }

    if (Stage < 4 && FParse::Param(FCommandLine::Get(), TEXT("VFSocuevaChapelProbe")))
    {
        if (Stage == 1)
        {
            APlayerController* Controller = Cast<APlayerController>(Pawn->GetController());
            const FVector Eye = FerrataSocuevaChapel::LookoutPosition();
            const FRotator View = (FerrataSocuevaChapel::LookoutTarget() - Eye).Rotation();
            VisualReviewCamera = GetWorld()->SpawnActor<ACameraActor>(Eye, View);
            if (!Controller || !IsValid(VisualReviewCamera))
            { Finish(false, TEXT("Socueva chapel review camera could not be created.")); return; }
            VisualReviewCamera->GetCameraComponent()->SetFieldOfView(56.f);
            Controller->SetViewTarget(VisualReviewCamera);
            Record(TEXT("socueva_chapel_visual_review_camera"));
            NextActionAt = Now + .8;
        }
        else if (Stage == 2) Capture(TEXT("31_socueva_san_juan_shelter"));
        else RestorePlayerView();
        ++Stage;
        return;
    }
    if (Stage < 7 && State.row == 0)
    {
        Stage = FMath::Max(Stage, 4);
        switch (Stage++)
        {
        case 4: Input(TEXT("socueva_open_approach_vista"), &AFerrataPawn::ViewVista); break;
        case 5: Capture(TEXT("30b_socueva_lower_ason")); break;
        case 6: Input(TEXT("socueva_return_from_approach_vista"), &AFerrataPawn::ViewVista); break;
        }
        return;
    }
    if (bCampaign && !bFull && PhysicalTransferChecks.Num() - EarlierGateChecks >= 4 && State.row > 10)
    {
        Finish(true, TEXT("Finishing Valdeón unlocked Socueva in the course menu. Mapped inputs climbed the first Socueva pitch and transferred both clips."));
        return;
    }
    if (!bFull && !bCampaign && ScenarioStep >= 3)
    {
        Finish(PhysicalTransferChecks.Num() >= 8, TEXT("Socueva's rendered first wall reached the K5 fork, overhang and exposed traverse."));
        return;
    }

    if (bSocuevaWalkHeld)
    {
        if (State.elapsed - WalkInputStartedAt < 0.88) return;
        Input(TEXT("socueva_release_walk"), &AFerrataPawn::EndForwardInput);
        bSocuevaWalkHeld = false;
        if (State.row < SocuevaWalkStart + 2 || !Sim.IsWalking(State.row) || Sim.AttachedCount() != 2)
        { Finish(false, TEXT("Holding W did not walk multiple meadow steps with both clips attached.")); return; }
        Record(TEXT("socueva_held_walk_verified"));
        Actions.Last()->AsObject()->SetNumberField(TEXT("advancedRows"), State.row - SocuevaWalkStart);
    }
    if (ScenarioStep < VisitCount && State.row == Visits[ScenarioStep].Row)
    {
        const FVisit& Visit = Visits[ScenarioStep];
        if (HasPendingClipTransfers() || Pawn->GetHandReachPhase() != 0)
        { NextActionAt = Now + .07; return; }
        if (Visit.bVista && VistaCaptureStep == 0)
        {
            Input(TEXT("socueva_look_across_ason"), &AFerrataPawn::ViewVista);
            VistaCaptureStep = 1;
            return;
        }
        if (State.row == Route::OverhangRow() && VistaCaptureStep == 0)
        {
            PriorOverhangGrip = State.stamina;
            VistaCaptureStep = 1;
            NextActionAt = Now + .8;
            return;
        }
        if (Visit.bVista && VistaCaptureStep == 2)
            Input(TEXT("socueva_refocus_route"), &AFerrataPawn::ViewVista);
        else
        {
            if (!CheckFittedStance(Visit.Image)) return;
            if (State.row == Route::OverhangRow())
            {
                const double Drain = PriorOverhangGrip - State.stamina;
                Record(TEXT("socueva_overhang_grip_drain"));
                Actions.Last()->AsObject()->SetNumberField(TEXT("drain"), Drain);
                if (Sim.GripRecoveryRate() >= 0 || Drain < 1.0)
                { Finish(false, TEXT("Waiting on the K5 overhang did not consume grip.")); return; }
            }
            Capture(Visit.Image);
            if (Visit.bVista) { VistaCaptureStep = 2; return; }
        }
        VistaCaptureStep = 0;
        ++ScenarioStep;
        return;
    }
    if (ScenarioStep < VisitCount && State.row > Visits[ScenarioStep].Row)
    { Finish(false, TEXT("The replay missed one of Socueva's authored features.")); return; }

    if (bFull && SocuevaWalkStart == INDEX_NONE && State.row > Route::MeadowRow() && State.row < Route::SecondWallRow()
        && Sim.IsWalking(State.row) && Sim.IsWalking(State.row + 3) && Sim.SegmentAt(State.row) == Sim.SegmentAt(State.row + 3)
        && Sim.AttachedCount() == 2 && !Sim.AtAnchor() && !HasPendingClipTransfers())
    {
        SocuevaWalkStart = State.row;
        WalkInputStartedAt = State.elapsed;
        bSocuevaWalkHeld = true;
        Input(TEXT("socueva_hold_walk_input"), &AFerrataPawn::BeginForwardInput);
        NextActionAt = Now;
        return;
    }
    const vf::Hold* Next = Sim.GetHold(State.row + 1);
    if (Next && Sim.GripRecoveryRate() > 2.0 && Next->gripLoad > 1.53 && State.stamina < 96.0)
    {
        Record(TEXT("socueva_rest_before_overhang"));
        NextActionAt = Now + .55;
        return;
    }
    Navigate();
}

bool AFerrataPlaytest::RestBeforePenarruscosOverhang()
{
    const auto& Sim = Pawn->Simulation();
    const auto& State = Sim.State();
    if (State.stamina >= 94.0 || Sim.GripRecoveryRate() < 4.0) return false;
    for (int32 I = 1; I <= 4; ++I)
        if (const vf::Hold* Ahead = Sim.GetHold(State.row + I); Ahead && Ahead->gripLoad > 1.53)
        {
            NextActionAt = Now + .40;
            return true;
        }
    return false;
}

void AFerrataPlaytest::DrivePenarruscos()
{
    namespace Route = vf::penarruscos;
    const auto& Sim = Pawn->Simulation();
    const auto& State = Sim.State();
    UFerrataProgress* Progress = Pawn->Progress;
    const bool bCampaign = bWholeCampaign || Scenario == TEXT("penarruscos-unlock");
    const bool bPreview = Scenario == TEXT("penarruscos-preview");
    if (Stage == 0)
    {
        if (!bCampaign && Pawn->Screen == EFerrataScreen::Region)
        {
            if (Progress->CanEnter(FerrataCourses::Penarruscos))
            { Finish(false, TEXT("Peñarruscos was available in a fresh profile.")); return; }
            for (int32 Prior = FerrataCourses::Camaleno; Prior < FerrataCourses::Penarruscos; ++Prior)
                if (!Progress->RecordCompletion(Prior, 120.0f))
                { Finish(false, TEXT("Peñarruscos isolated review could not set prerequisites.")); return; }
            Input(TEXT("penarruscos_seed_review_prerequisites_and_confirm_region"), &AFerrataPawn::Confirm);
            return;
        }
        if (!bCampaign && Pawn->Screen == EFerrataScreen::Courses)
        {
            Input(TEXT("start_penarruscos_section"), &AFerrataPawn::Confirm);
            if (Pawn->Screen != EFerrataScreen::Climbing) Finish(false, TEXT("Peñarruscos did not start from its menu."));
            return;
        }
        if ((bCampaign && (!LoadCampaignCheckpoint() || !Progress->IsCompleted(FerrataCourses::Socueva)))
            || Pawn->Screen != EFerrataScreen::Climbing
            || Progress->GetStatus(FerrataCourses::Penarruscos) != EFerrataCourseStatus::Available
            || !Pawn->Environment || !Pawn->Environment->IsFittedSceneReady())
        { Finish(false, TEXT("Peñarruscos did not start with a fitted rock face, village, river and retained progression.")); return; }
        if (bCampaign) Record(TEXT("start_unlocked_penarruscos"));
        for (int32 Side = 0; Side < 2; ++Side) TransferCommittedSegments[Side] = State.clips[Side];
        bTrackTransfers = true;
        Capture(TEXT("42_penarruscos_approach"));
        Stage = 1;
        return;
    }
    if (Scenario == TEXT("penarruscos-wet")) { DriveWetReach(); return; }

    constexpr int32 VillageViewRow = 123;
    struct FVisit { int32 Row; const TCHAR* Image; void (AFerrataPawn::*View)() = nullptr; };
    const FVisit Visits[] = {
        {Route::ToeRow(), TEXT("43_penarruscos_steel_at_toe")},
        {Route::ToeRow(), TEXT("43a_penarruscos_wire_rope_and_clips"), &AFerrataPawn::InspectGear},
        {Route::OverhangRow(), TEXT("44_penarruscos_lower_overhang")},
        {Route::UpperOverhangRow(), TEXT("45_penarruscos_upper_overhang")},
        {Route::RecoveryRow(), TEXT("46_penarruscos_recovery")},
        {Route::EspatarradoRow(), TEXT("47_penarruscos_split_footholds")},
        {Route::DihedralRow(), TEXT("48_penarruscos_dihedral")},
        {VillageViewRow, TEXT("49_penarruscos_la_hermida"), &AFerrataPawn::ViewVista},
        {Route::SaddleRow(), TEXT("50_penarruscos_saddle")},
    };
    if (State.phase == vf::ClimbPhase::Complete && Pawn->Screen == EFerrataScreen::Result)
    {
        bool bAllFinished = true;
        for (int32 Course = 0; Course < FerrataCourses::Count; ++Course)
            bAllFinished &= Progress->IsCompleted(Course) && Progress->GetBestSeconds(Course) > 0.0f;
        const int32 Expected = 4 * (static_cast<int32>(Sim.Anchors().size()) - 2);
        const bool bComplete = !bPreview && bAllFinished && State.falls == 0 && ScenarioStep == UE_ARRAY_COUNT(Visits)
            && PhysicalTransferChecks.Num() - EarlierGateChecks == Expected;
        const TCHAR* Success = bWholeCampaign
            ? TEXT("Completed all six Northern Spain courses in order from a fresh profile, with measured clip transfers on every route.")
            : TEXT("Peñarruscos completed both overhangs, the split-foot traverse, dihedral and saddle with measured clip transfers.");
        Finish(bComplete, bComplete ? Success
            : TEXT("Peñarruscos finished with missing route, progression or clip-transfer evidence."));
        return;
    }
    if (State.phase != vf::ClimbPhase::Climbing || State.falls != 0)
    { Finish(false, TEXT("Unexpected fall or termination on Peñarruscos.")); return; }

    if (bPreview && State.row > VillageViewRow)
    {
        Finish(PhysicalTransferChecks.Num() >= 8, TEXT("Climbed both Peñarruscos overhangs and the split-foot traverse to the playable La Hermida lookout."));
        return;
    }
    if (ScenarioStep < UE_ARRAY_COUNT(Visits) && State.row == Visits[ScenarioStep].Row)
    {
        const FVisit& Visit = Visits[ScenarioStep];
        if (HasPendingClipTransfers() || Pawn->GetHandReachPhase() != 0)
        { NextActionAt = Now + .07; return; }
        if (VistaCaptureStep == 0 && Visit.View)
        {
            Input(Visit.View == &AFerrataPawn::InspectGear
                ? TEXT("penarruscos_inspect_wire_and_clips") : TEXT("penarruscos_look_to_la_hermida"), Visit.View);
            VistaCaptureStep = 1;
            return;
        }
        if (VistaCaptureStep == 0 && State.row == Route::OverhangRow())
        {
            PriorOverhangGrip = State.stamina;
            VistaCaptureStep = 1;
            NextActionAt = Now + .6;
            return;
        }
        if (VistaCaptureStep == 2)
            Input(TEXT("penarruscos_refocus_route"), Visit.View);
        else
        {
            if (!CheckFittedStance(Visit.Image)) return;
            if (State.row == Route::OverhangRow())
            {
                const double Drain = PriorOverhangGrip - State.stamina;
                Record(TEXT("penarruscos_overhang_grip_drain"));
                Actions.Last()->AsObject()->SetNumberField(TEXT("drain"), Drain);
                if (Sim.GripRecoveryRate() >= 0.0 || Drain < 1.0)
                { Finish(false, TEXT("Waiting on the K6 overhang did not consume grip.")); return; }
            }
            if (State.row == Route::EspatarradoRow())
            {
                const int32 Row = State.row;
                if (!Route::HasSplitFooting(Row) || Sim.NextDirection(1).lateral != -1)
                { Finish(false, TEXT("The split-foot traverse did not require a leftward reach.")); return; }
                if (Sim.NextDirection(-1).vertical == 0)
                {
                    Input(TEXT("up_input_cannot_skip_split_foot_traverse"), &AFerrataPawn::MoveUp);
                    if (State.row != Row || State.falls != 0)
                    { Finish(false, TEXT("The split-foot traverse unexpectedly accepted an upward reach.")); return; }
                }
            }
            Capture(Visit.Image);
            if (Visit.View) { VistaCaptureStep = 2; return; }
        }
        VistaCaptureStep = 0;
        ++ScenarioStep;
        return;
    }
    if (ScenarioStep < UE_ARRAY_COUNT(Visits) && State.row > Visits[ScenarioStep].Row)
    { Finish(false, TEXT("The replay missed a Peñarruscos route feature.")); return; }

    if (!RestBeforePenarruscosOverhang()) Navigate();
}

void AFerrataPlaytest::DriveWetReach()
{
    const auto& Sim = Pawn->Simulation();
    const auto& State = Sim.State();
    const bool bPenarruscos = Pawn->GetActiveCourse() == FerrataCourses::Penarruscos;
    const int32 Reach = bPenarruscos ? vf::penarruscos::WetReachTestRow() : vf::socueva::WetReachTestRow();
    if (State.condition != vf::AttemptCondition::Wet)
    { Finish(false, TEXT("The wet replay did not load rain.")); return; }
    const auto Is = [&](vf::ClimbPhase Phase) { return State.phase == Phase; };
    if (ScenarioStep == 0)
    {
        if (!Is(vf::ClimbPhase::Climbing) || State.falls != 0 || State.row > Reach)
        { Finish(false, TEXT("The wet replay did not reach its practice hold safely.")); return; }
        if (State.row < Reach)
        {
            if (bPenarruscos && RestBeforePenarruscosOverhang()) return;
            if (Sim.IsLongReachAhead(1) && State.stamina < 52.0) { NextActionAt = Now + .60; return; }
            Navigate();
            return;
        }
        if (!Sim.IsLongReachAhead(1) || Sim.GapLeanDirection(1) != 0 || Sim.AtAnchor() || Sim.AttachedCount() != 2
            || Sim.SegmentAt(Reach - 1) != Sim.SegmentAt(Reach + 1))
        { Finish(false, TEXT("The wet reach needs a sound long step and room to step back within one cable span.")); return; }
        Capture(bPenarruscos ? TEXT("51_penarruscos_wet_practice_reach") : TEXT("31_socueva_wet_practice_reach"));
        ++ScenarioStep;
        return;
    }
    if (ScenarioStep == 1 || ScenarioStep == 6)
    {
        const bool bClipped = ScenarioStep == 1;
        if (!Is(vf::ClimbPhase::Climbing) || (State.row != Reach && State.row != Reach - 1))
        { Finish(false, TEXT("Practice steps left the intended reach before the slip.")); return; }
        if (State.row == Reach && State.stamina < vf::ClimbSimulation::WetReachMinGrip - 3.0)
        {
            MoveAlongRoute(bClipped ? TEXT("long_wet_reach_with_clips") : TEXT("long_wet_reach_without_clips"));
            if (!Is(vf::ClimbPhase::Falling) || State.message.find("WET REACH") == std::string::npos
                || State.falls != (bClipped ? 1 : 2))
            { Finish(false, TEXT("The tired hand did not slip on the attempted wet reach.")); return; }
            ++ScenarioStep;
            return;
        }
        MoveAlongRoute(TEXT("pace_wet_practice_steps"), State.row == Reach ? -1 : 1);
        NextActionAt = Now + .255;
        return;
    }
    if (ScenarioStep == 2)
    {
        if (Is(vf::ClimbPhase::Falling)) return;
        if (!Is(vf::ClimbPhase::Arrested) || State.fallDistance < 18.0 || State.fallDistance > 900.0 || Sim.AttachedCount() != 2)
        { Finish(false, TEXT("The clipped wet slip did not stop at the loaded lanyard.")); return; }
        Capture(bPenarruscos ? TEXT("52_penarruscos_wet_lanyard_arrest") : TEXT("32_socueva_wet_lanyard_arrest"));
        ++ScenarioStep;
        return;
    }
    if (ScenarioStep == 3)
    {
        Input(bPenarruscos ? TEXT("penarruscos_recover_from_wet_arrest") : TEXT("socueva_recover_from_wet_arrest"), &AFerrataPawn::Recover);
        if (!Is(vf::ClimbPhase::Climbing) || State.row != Reach || State.falls != 1)
        { Finish(false, TEXT("The climber did not recover to the sound wall placement.")); return; }
        ++ScenarioStep;
        return;
    }
    if (ScenarioStep == 4)
    {
        if (HasPendingClipTransfers()) return;
        for (int32 Side = 0; Side < 2; ++Side)
        {
            if (State.clips[Side] < 0) continue;
            const TCHAR* Name = bPenarruscos
                ? (Side == 0 ? TEXT("penarruscos_detach_left_for_wet_test") : TEXT("penarruscos_detach_right_for_wet_test"))
                : (Side == 0 ? TEXT("socueva_detach_left_for_wet_test") : TEXT("socueva_detach_right_for_wet_test"));
            RequestClipTransfer(Name, Side);
            return;
        }
        if (bPenarruscos)
        {
            if (VistaCaptureStep == 0)
            {
                ++VistaCaptureStep;
                NextActionAt = Now + 1.0;
                return;
            }
            const FVector HipRight = Pawn->BodyFacing.GetRightVector();
            Record(TEXT("penarruscos_detached_clips_follow_hip_sides"));
            for (int32 Side = 0; Side < 2; ++Side)
            {
                const FVector Eye = Pawn->GetClipWorldPose(Side).TransformPosition(FFerrataLanyard::HookEye());
                const double Clearance = FVector::DotProduct(Eye - Pawn->GetHarnessPin(Side), HipRight)
                    * (Side == 0 ? -1.0 : 1.0);
                Actions.Last()->AsObject()->SetNumberField(Side == 0 ? TEXT("leftClearanceCm") : TEXT("rightClearanceCm"), Clearance);
                if (Clearance < 0.0)
                { Finish(false, TEXT("A settled detached clip swung toward the opposite hip.")); return; }
            }
        }
        Capture(bPenarruscos ? TEXT("53_penarruscos_standing_unclipped") : TEXT("33_socueva_standing_unclipped"));
        ++ScenarioStep;
        return;
    }
    if (ScenarioStep == 5)
    {
        MoveAlongRoute(bPenarruscos ? TEXT("penarruscos_safe_unclipped_back_step") : TEXT("socueva_safe_unclipped_back_step"), -1);
        if (!Is(vf::ClimbPhase::Climbing) || State.row != Reach - 1 || State.falls != 1 || Sim.AttachedCount() != 0)
        { Finish(false, TEXT("Detaching alone or making the short back step caused an unexpected fall.")); return; }
        ++ScenarioStep;
        return;
    }
    if (Is(vf::ClimbPhase::Falling)) return;
    const double MinImpact = bPenarruscos ? 2200.0 : 280.0;
    const double MaxImpact = bPenarruscos ? 3000.0 : 650.0;
    Finish(Is(vf::ClimbPhase::Dead) && State.falls == 2 && State.fallDistance > MinImpact && State.fallDistance < MaxImpact
        && State.message.find("FATAL IMPACT") != std::string::npos && Sim.AttachedCount() == 0,
        TEXT("Mapped gamepad inputs verified wet grip loss, a recoverable clipped arrest and a later unclipped fall to terrain impact."));
}

void AFerrataPlaytest::DriveClipWeight()
{
    const auto& Sim = Pawn->Simulation();
    const auto& State = Sim.State();
    if (State.phase != vf::ClimbPhase::Climbing || State.falls != 0 || State.row > 2)
    { Finish(false, TEXT("The clip weight replay requires a rested stance on the first cable.")); return; }
    if (State.row < 2 && ScenarioStep == 0)
    {
        MoveAlongRoute(TEXT("climb_to_check_clip_weight"));
        return;
    }

    switch (ScenarioStep)
    {
    case 0:
        Input(TEXT("inspect_weighted_clips"), &AFerrataPawn::InspectGear);
        NextActionAt = Now + 1.5;
        break;
    case 1:
        {
            const FFerrataCableSpan* Span = Pawn->Environment ? Pawn->Environment->GetCableSpan(State.clips[0]) : nullptr;
            if (!Span || Sim.AttachedCount() != 2 || State.clips[0] != State.clips[1])
            { Finish(false, TEXT("Both clips must sit on the first wire span.")); return; }
            Record(TEXT("seated_clip_weight"));
            const auto Entry = Actions.Last()->AsObject();
            bSettledClipWeightPassed = true;
            for (int32 Side = 0; Side < 2; ++Side)
            {
                const FTransform Clip = Pawn->GetClipWorldPose(Side);
                const double Drop = Pawn->GetHarnessPin(Side).Z - Clip.GetLocation().Z;
                const FFerrataClipPassagePose Closed{Clip, 0.0, false, true};
                double Gap = TNumericLimits<double>::Max();
                FVector Start = Span->Start;
                for (int32 Piece = 1; Piece <= FFerrataCableSpan::Pieces; ++Piece)
                {
                    const FVector End = Span->Sample(static_cast<double>(Piece) / FFerrataCableSpan::Pieces);
                    Gap = FMath::Min(Gap, FerrataCarabiner::MeasureWireGap(Closed, Start, End, Span->RadiusCm));
                    Start = End;
                }
                Entry->SetNumberField(Side == 0 ? TEXT("leftWireGapCm") : TEXT("rightWireGapCm"), Gap);
                Entry->SetNumberField(Side == 0 ? TEXT("leftBelowHarnessCm") : TEXT("rightBelowHarnessCm"), Drop);
                bSettledClipWeightPassed &= Drop > 1.0 && Gap >= -0.025 && Gap <= 0.035;
            }
            Entry->SetBoolField(TEXT("passed"), bSettledClipWeightPassed);
            Capture(TEXT("04_weighted_clips_on_wire"));
            break;
        }
    case 2:
        if (!RequestClipTransfer(TEXT("detach_left_clip_and_hold_it"), 0)) return;
        break;
    case 3:
        if (HasPendingClipTransfers()) return;
        if (State.clips[0] >= 0 || State.clips[1] < 0)
        { Finish(false, TEXT("The left clip must finish releasing while the right clip protects the stance.")); return; }
        NextActionAt = Now + 1.5;
        break;
    case 4:
        {
            bSettledClipWeightPassed &= CheckHeldClip(0, TEXT("check_detached_clip_is_still_in_hand"));
            bSettledClipWeightPassed &= Actions.Last()->AsObject()->GetNumberField(TEXT("heldLanyardSlackCm")) > 3.0;
            Capture(TEXT("05_held_clip_with_slack"));
            break;
        }
    case 5:
        Input(TEXT("descend_with_left_clip_in_hand"), &AFerrataPawn::MoveDown);
        break;
    case 6:
        if (State.row != 1 || !CheckHeldClip(0, TEXT("check_held_clip_after_descent")))
        { Finish(false, TEXT("The left glove must keep hold of the clip while the other hand descends.")); return; }
        Input(TEXT("climb_with_left_clip_in_hand"), &AFerrataPawn::MoveUp);
        break;
    case 7:
        if (State.row != 2 || !CheckHeldClip(0, TEXT("check_held_clip_after_ascent")))
        { Finish(false, TEXT("The left glove lost the clip during the supported move back up.")); return; }
        if (!RequestClipTransfer(TEXT("reattach_left_clip"), 0)) return;
        NextActionAt = Now + 0.12;
        break;
    case 8:
        if (Pawn->ClipTransfer.Hand != 0 || !Pawn->ClipTransfer.bAttaching || Pawn->ClipTransfer.bCommitted)
        { Finish(false, TEXT("Expected to begin a step while the closed clip was approaching the wire.")); return; }
        Input(TEXT("step_during_left_clip_approach"), &AFerrataPawn::MoveDown);
        if (State.row != 1 || !Pawn->IsClipInHand(0) || !Pawn->IsClipTransferPending(0))
        { Finish(false, TEXT("A step interrupted the held clip or lost the queued wire approach.")); return; }
        break;
    default:
        if (HasPendingClipTransfers()) return;
        Finish(bSettledClipWeightPassed && Sim.AttachedCount() == 2,
            bSettledClipWeightPassed ? TEXT("The cable bore the seated clips. The glove kept the detached clip and the webbing hung slack until reattachment.")
                : TEXT("The seated or hand-held clip failed its weight, grip, or slack check."));
        return;
    }
    ++ScenarioStep;
}

void AFerrataPlaytest::DriveClimb()
{
    const auto& Sim = Pawn->Simulation();
    const auto& State = Sim.State();
    if (Scenario == TEXT("clip-weight"))
    {
        DriveClipWeight();
        return;
    }
    if (Scenario == TEXT("hardware"))
    {
        if (Pawn->FittedHardware.Staples.IsEmpty() || Pawn->FittedHardware.Anchors.IsEmpty())
        {
            Finish(false, TEXT("The measured staples and independent cable positions were not loaded."));
            return;
        }
        if (State.phase != vf::ClimbPhase::Climbing || State.falls != 0 || State.row > 2)
        {
            Finish(false, TEXT("Expected an uninterrupted climb to the second Camaleno staple."));
            return;
        }
        if (State.row < 2)
        {
            Input(TEXT("approach_hardware_view"), &AFerrataPawn::MoveUp);
            return;
        }
        if (ScenarioStep == 0 || ScenarioStep == 2)
        {
            const auto* Environment = Cast<AFerrataEnvironment>(UGameplayStatics::GetActorOfClass(this, AFerrataEnvironment::StaticClass()));
            const auto* Span = Environment ? Environment->GetCableSpan(0) : nullptr;
            APlayerController* Controller = Cast<APlayerController>(Pawn->GetController());
            if (!Span || !Controller)
            {
                Finish(false, TEXT("Hardware captures require the first cable span and player camera."));
                return;
            }
            const auto& Grip = Sim.GetHold(1)->position;
            const FVector Focus = ScenarioStep == 0 ? Span->Sample(0.64) : FVector(Grip.x, Grip.y, Grip.z);
            const FVector Eye = Focus + FVector(-34, -11, 11);
            const FRotator Aim = (Focus - Eye).Rotation();
            if (!VisualReviewCamera)
            {
                FActorSpawnParameters Params;
                Params.Owner = this;
                Params.ObjectFlags |= RF_Transient;
                Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
                VisualReviewCamera = GetWorld()->SpawnActor<ACameraActor>(Eye, Aim, Params);
            }
            if (!VisualReviewCamera)
            {
                Finish(false, TEXT("Could not create the hardware review camera."));
                return;
            }
            VisualReviewCamera->SetActorLocationAndRotation(Eye, Aim);
            VisualReviewCamera->GetCameraComponent()->SetFieldOfView(53);
            Controller->SetViewTarget(VisualReviewCamera);
            Record(TEXT("temporary_hardware_detail_camera"));
            NextActionAt = Now + 1.2;
        }
        else if (ScenarioStep == 1 || ScenarioStep == 3)
        {
            Capture(ScenarioStep == 1 ? TEXT("04_wire_rope_detail") : TEXT("05_staple_detail"));
        }
        else
        {
            Finish(Sim.AttachedCount() == 2, TEXT("Captured the first wire span and ribbed staple during a protected ascent."));
        }
        ++ScenarioStep;
        return;
    }
    if (Scenario == TEXT("ascent") && InsectDefenseStep == 2 && State.hazard == vf::HazardKind::None)
    {
        if (!CheckInsectVisual(false)) return;
        if (State.phase != vf::ClimbPhase::Climbing || State.stamina < 99 || State.falls != 0
            || State.message.rfind("INSECTS PASSED /", 0) != 0)
        { Finish(false, TEXT("Tucking the face did not preserve grip through the insect encounter.")); return; }
        Record(TEXT("insect_defense_preserved_grip"));
        InsectDefenseStep = 3;
    }
    if (Scenario == TEXT("insects") && bHazardObserved && State.hazard == vf::HazardKind::None)
    {
        if (!CheckInsectVisual(false)) return;
        Finish(State.phase == vf::ClimbPhase::Climbing && State.row == vf::ClimbSimulation::InsectRow
            && State.falls == 0 && Sim.AttachedCount() == 2 && State.stamina >= 85 && State.stamina < 90
            && State.message.rfind("INSECTS PASSED /", 0) == 0,
            TEXT("Ignored the visible four-second insect warning: grip reduced, no arbitrary fall, both clips still attached."));
        return;
    }
    if (Scenario == TEXT("ascent") && State.phase == vf::ClimbPhase::Climbing
        && State.row == EarlyVisibilityRow && !bEarlyNeutralCaptured)
    {
        if (!CheckNeutralRungVisibility(TEXT("ascent_early_neutral_rungs"))) return;
        Capture(TEXT("04_neutral_settled_early"));
        bEarlyNeutralCaptured = true;
        return;
    }
    if (Scenario == TEXT("ascent") && State.phase == vf::ClimbPhase::Climbing && !HasPendingClipTransfers()
        && FParse::Param(FCommandLine::Get(), TEXT("VFFootContacts")) && CaptureCamalenoFooting()) return;
    if (Scenario == TEXT("fatal") && State.phase == vf::ClimbPhase::Dead)
    {
        const bool bExpected = ScenarioStep == 7 && bHazardObserved && Sim.AttachedCount() == 0
            && State.falls == 1 && State.row == vf::ClimbSimulation::FirstMissingRow - 1
            && State.message.find("FATAL IMPACT") != std::string::npos && State.fallDistance < 1000;
        Finish(bExpected, bExpected
            ? TEXT("Stood and climbed two staples with both clips detached. A later missing-rung misstep caused fatal terrain impact.")
            : TEXT("Fatal-misstep result did not match the expected missing-rung fall with both clips detached."));
        return;
    }
    if (Scenario == TEXT("ascent") && State.phase == vf::ClimbPhase::Complete)
    {
        Finish(bEarlyNeutralCaptured && NaturalGapCaptures==2 && State.condition==vf::AttemptCondition::Calm && State.falls==0
            && Sim.AttachedCount()==2 && State.row==vf::ClimbSimulation::LastRow,
            TEXT("Completed Camaleño with the leftward rock traverse, long reaches, five cable transfers and no falls."));
        return;
    }
    if (State.phase == vf::ClimbPhase::Dead || State.phase == vf::ClimbPhase::Complete)
    {
        Finish(false, TEXT("Reached an unexpected terminal gameplay state."));
        return;
    }
    if (State.phase == vf::ClimbPhase::Arrested)
    {
        if (Scenario==TEXT("wet"))
        {
            Finish(ScenarioStep==3 && bHazardObserved && State.falls==1 && Sim.AttachedCount()==2,
                TEXT("A rested long reach crossed the wet gap. A fatigued reach back slipped and the cable caught the fall."));
            return;
        }
        if (Scenario == TEXT("misstep"))
        {
            const bool bExpected = ScenarioStep == 2 && bHazardObserved && Sim.AttachedCount() == 2
                && State.falls == 1 && State.row == vf::ClimbSimulation::FirstMissingRow - 1;
            Finish(bExpected, bExpected
                ? TEXT("A protected reach for the missing rung caused a fall that the lanyard arrested; no move to the missing hold succeeded.")
                : TEXT("Protected misstep did not preserve the expected attachment, row and missing-rung failure evidence."));
            return;
        }
        if (Scenario == TEXT("protected") && ScenarioStep == 1 && Sim.AttachedCount() > 0
            && State.falls == 1 && State.row == ProtectedReleaseRow)
        {
            Capture(TEXT("04_fall_arrested"));
            ScenarioStep = 2;
            return;
        }
        if (Scenario == TEXT("protected") && ScenarioStep == 2)
        {
            Input(TEXT("recover_from_lanyard"), &AFerrataPawn::Recover);
            ScenarioStep = 3;
            return;
        }
        if ((Scenario == TEXT("loose") || Scenario == TEXT("wind") || Scenario == TEXT("rockfall")) && bHazardObserved)
        {
            if (Scenario == TEXT("rockfall") && !CheckRockfallFinished()) return;
            Finish(Sim.AttachedCount() > 0 && State.falls == 1, TEXT("Observed the warned hazard cause a fall and the attached lanyard arrest it."));
            return;
        }
        if (Scenario == TEXT("tremor"))
        {
            if (!CheckRockfallFinished()) return;
            Finish(ScenarioStep == 1 && bHazardObserved && State.falls == 1 && Sim.AttachedCount() == 2,
                TEXT("The warned aftershock depleted grip and the seated clips arrested the fall."));
            return;
        }
        Finish(false, TEXT("Unexpected fall arrest while navigating the intended safe route."));
        return;
    }
    if (State.phase == vf::ClimbPhase::Falling)
    {
        if (Scenario == TEXT("ascent") || (ScenarioStep == 0 && !bHazardObserved))
            Finish(false, TEXT("Unexpected fall before the scripted scenario trigger."));
        else NextActionAt = Now + 0.1;
        return;
    }
    if (Scenario == TEXT("protected") && ScenarioStep == 3)
    {
        Finish(State.phase == vf::ClimbPhase::Climbing && State.row == ProtectedReleaseRow && State.falls == 1,
               TEXT("Protected fall arrested; recovery returned the climber to the sound hold."));
        return;
    }
    if (Scenario == TEXT("protected") && State.row == ProtectedReleaseRow && ScenarioStep == 0)
    {
        Input(TEXT("release_protected_hold"), &AFerrataPawn::ReleaseHold);
        ScenarioStep = 1;
        return;
    }
    if (Scenario==TEXT("fatal") && (State.row>=vf::ClimbSimulation::FirstMissingRow-3 || ScenarioStep>0))
    {
        if (HasPendingClipTransfers()) return;
        if (ScenarioStep==0)
        {
            if (!RequestClipTransfer(TEXT("detach_left_clip"),0)) return;
        }
        else if (ScenarioStep==1)
        {
            if (!RequestClipTransfer(TEXT("detach_right_clip"),1)) return;
            NextActionAt=Now+1.5;
        }
        else
        {
            if (Sim.AttachedCount()!=0 || State.falls!=0 || State.phase!=vf::ClimbPhase::Climbing)
            { Finish(false,TEXT("The climber could not stay on the wall with both clips detached.")); return; }
            if (ScenarioStep==2)
                Input(TEXT("inspect_free_hanging_hooks"),&AFerrataPawn::InspectGear);
            else if (ScenarioStep==3)
                Capture(TEXT("04_standing_unclipped"));
            else if (ScenarioStep<=5)
            {
                const int32 Previous=State.row;
                MoveAlongRoute(TEXT("climb_sound_staple_unclipped"));
                if (State.row!=Previous+1 || State.falls!=0 || State.phase!=vf::ClimbPhase::Climbing)
                { Finish(false,TEXT("A sound move incorrectly failed solely because the clips were off.")); return; }
            }
            else if (ScenarioStep==6)
            {
                MoveAlongRoute(TEXT("reach_missing_rung_unprotected"));
                bHazardObserved=State.phase==vf::ClimbPhase::Falling && State.row==vf::ClimbSimulation::FirstMissingRow-1
                    && State.message.find("MISSING RUNG")!=std::string::npos;
                if (!bHazardObserved) Finish(false,TEXT("The unprotected move did not trigger the expected missing-rung fall."));
            }
        }
        ++ScenarioStep;
        return;
    }
    if (Scenario==TEXT("wet") && (State.row>=vf::ClimbSimulation::FirstMissingRow-1 || ScenarioStep>0))
    {
        const int32 Gap=vf::ClimbSimulation::FirstMissingRow;
        if (ScenarioStep==0)
        {
            if (State.condition!=vf::AttemptCondition::Wet || State.stamina<vf::ClimbSimulation::WetReachMinGrip)
            { Finish(false,TEXT("Wet scenario did not start the long reach with rested grip.")); return; }
            Capture(TEXT("04_wet_rock_warning"));
            ScenarioStep=1;
        }
        else if (ScenarioStep==1)
        {
            if (VistaCaptureStep < 3)
            {
                switch (VistaCaptureStep++)
                {
                    case 0:
                        Input(TEXT("look_out_in_the_rain"), &AFerrataPawn::ViewVista);
                        NextActionAt = Now + 1.25;
                        break;
                    case 1: Capture(TEXT("04_wet_valley_panorama")); break;
                    case 2: Input(TEXT("return_to_the_wet_wall"), &AFerrataPawn::ViewVista); break;
                }
                return;
            }
            const int32 Direction=Sim.GapLeanDirection(1);
            if (State.lean!=Direction)
                Input(TEXT("lean_before_wet_reach"),Direction<0?&AFerrataPawn::MoveLeft:&AFerrataPawn::MoveRight);
            else
            {
                MoveAlongRoute(TEXT("rested_wet_reach_succeeds"));
                if (State.phase!=vf::ClimbPhase::Climbing || State.row!=Gap+1)
                { Finish(false,TEXT("Rested wet reach failed to cross the gap.")); return; }
                ScenarioStep=2;
            }
        }
        else if (ScenarioStep==2)
        {
            const bool bTired=State.stamina<vf::ClimbSimulation::WetReachMinGrip-1;
            if (State.row==Gap+2)
                MoveAlongRoute(TEXT("controlled_descent_to_test_grip"),-1);
            else if (!bTired)
                MoveAlongRoute(TEXT("repeat_move_without_rest"));
            else if (State.lean!=Sim.GapLeanDirection(-1))
                Input(TEXT("lean_back_for_tired_wet_reach"),Sim.GapLeanDirection(-1)<0?&AFerrataPawn::MoveLeft:&AFerrataPawn::MoveRight);
            else
            {
                MoveAlongRoute(TEXT("low_grip_wet_reach_slips"),-1);
                bHazardObserved=State.phase==vf::ClimbPhase::Falling && State.row==Gap+1
                    && State.message.rfind("WET REACH /",0)==0;
                if (!bHazardObserved) Finish(false,TEXT("Expected a wet-rock slip during the tired long reach."));
                ScenarioStep=3;
            }
            NextActionAt=Now+0.255;
        }
        return;
    }
    if (Scenario == TEXT("misstep") && State.row == vf::ClimbSimulation::FirstMissingRow - 1)
    {
        if (State.clips[0] != 1 || State.clips[1] != 1)
        {
            Navigate(); // Complete the anchor transfer before testing the missing hold.
            return;
        }
        if (ScenarioStep == 0)
        {
            Capture(TEXT("04_missing_rung_ahead"));
            ScenarioStep = 1;
        }
        else if (ScenarioStep == 1)
        {
            MoveAlongRoute(TEXT("reach_missing_rung_protected"));
            ScenarioStep = 2;
            bHazardObserved = State.phase == vf::ClimbPhase::Falling && State.row == vf::ClimbSimulation::FirstMissingRow - 1
                && State.message.find("MISSING RUNG") != std::string::npos;
            if (!bHazardObserved) Finish(false, TEXT("The protected move did not trigger the expected missing-rung fall."));
        }
        return;
    }
    if (Scenario == TEXT("ascent") && State.row == vf::ClimbSimulation::AnchorPoints[1] && GearCaptureStep < 5)
    {
        if (GearCaptureStep == 0)
        {
            Input(TEXT("inspect_gear_at_anchor"), &AFerrataPawn::InspectGear);
            GearCaptureStep = 1;
        }
        else if (GearCaptureStep == 1)
        {
            if (bSceneryCompareRequested)
            {
                auto* Toe = FindObjectFast<UProceduralMeshComponent>(Pawn->Environment, TEXT("CamalenoCliffToe"));
                if (CaptureSceneryComparison(ToeGroundStep, TEXT("04_gear_original_ground"),
                        TEXT("Gear view comparison requires the prepared Camaleño toe finish."), [this, Toe](bool bCandidate) {
                        if (Toe) Toe->SetVisibility(false);
                        const auto* Apron = FindObjectFast<UProceduralMeshComponent>(Pawn->Environment, TEXT("StartingGroundSurface"));
                        const auto* Terrain = FindObjectFast<UProceduralMeshComponent>(Pawn->Environment, TEXT("RealCamalenoGeography"));
                        return SetSceneryMaterialStrength(Apron, TEXT("CamalenoToeFinish"), bCandidate)
                            && SetSceneryMaterialStrength(Terrain, TEXT("CamalenoToeFinish"), bCandidate);
                    })) return;
                if (CaptureSceneryComparison(ToeReliefStep, TEXT("04_gear_toe_material_only"),
                        TEXT("Gear view comparison requires the fitted toe relief."), [Toe](bool bCandidate) {
                        if (!Toe || Toe->GetNumSections() == 0) return false;
                        Toe->SetVisibility(bCandidate);
                        return true;
                    })) return;
            }
            Capture(TEXT("04_gear_closed"));
            GearCaptureStep = 2;
        }
        else if (GearCaptureStep == 2)
        {
            if (!RequestClipTransfer(TEXT("detach_left_for_visual_check"), 0)) return;
            NextActionAt = Now;
            GearCaptureStep = 3;
        }
        else if (GearCaptureStep == 3)
        {
            if (Pawn->GetClipVisualPhase(0) == 2 && Pawn->GetClipGateAngle(0) > 5 && State.clips[1] >= 0)
            {
                Capture(TEXT("04_gear_left_open"));
                GearCaptureStep = 4;
            }
            else if (!Pawn->IsClipTransferPending(0))
                Finish(false, TEXT("Visual transfer replay missed the open left gate with the right clip attached."));
        }
        else if (!HasPendingClipTransfers() && State.clips[0] == 1 && State.clips[1] == 1)
        {
            Input(TEXT("finish_gear_inspection"), &AFerrataPawn::InspectGear);
            GearCaptureStep = 5;
        }
        else Navigate();
        return;
    }
    if (Scenario==TEXT("ascent") && ((State.row==8 && NaturalGapCaptures==0) || (State.row==16 && NaturalGapCaptures==1)))
    {
        if (!CheckSettledHands(TEXT("rock_contact_between_spaced_staples"))) return;
        Capture(State.row==8 ? TEXT("04_lower_rock_contact") : TEXT("04_upper_rock_contact"));
        ++NaturalGapCaptures;
        return;
    }
    if (Scenario==TEXT("ascent") && State.row==vf::ClimbSimulation::AnchorPoints[2]+2 && !bTraverseCaptured)
    {
        if (!CheckSettledHands(TEXT("natural_rock_contacts_in_left_traverse"))) return;
        Capture(TEXT("04_left_traverse_rock_grips"));
        bTraverseCaptured=true;
        return;
    }
    if (Scenario==TEXT("ascent") && State.row==vf::ClimbSimulation::AnchorPoints[2]+3 && !bTraverseDetailCaptured)
    {
        if (!CheckSettledHands(TEXT("natural_rock_contacts_near_traverse_end"))) return;
        Capture(TEXT("04_traverse_end_rock_grips"));
        bTraverseDetailCaptured=true;
        return;
    }
    if (Scenario == TEXT("loose") && State.row == vf::ClimbSimulation::LooseRow)
    {
        if (!bHazardObserved)
        {
            if (State.looseSeconds <= 0) { Finish(false, TEXT("Expected the loose-rung warning before failure.")); return; }
            bHazardObserved = true;
            Capture(TEXT("04_loose_rung_warning"));
        }
        else NextActionAt = Now + 0.1;
        return;
    }
    if (State.hazard != vf::HazardKind::None)
    {
        if (State.hazard == vf::HazardKind::Tremor)
        {
            if (Scenario != TEXT("tremor"))
            {
                if (!State.braced) Input(TEXT("brace_for_tremor"), &AFerrataPawn::Brace);
                else NextActionAt = Now + 0.1;
                return;
            }
            if (State.row != vf::ClimbSimulation::TremorRow)
            { Finish(false, TEXT("The tremor started outside the authored rock stance.")); return; }
            if (!bHazardObserved && Sim.TremorStrength() == 0)
            {
                bHazardObserved = true;
                Capture(TEXT("04_tremor_warning"));
            }
            else if (ScenarioStep == 0 && Pawn->bRockfallVisualTriggered) ScenarioStep = 1;
            else NextActionAt = Now + 0.1;
            return;
        }
        if (State.hazard == vf::HazardKind::Insects)
        {
            if (Scenario == TEXT("insects"))
            {
                if (!bHazardObserved)
                {
                    if (State.row != vf::ClimbSimulation::InsectRow || State.hazardSeconds <= 3.0)
                    { Finish(false, TEXT("Insect warning was missing or too late at its route checkpoint.")); return; }
                    if (!CheckInsectVisual(true)) return;
                    bHazardObserved = true;
                    Capture(TEXT("04_insect_warning"));
                }
                else NextActionAt = Now + 0.1;
            }
            else if (!State.braced)
            {
                Input(TEXT("tuck_face_for_insects"), &AFerrataPawn::Brace);
                InsectDefenseStep = 1;
            }
            else if (Scenario == TEXT("ascent") && InsectDefenseStep == 1)
            {
                if (!CheckInsectVisual(true)) return;
                Capture(TEXT("04_insect_face_tucked"));
                InsectDefenseStep = 2;
            }
            else NextActionAt = Now + 0.1;
            return;
        }
        const bool bDeliberateHit = (Scenario == TEXT("wind") && State.hazard == vf::HazardKind::Wind)
            || (Scenario == TEXT("rockfall") && State.hazard == vf::HazardKind::Rockfall);
        if (bDeliberateHit)
        {
            const int32 ExpectedRow = State.hazard == vf::HazardKind::Wind
                ? vf::ClimbSimulation::WindRow : vf::ClimbSimulation::RockfallRow;
            if (State.row != ExpectedRow)
            { Finish(false, TEXT("Hazard warning appeared at an unexpected physical route checkpoint.")); return; }
            if (!bHazardObserved)
            {
                bHazardObserved = true;
                Capture(TEXT("04_hazard_warning"));
            }
            else NextActionAt = Now + 0.1;
            return;
        }
        if (State.hazard == vf::HazardKind::Wind)
        {
            if (!State.braced) Input(TEXT("brace_for_wind"), &AFerrataPawn::Brace);
            else NextActionAt = Now + 0.1;
            return;
        }
        if (Sim.IsInRockfallPath())
        {
            const auto* Hold=Sim.GetHold(State.row);
            const bool bLeanLeft=Hold && Hold->position.y<=State.rockfallCenterY;
            Input(bLeanLeft?TEXT("lean_left_out_of_rockfall"):TEXT("lean_right_out_of_rockfall"),
                bLeanLeft?&AFerrataPawn::MoveLeft:&AFerrataPawn::MoveRight);
            return;
        }
        NextActionAt = Now + 0.1;
        return;
    }
    if (!bMidpointCaptured && State.row >= vf::ClimbSimulation::LastRow / 2)
    {
        if (Scenario == TEXT("ascent") && !CheckNeutralRungVisibility(TEXT("ascent_midpoint_neutral_rungs"))) return;
        bMidpointCaptured = true;
        Capture(TEXT("04_mid_cliff"));
        return;
    }
    const int32 VistaReviewEnd = bExposureReviewRequested ? 6 : 5;
    if (Scenario == TEXT("ascent") && State.row >= vf::ClimbSimulation::LastRow / 2 && VistaCaptureStep < VistaReviewEnd)
    {
        if (VistaCaptureStep == 0)
        {
            Input(TEXT("look_out_over_valley"), &AFerrataPawn::ViewVista);
            VistaCaptureStep = 1;
        }
        else if (VistaCaptureStep == 1)
        {
            const FRotator View = Pawn->Camera->GetComponentRotation();
            const FRotator Vista = Pawn->VistaView();
            const bool bFramed = Pawn->bViewVista
                && FMath::Abs(FRotator::NormalizeAxis(View.Yaw - Vista.Yaw)) <= 1.0
                && FMath::Abs(FRotator::NormalizeAxis(View.Pitch - Vista.Pitch)) <= 1.0;
            if (WaitForPoseToSettle(bFramed, CameraSettleDeadline)) return;
            if (!bFramed)
            {
                Finish(false, TEXT("The game camera left the selected valley view during the scenery comparison."));
                return;
            }
            if (bExposureReviewRequested && !bValleyGlanceCaptured)
            {
                Capture(TEXT("04_valley_first_glance"));
                bValleyGlanceCaptured = true;
                NextActionAt = Now + 3.0;
                return;
            }
            if (CaptureSceneryComparison(ValleyToneStep, TEXT("04_valley_original_photo_tone"),
                    TEXT("Valley comparison requires the generated terrain material."), [this](bool bCandidate) {
                    const auto* Terrain = FindObjectFast<UProceduralMeshComponent>(Pawn->Environment, TEXT("RealCamalenoGeography"));
                    return SetSceneryMaterialStrength(Terrain, TEXT("VistaPhotometricStrength"), bCandidate);
                })) return;
            if (CaptureSceneryComparison(FieldBoundaryStep, TEXT("04_valley_original_field_boundary"),
                    TEXT("Valley comparison requires the fitted meadow boundary."), [this](bool bCandidate) {
                    auto* Boundary = FindObjectFast<UProceduralMeshComponent>(Pawn->Environment, TEXT("CamalenoFieldBoundary"));
                    if (!Boundary || Boundary->GetNumSections() == 0) return false;
                    Boundary->SetVisibility(bCandidate);
                    return true;
                })) return;
            if (CaptureSceneryComparison(ValleyHazeStep, TEXT("04_valley_previous_air"),
                    TEXT("Valley comparison requires Camaleño's height fog."), [this](bool bCandidate) {
                    auto* Fog = Pawn->Environment->FindComponentByClass<UExponentialHeightFogComponent>();
                    if (!Fog) return false;
                    if (!bCandidate) ValleyHazeDensity = Fog->SecondFogData.FogDensity;
                    Fog->SetSecondFogDensity(bCandidate ? ValleyHazeDensity : 0.0015f);
                    return true;
                })) return;
            if (CaptureSceneryComparison(SlopeReliefStep, TEXT("04_valley_previous_slope"),
                    TEXT("Valley comparison requires the prepared slope relief material."), [this](bool bCandidate) {
                    const auto* Terrain = FindObjectFast<UProceduralMeshComponent>(Pawn->Environment, TEXT("RealCamalenoGeography"));
                    return SetSceneryMaterialStrength(Terrain, TEXT("CamalenoSlopeRelief"), bCandidate);
                })) return;
            if (CaptureSceneryComparison(ValleyCanopyStep, TEXT("04_valley_previous_canopy"),
                    TEXT("Valley comparison requires the fitted distant crowns."), [this](bool bCandidate) {
                    auto* Canopy = FindObjectFast<UInstancedStaticMeshComponent>(Pawn->Environment, TEXT("CamalenoValleyCanopy"));
                    if (!Canopy || Canopy->GetInstanceCount() == 0) return false;
                    Canopy->SetVisibility(bCandidate);
                    return true;
                })) return;
            Capture(TEXT("04_valley_panorama"));
            VistaCaptureStep = 2;
        }
        else if (VistaCaptureStep == 2)
        {
            APlayerController* Controller = Cast<APlayerController>(Pawn->GetController());
            const UCameraComponent* PlayerCamera = Pawn->FindComponentByClass<UCameraComponent>();
            if (!Controller || !PlayerCamera)
            { Finish(false, TEXT("Scenery review requires the current player camera.")); return; }
            FActorSpawnParameters Params;
            Params.Owner = this;
            Params.ObjectFlags |= RF_Transient;
            Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
            const FRotator ReviewAim = bRidgeBenchmarkRequested ? Pawn->VistaView() : FRotator(-30, -110, 0);
            VisualReviewCamera = GetWorld()->SpawnActor<ACameraActor>(PlayerCamera->GetComponentLocation(), ReviewAim, Params);
            if (!VisualReviewCamera)
            { Finish(false, TEXT("Could not create the temporary scenery review camera.")); return; }
            UCameraComponent* ReviewCamera = VisualReviewCamera->GetCameraComponent();
            ReviewCamera->SetFieldOfView(PlayerCamera->FieldOfView);
            ReviewCamera->SetAspectRatio(PlayerCamera->AspectRatio);
            ReviewCamera->bConstrainAspectRatio = PlayerCamera->bConstrainAspectRatio;
            ReviewCamera->bOverrideAspectRatioAxisConstraint = PlayerCamera->bOverrideAspectRatioAxisConstraint;
            ReviewCamera->AspectRatioAxisConstraint = PlayerCamera->AspectRatioAxisConstraint;
            ReviewCamera->PostProcessSettings = PlayerCamera->PostProcessSettings;
            ReviewCamera->PostProcessBlendWeight = PlayerCamera->PostProcessBlendWeight;
            Controller->SetViewTarget(VisualReviewCamera);
            Record(TEXT("visual_review_camera_at_player_location_not_input_test"));
            const TSharedPtr<FJsonObject> Entry = Actions.Last()->AsObject();
            const FVector Location = PlayerCamera->GetComponentLocation();
            Entry->SetNumberField(TEXT("cameraXcm"), Location.X);
            Entry->SetNumberField(TEXT("cameraYcm"), Location.Y);
            Entry->SetNumberField(TEXT("cameraZcm"), Location.Z);
            Entry->SetNumberField(TEXT("yawDegrees"), ReviewAim.Yaw);
            Entry->SetNumberField(TEXT("pitchDegrees"), ReviewAim.Pitch);
            Entry->SetNumberField(TEXT("fieldOfViewDegrees"), PlayerCamera->FieldOfView);
            NextActionAt = Now + (bRidgeBenchmarkRequested ? 2.5 : 0.65);
            VistaCaptureStep = 3;
        }
        else if (VistaCaptureStep == 3)
        {
            if (bRidgeBenchmarkRequested)
            {
                if (bPastureCompareRequested && CaptureSceneryComparison(PastureFinishStep, TEXT("04_pasture_previous_finish"),
                        TEXT("Pasture comparison requires the prepared Camaleño ground material."), [this](bool bCandidate) {
                            const auto* Terrain = FindObjectFast<UProceduralMeshComponent>(Pawn->Environment, TEXT("RealCamalenoGeography"));
                            return SetSceneryMaterialStrength(Terrain, TEXT("CamalenoPastureFinish"), bCandidate);
                        }, true)) return;
                if (bPastureCompareRequested && CaptureSceneryComparison(PastureCrownsStep, TEXT("04_pasture_previous_crowns"),
                        TEXT("Pasture comparison requires the fitted roadside crowns."), [this](bool bCandidate) {
                            auto* Crowns = FindObjectFast<UInstancedStaticMeshComponent>(Pawn->Environment, TEXT("CamalenoPastureDressing"));
                            if (!Crowns || Crowns->GetInstanceCount() == 0) return false;
                            Crowns->SetVisibility(bCandidate);
                            return true;
                        }, true)) return;
                Capture(TEXT("04_ridge_fixed_view"));
                CanopyBenchmarkStage = 1;
                VistaCaptureStep = 4;
                return;
            }
            if (CaptureSceneryComparison(RoadDetailStep, TEXT("04_meadow_aerial_road"),
                    TEXT("Road comparison requires the generated road surface."), [this](bool bCandidate) {
                    auto* Road = FindObjectFast<UProceduralMeshComponent>(Pawn->Environment, TEXT("CamalenoRoadSurface"));
                    if (!Road || Road->GetNumSections() == 0) return false;
                    Road->SetVisibility(bCandidate);
                    return true;
                })) return;
            if (CaptureSceneryComparison(BankCoverStep, TEXT("04_meadow_original_bank"),
                    TEXT("Meadow comparison requires the instanced bank vegetation."), [this](bool bCandidate) {
                    auto* Bank = FindObjectFast<UInstancedStaticMeshComponent>(Pawn->Environment, TEXT("CamalenoBankGrass"));
                    auto* Scrub = FindObjectFast<UInstancedStaticMeshComponent>(Pawn->Environment, TEXT("CamalenoBankScrub"));
                    if (!Bank || Bank->GetInstanceCount() == 0 || !Scrub || Scrub->GetInstanceCount() == 0) return false;
                    Bank->SetVisibility(bCandidate);
                    Scrub->SetVisibility(bCandidate);
                    return true;
                })) return;
            if (CaptureSceneryComparison(ApproachCanopyStep, TEXT("04_meadow_original_canopy"),
                    TEXT("Meadow comparison requires the PNOA-fitted approach trees."), [this](bool bCandidate) {
                    auto* Canopy = FindObjectFast<UInstancedStaticMeshComponent>(Pawn->Environment, TEXT("CamalenoApproachCanopy"));
                    if (!Canopy || Canopy->GetInstanceCount() == 0) return false;
                    Canopy->SetVisibility(bCandidate);
                    return true;
                })) return;
            if (CaptureSceneryComparison(RoadFinishStep, TEXT("04_meadow_previous_asphalt"),
                    TEXT("Meadow comparison requires the prepared Camaleño asphalt."), [this](bool bCandidate) {
                    const auto* Road = FindObjectFast<UProceduralMeshComponent>(Pawn->Environment, TEXT("CamalenoRoadSurface"));
                    return SetSceneryMaterialStrength(Road, TEXT("CamalenoRoadFinish"), bCandidate);
                })) return;
            if (GEngine)
            {
                GEngine->Exec(GetWorld(), TEXT("InvestigateTexture T_CamalenoPNOA_Near"));
                GEngine->Exec(GetWorld(), TEXT("InvestigateTexture T_ForestGround_BaseColor"));
            }
            Capture(TEXT("04_meadow_lookdown"));
            if (bCanopyBenchmarkRequested) CanopyBenchmarkStage = 1;
            VistaCaptureStep = 4;
        }
        else if (VistaCaptureStep == 4)
        {
            if (bCanopyInspectRequested && CanopyInspectStep == 0)
            {
                const AFerrataEnvironment* Environment = Cast<AFerrataEnvironment>(UGameplayStatics::GetActorOfClass(this,AFerrataEnvironment::StaticClass()));
                TArray<UInstancedStaticMeshComponent*> Instances;
                if (Environment) Environment->GetComponents(Instances);
                UInstancedStaticMeshComponent* Canopy = nullptr;
                for (UInstancedStaticMeshComponent* Component : Instances)
                    if (Component->GetFName() == TEXT("BroadCanopyTrial")) Canopy = Component;
                FTransform Instance;
                if (!IsValid(VisualReviewCamera) || !Canopy || !Canopy->GetStaticMesh()
                    || Canopy->GetInstanceCount() == 0 || !Canopy->GetInstanceTransform(0,Instance,true))
                { Finish(false,TEXT("Canopy inspection requires the meadow camera and a BroadCanopyTrial mesh instance.")); return; }
                const FVector Target = Instance.TransformPosition(Canopy->GetStaticMesh()->GetBounds().Origin);
                const FVector Eye = VisualReviewCamera->GetActorLocation();
                const FRotator Rotation = (Target-Eye).Rotation();
                VisualReviewCamera->SetActorRotation(Rotation);
                VisualReviewCamera->GetCameraComponent()->SetFieldOfView(35.0f);
                Record(TEXT("zoomed_canopy_visual_inspection_from_player_eye_not_input_test"));
                const TSharedPtr<FJsonObject> Entry = Actions.Last()->AsObject();
                Entry->SetNumberField(TEXT("cameraXcm"),Eye.X);
                Entry->SetNumberField(TEXT("cameraYcm"),Eye.Y);
                Entry->SetNumberField(TEXT("cameraZcm"),Eye.Z);
                Entry->SetNumberField(TEXT("targetXcm"),Target.X);
                Entry->SetNumberField(TEXT("targetYcm"),Target.Y);
                Entry->SetNumberField(TEXT("targetZcm"),Target.Z);
                Entry->SetNumberField(TEXT("yawDegrees"),Rotation.Yaw);
                Entry->SetNumberField(TEXT("pitchDegrees"),Rotation.Pitch);
                Entry->SetNumberField(TEXT("fieldOfViewDegrees"),35.0);
                Entry->SetStringField(TEXT("limitation"),TEXT("Visual-only zoom to first BroadCanopyTrial instance's transformed source-mesh bounds center, approximating crown center. Camera stays at the player eye; 35-degree FOV differs from ordinary gameplay. Occlusion is retained. Excluded from canopy benchmark sampling."));
                NextActionAt = Now+0.65;
                CanopyInspectStep = 1;
                return;
            }
            if (bCanopyInspectRequested && CanopyInspectStep == 1)
            {
                Capture(TEXT("04_canopy_inspection"));
                CanopyInspectStep = 2;
                return;
            }
            RestorePlayerView();
            Record(TEXT("restore_player_view_after_visual_review"));
            Input(TEXT("return_to_cliff"), &AFerrataPawn::ViewVista);
            VistaCaptureStep = 5;
        }
        else
        {
            Capture(TEXT("04_back_at_the_wall"));
            VistaCaptureStep = 6;
        }
        return;
    }
    Navigate();
}

void AFerrataPlaytest::Navigate()
{
    if (HasPendingClipTransfers()) return;
    const auto& Sim = Pawn->Simulation();
    const auto& State = Sim.State();
    if (State.stamina < 35 && Sim.GetHold(State.row)->gripLoad < 1.48)
    {
        Record(TEXT("rest_on_sound_hold"));
        NextActionAt = Now + 2;
        return;
    }
    if (Sim.AtAnchor())
    {
        const int32 Target=Sim.SegmentAt(State.row);
        const bool bMeasurePandilloGrip = bDetailedClipClearance && Pawn->GetActiveCourse() == FerrataCourses::Pandillo
            && (State.row == vf::pandillo::LedgeStart - 4 || State.row == vf::pandillo::LedgeStart + 4);
        for (int32 Clip = 0; Clip < 2; ++Clip)
        {
            if (State.clips[Clip] == Target) continue;
            if (Sim.AttachedCount() == 0) { Finish(false, TEXT("Safe ascent driver unexpectedly lost both clip attachments.")); return; }
            const TCHAR* Name = Clip == 0 ? TEXT("transfer_left_clip") : TEXT("transfer_right_clip");
            if (bMeasurePandilloGrip) BeginClipProbe(Name, Clip);
            else RequestClipTransfer(Name, Clip);
            return;
        }
    }
    const int32 GapLean=Sim.GapLeanDirection(1);
    if (GapLean!=0 && State.lean!=GapLean)
    {
        Input(GapLean<0?TEXT("lean_left_for_long_reach"):TEXT("lean_right_for_long_reach"),
            GapLean<0?&AFerrataPawn::MoveLeft:&AFerrataPawn::MoveRight);
        return;
    }
    const vf::MoveDirection Direction=Sim.NextDirection(1);
    MoveAlongRoute(GapLean!=0?TEXT("reach_past_missing_staple"):
        Direction.lateral<0?TEXT("traverse_left"):Direction.lateral>0?TEXT("traverse_right"):TEXT("follow_course"));

}

void AFerrataPlaytest::SampleLanyards()
{
    if (LanyardPoseVersion==Pawn->GetGearPoseVersion()) return;
    LanyardPoseVersion=Pawn->GetGearPoseVersion();
    const auto& State=Pawn->Simulation().State();
    if (State.phase == vf::ClimbPhase::Dead) return;
    const double SampleInterval = Now - LastLanyardSampleTime;
    LastLanyardSampleTime = Now;
    double CableDistances[2]={0,0};
    bool bSeated[2]={false,false};
    for (int32 Side=0; Side<2; ++Side)
    {
        FVector Points[FFerrataLanyard::RopePointCount];
        if (!ReadTubeCenters(*Pawn->Tethers[Side], 0, Points))
        { LanyardSamples.bFinite=false; continue; }
        double Length=0;
        for (int32 Ring=0; Ring<FFerrataLanyard::RopePointCount; ++Ring)
        {
            LanyardSamples.bFinite &= !Points[Ring].ContainsNaN();
            if (Ring>0) Length+=FVector::Distance(Points[Ring-1],Points[Ring]);
        }
        const FTransform Hook=Pawn->GetClipWorldPose(Side);
        const FVector Eye=Hook.TransformPosition(FFerrataLanyard::HookEye());
        const FVector Harness=Pawn->GetHarnessPin(Side);
        const double Chord=FVector::Distance(Harness,Eye);
        const int32 ClipPhase = Pawn->GetClipVisualPhase(Side);
        if (SampledClipPhases[Side] == 2 && ClipPhase == 0 && Pawn->IsClipInHand(Side) && SampleInterval > 0 && SampleInterval <= 0.05)
        {
            ++LanyardSamples.Releases;
            LanyardSamples.MaxReleaseStep = FMath::Max(LanyardSamples.MaxReleaseStep, FVector::Distance(Eye, SampledHookEyes[Side]));
        }
        SampledClipPhases[Side] = ClipPhase;
        SampledHookEyes[Side] = Eye;
        const auto& Solver=Pawn->Lanyards[Side];
        LanyardSamples.bFinite &= !Hook.ContainsNaN() && FMath::IsFinite(Length);
        LanyardSamples.MaxEndpointError=FMath::Max3(LanyardSamples.MaxEndpointError,FVector::Distance(Harness,Points[0]),
            FVector::Distance(Eye,Points[FFerrataLanyard::RopePointCount-1]));
        const double ArcError=Length-Solver.GetRopeTargetLength();
        LanyardSamples.MaxRopeLengthError=FMath::Max(LanyardSamples.MaxRopeLengthError,FMath::Abs(ArcError));
        LanyardSamples.MaxRopeOverstretch=FMath::Max(LanyardSamples.MaxRopeOverstretch,ArcError);
        if (ClipPhase!=0) continue;
        const auto* Span=Pawn->Environment?Pawn->Environment->GetCableSpan(State.clips[Side]):nullptr;
        if (Span)
        {
            ++LanyardSamples.Attached;
            if (Scenario == TEXT("clip-weight"))
                LanyardSamples.MaxSeatedRopeClipDepth = FMath::Max(LanyardSamples.MaxSeatedRopeClipDepth,
                    LanyardClipPenetration(Points, Hook));
            const FVector Pivot=Span->Sample(Solver.GetCableAlpha());
            CableDistances[Side]=Solver.GetCableDistance();
            bSeated[Side]=true;
            LanyardSamples.MinAnchorGap = FMath::Min3(LanyardSamples.MinAnchorGap, FVector::Dist(Pivot, Span->Start),
                FVector::Dist(Pivot, Span->End));
            LanyardSamples.MaxCableError=FMath::Max(LanyardSamples.MaxCableError,
                FVector::Distance(Pivot,Hook.TransformPosition(Solver.GetLocalCablePoint())));
            const FVector Axis=Span->End-Span->Start;
            if (FMath::Abs(Axis.Y)>2*FMath::Abs(Axis.Z))
            {
                LanyardSamples.MinTraverseDistance=FMath::Min(LanyardSamples.MinTraverseDistance,CableDistances[Side]);
                LanyardSamples.MaxTraverseDistance=FMath::Max(LanyardSamples.MaxTraverseDistance,CableDistances[Side]);
            }
            if (State.phase==vf::ClimbPhase::Arrested)
            {
                ++LanyardSamples.Loaded;
                LanyardSamples.MaxLoadedChord=FMath::Max(LanyardSamples.MaxLoadedChord,Chord);
                LanyardSamples.MinLoadedSlack=FMath::Min(LanyardSamples.MinLoadedSlack,Length-Chord);
                LanyardSamples.MaxArrestedRopeClipDepth = FMath::Max(LanyardSamples.MaxArrestedRopeClipDepth,
                    LanyardClipPenetration(Points, Hook));
            }
        }
        else if (State.clips[Side]<0)
        {
            ++LanyardSamples.Detached;
            if (Pawn->IsClipInHand(Side) && Pawn->GetHandSupportRow(Side) == INDEX_NONE)
            {
                ++LanyardSamples.Held;
                LanyardSamples.MaxHeldSlack = FMath::Max(LanyardSamples.MaxHeldSlack, Length - Chord);
            }
            else
            {
                Record(TEXT("detached_clip_without_held_pose"));
                Actions.Last()->AsObject()->SetNumberField(TEXT("side"), Side);
            }
        }
    }
    if (bSeated[0] && bSeated[1] && State.clips[0]==State.clips[1])
        LanyardSamples.MinSameCableSpacing=FMath::Min(LanyardSamples.MinSameCableSpacing,
            FMath::Abs(CableDistances[1]-CableDistances[0]));
}

void AFerrataPlaytest::Finish(bool bSuccess, const FString& Message)
{
    if (bFinished) return;
    RestorePlayerView();
    bFinished = true;
    const bool bWetReach=Scenario==TEXT("socueva-wet") || Scenario==TEXT("penarruscos-wet");
    const bool bExpectHeld=Scenario==TEXT("movement") || Scenario==TEXT("fatal") || Scenario==TEXT("ascent") || Scenario==TEXT("clip-weight")
        || Scenario==TEXT("transfer") || Scenario==TEXT("pandillo") || Scenario==TEXT("sorrosal") || Scenario==TEXT("sorrosal-section")
        || bWetReach;
    const bool bExpectLoaded=Scenario==TEXT("protected") || Scenario==TEXT("transfer") || Scenario==TEXT("valdeon-falls")
        || bWetReach;
    const bool bExpectTraverse=Scenario==TEXT("ascent") || Scenario==TEXT("pandillo");
    const bool bLanyardPass=LanyardSamples.bFinite && LanyardSamples.Attached>0 && LanyardSamples.MaxEndpointError<0.1
        && LanyardSamples.MaxCableError<0.1
        && LanyardSamples.MaxRopeOverstretch<0.11
        && (Scenario != TEXT("clip-weight") || LanyardSamples.MaxSeatedRopeClipDepth <= 0.1)
        && (!bExpectTraverse || (bTraverseCaptured && LanyardSamples.MaxTraverseDistance-LanyardSamples.MinTraverseDistance>100))
        && (!bExpectHeld || (LanyardSamples.Held>0 && LanyardSamples.Held == LanyardSamples.Detached
                            && LanyardSamples.Releases>0 && LanyardSamples.MaxReleaseStep<12))
        && (!bExpectLoaded || (LanyardSamples.Loaded>0 && LanyardSamples.MinLoadedSlack<3 && LanyardSamples.MaxArrestedRopeClipDepth<=0.1));
    bPassed = bSuccess && bLanyardPass;
    ResultMessage = bSuccess && !bLanyardPass
        ? TEXT("Rendered lanyard geometry failed a cable, connection, held clip, loaded length or clip clearance check.") : Message;
    FinishedAt = Now;
    Record(bPassed ? TEXT("scenario_passed") : TEXT("scenario_failed"));
    Capture(TEXT("05_result"));
}

void AFerrataPlaytest::WriteResultAndExit()
{
    TSharedRef<FJsonObject> Report = MakeShared<FJsonObject>();
    Report->SetStringField(TEXT("scenario"), Scenario);
    Report->SetBoolField(TEXT("passed"), bPassed);
    Report->SetStringField(TEXT("status"), bPassed ? TEXT("passed") : TEXT("failed"));
    Report->SetStringField(TEXT("summary"), ResultMessage);
    const TCHAR* Method = bWholeCampaign
        ? TEXT("Native rendered campaign through the region and course menus, configured keyboard bindings and all six fitted routes in one isolated game instance.")
        : Scenario == TEXT("valdeon-preview") && FParse::Param(FCommandLine::Get(), TEXT("VFValdeonCrestProbe"))
        ? TEXT("Native rendered bridge replay with a fixed visual comparison camera at the modeled crest.")
        : Scenario.StartsWith(TEXT("socueva"))
        ? TEXT("Native rendered Socueva replay dispatches configured keyboard or gamepad buttons through isolated UPlayerInput. The separate chapel review camera, when enabled, is a documentary view.")
        : Scenario.StartsWith(TEXT("penarruscos"))
        ? TEXT("Native rendered replay dispatches configured keyboard or gamepad buttons through isolated UPlayerInput and captures the ordinary player camera.")
        : TEXT("Native Unreal rendered playback through public Pawn actions. The ascent scenario includes a fixed meadow camera at the player's eye position for its visual review.");
    Report->SetStringField(TEXT("method"), Method);
    Report->SetNumberField(TEXT("elapsedSeconds"), Now);
    Report->SetArrayField(TEXT("actions"), Actions);
    Report->SetArrayField(TEXT("rungViewportChecks"), RungViewportChecks);
    if (bRecordAmbience)
    {
        TArray<TSharedPtr<FJsonValue>> AudioFiles;
        for (const FString& File : AmbienceCaptures)
            AudioFiles.Add(MakeShared<FJsonValueString>(File));
        Report->SetArrayField(TEXT("ambienceCaptures"), AudioFiles);
    }
    if (bWholeCampaign && Pawn && Pawn->Progress)
    {
        TArray<TSharedPtr<FJsonValue>> Results;
        for (int32 Course = 0; Course < FerrataCourses::Count; ++Course)
        {
            TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
            Entry->SetStringField(TEXT("name"), FerrataCourses::Get(Course).Title);
            Entry->SetBoolField(TEXT("completed"), Pawn->Progress->IsCompleted(Course));
            Entry->SetNumberField(TEXT("bestSeconds"), Pawn->Progress->GetBestSeconds(Course));
            Results.Add(MakeShared<FJsonValueObject>(Entry));
        }
        Report->SetArrayField(TEXT("courseResults"), Results);
    }
    TSharedRef<FJsonObject> Lanyard=MakeShared<FJsonObject>();
    Lanyard->SetNumberField(TEXT("attachedPoseSamples"),LanyardSamples.Attached);
    Lanyard->SetNumberField(TEXT("detachedPoseSamples"),LanyardSamples.Detached);
    Lanyard->SetNumberField(TEXT("heldPoseSamples"),LanyardSamples.Held);
    Lanyard->SetNumberField(TEXT("arrestedPoseSamples"),LanyardSamples.Loaded);
    Lanyard->SetNumberField(TEXT("maxRenderedEndpointGapCm"),LanyardSamples.MaxEndpointError);
    Lanyard->SetNumberField(TEXT("maxCableSeatErrorCm"),LanyardSamples.MaxCableError);
    Lanyard->SetNumberField(TEXT("maxHeldLanyardSlackCm"),LanyardSamples.MaxHeldSlack);
    Lanyard->SetNumberField(TEXT("maxRopeArcVsTargetErrorCm"),LanyardSamples.MaxRopeLengthError);
    Lanyard->SetNumberField(TEXT("maxRopeOvershootCm"),LanyardSamples.MaxRopeOverstretch);
    Lanyard->SetNumberField(TEXT("maxArrestedChordCm"),LanyardSamples.MaxLoadedChord);
    if (Scenario == TEXT("clip-weight"))
        Lanyard->SetNumberField(TEXT("maxSeatedRopeOverlapWithOwnClipCm"), LanyardSamples.MaxSeatedRopeClipDepth);
    if (LanyardSamples.Loaded>0)
        Lanyard->SetNumberField(TEXT("maxArrestedRopeOverlapWithOwnClipCm"), LanyardSamples.MaxArrestedRopeClipDepth);
    if (LanyardSamples.Attached>0)
        Lanyard->SetNumberField(TEXT("minClipAnchorGapCm"),LanyardSamples.MinAnchorGap);
    Lanyard->SetNumberField(TEXT("releasePoseSamples"),LanyardSamples.Releases);
    if (LanyardSamples.Releases>0)
        Lanyard->SetNumberField(TEXT("maxFirstHeldEyeStepCm"),LanyardSamples.MaxReleaseStep);
    if (LanyardSamples.Attached>0 && LanyardSamples.MinSameCableSpacing<TNumericLimits<double>::Max())
        Lanyard->SetNumberField(TEXT("minSameSpanClipSpacingCm"),LanyardSamples.MinSameCableSpacing);
    if (LanyardSamples.MinTraverseDistance<TNumericLimits<double>::Max())
        Lanyard->SetNumberField(TEXT("traverseCableTravelCm"),LanyardSamples.MaxTraverseDistance-LanyardSamples.MinTraverseDistance);
    if (LanyardSamples.Loaded>0)
        Lanyard->SetNumberField(TEXT("minArrestedSlackCm"),LanyardSamples.MinLoadedSlack);
    Lanyard->SetBoolField(TEXT("allSamplesFinite"),LanyardSamples.bFinite);
    Report->SetObjectField(TEXT("lanyardChecks"),Lanyard);
    if (TransitionCheck) Report->SetObjectField(TEXT("transitionCheck"),TransitionCheck);
    if (bInputBindingCheckDone)
    {
        Report->SetArrayField(TEXT("inputBindingChecks"),InputBindingChecks);
        Report->SetStringField(TEXT("inputBindingMethod"),TEXT("Opt-in transient UPlayerInput dispatches raw key/axis events through the Pawn's actual configured legacy input bindings and deadzone processing, followed by controlled Pawn ticks at 30/120 Hz. Uses actual camera rotations; mouse smoothing remains configured off. Real controller input state and save suppression remain isolated. This is a software integration replay, not physical-controller feel or hardware-latency evidence."));
    }
    if (Scenario == TEXT("movement"))
    {
        Report->SetStringField(TEXT("movementMethod"), TEXT("Rendered L_middle1/R_middle1 positions checked against real staple bars and planned landings. Ordinary steps may leave a split stance, and reversal may reuse an existing grip. Measured reaches require planted support and intermediate poses; contact tolerance 1 cm."));
        Report->SetArrayField(TEXT("movementChecks"), MovementChecks);
        Report->SetBoolField(TEXT("movementLeadVisualCaptured"), bMovementLeadCaptured);
        Report->SetBoolField(TEXT("movementFollowerVisualCaptured"), bMovementFollowerCaptured);
        Report->SetBoolField(TEXT("neutralDownLeadVisualCaptured"), bNeutralDownCaptured[0]);
        Report->SetBoolField(TEXT("neutralDownFollowerVisualCaptured"), bNeutralDownCaptured[1]);
        Report->SetBoolField(TEXT("neutralUpLeadVisualCaptured"), bNeutralUpCaptured[0]);
        Report->SetBoolField(TEXT("neutralUpFollowerVisualCaptured"), bNeutralUpCaptured[1]);
        Report->SetStringField(TEXT("movementVisualCameraPolicy"), TEXT("Neutral ascent/descent use ordinary gameplay framing after restart, without test camera overrides. The later gear-inspection descent follows the Pawn's normal transition back to gameplay framing when a move is accepted."));
    }
    else if (!MovementChecks.IsEmpty()) Report->SetArrayField(TEXT("movementChecks"),MovementChecks);
    if (bWholeCampaign || Scenario == TEXT("transfer") || Scenario == TEXT("pandillo") || Scenario == TEXT("sorrosal") || Scenario == TEXT("sorrosal-section")
        || Scenario.StartsWith(TEXT("valdeon")) || Scenario.StartsWith(TEXT("socueva")) || Scenario.StartsWith(TEXT("penarruscos")))
    {
        Report->SetArrayField(TEXT("physicalTransferChecks"),PhysicalTransferChecks);
        Report->SetNumberField(TEXT("queuedBurstCommitCount"),BurstCommits);
        Report->SetStringField(TEXT("transferGeometryMethod"),TEXT("The replay projects the rendered wire centreline into the plane of the actual generated gate rings. It interpolates two open poses bracketing each crossing and measures centreline-to-metal triangle distance minus the wire's enclosing radius. It separately verifies committed attachment against cable position and rendered gate closure. Clearance covers the sampled crossing, not continuous motion."));
        if (Scenario == TEXT("transfer"))
            Report->SetStringField(TEXT("transferVisualFraming"),TEXT("The public gear-inspection action aims the ordinary player camera. The replay projects the open aperture, checks the line of sight against the posed clothing and harness triangles, and captures that player view."));
    }
    TSharedRef<FJsonObject> Performance = IntervalStatistics(FrameIntervalsMs);
    Performance->SetStringField(TEXT("method"), TEXT("Raw wall-clock intervals between actor ticks while the climbing screen is active, after 3 seconds of gameplay warm-up and before scenario completion. These are not GPU render timings."));
    Performance->SetStringField(TEXT("limitation"), TEXT("Scripted screenshot capture, asset streaming, shader compilation, frame caps and other system activity can stall these intervals. No outliers or screenshot stalls are removed; this is playback evidence, not an isolated benchmark."));
    Performance->SetNumberField(TEXT("warmupSeconds"), 3.0);
    Report->SetObjectField(TEXT("performance"), Performance);
    if (bCanopyBenchmarkRequested)
    {
        TSharedRef<FJsonObject> Canopy = IntervalStatistics(CanopyFrameIntervalsMs);
        Canopy->SetBoolField(TEXT("completed"),CanopyBenchmarkStage == 4);
        Canopy->SetNumberField(TEXT("warmupAfterScreenshotSeconds"),CanopyWarmupSeconds);
        Canopy->SetNumberField(TEXT("requestedSamplingSeconds"),CanopySamplingSeconds);
        Canopy->SetStringField(TEXT("view"), bRidgeBenchmarkRequested ? TEXT("ridge") : TEXT("meadow"));
        Canopy->SetStringField(TEXT("method"), TEXT("Raw wall-clock actor-tick intervals in the fixed midpoint review camera. Sampling starts after the screenshot is written and a two-second warm-up. No scripted inputs, screenshots or scene changes during the eight-second sample."));
        Canopy->SetStringField(TEXT("limitation"), TEXT("Normal simulation, foliage animation, streaming, exposure, frame caps and system activity continue. No outliers removed. Compare the same camera, resolution and settings with only the intended scenery changed."));
        Canopy->SetNumberField(TEXT("cameraXcm"),CanopyCameraLocation.X);
        Canopy->SetNumberField(TEXT("cameraYcm"),CanopyCameraLocation.Y);
        Canopy->SetNumberField(TEXT("cameraZcm"),CanopyCameraLocation.Z);
        Canopy->SetNumberField(TEXT("yawDegrees"),CanopyCameraRotation.Yaw);
        Canopy->SetNumberField(TEXT("pitchDegrees"),CanopyCameraRotation.Pitch);
        Canopy->SetNumberField(TEXT("fieldOfViewDegrees"),CanopyCameraFov);
        Report->SetObjectField(TEXT("canopyBenchmark"),Canopy);
    }
    TArray<TSharedPtr<FJsonValue>> Frames;
    for (const FString& File : Screenshots)
    {
        TSharedPtr<FJsonObject> Frame = MakeShared<FJsonObject>();
        Frame->SetStringField(TEXT("path"), File);
        Frame->SetNumberField(TEXT("bytes"), static_cast<double>(IFileManager::Get().FileSize(*File)));
        Frame->SetBoolField(TEXT("written"), IFileManager::Get().FileSize(*File) > 0);
        Frames.Add(MakeShared<FJsonValueObject>(Frame));
    }
    Report->SetArrayField(TEXT("screenshots"), Frames);
    FString JSON;
    const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&JSON);
    FJsonSerializer::Serialize(Report, Writer);
    const FString Path = FPaths::Combine(OutputDirectory, TEXT("result.json"));
    if (!FFileHelper::SaveStringToFile(JSON, *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM)) UE_LOG(LogTemp, Error, TEXT("VF PLAYTEST could not write %s"), *Path);
    UE_LOG(LogTemp, Display, TEXT("VF PLAYTEST %s: %s"), bPassed ? TEXT("PASSED") : TEXT("FAILED"), *ResultMessage);
    SetActorTickEnabled(false);
    FPlatformMisc::RequestExit(false);
}
