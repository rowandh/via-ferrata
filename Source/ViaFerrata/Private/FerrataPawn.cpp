#include "FerrataPawn.h"
#include "FerrataClimberArms.h"
#include "FerrataEnvironment.h"
#include "FerrataScannedCliff.h"
#include "FerrataSave.h"
#include "FerrataPlaytest.h"
#include "Camera/CameraComponent.h"
#include "Components/AudioComponent.h"
#include "Components/InputComponent.h"
#include "ProceduralMeshComponent.h"
#include "Materials/MaterialInterface.h"
#include "Sound/SoundWaveProcedural.h"
#include "Kismet/GameplayStatics.h"
#include "GameFramework/PlayerController.h"
#include "Engine/World.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

namespace
{
FVector Point(const vf::Vec3& P) { return FVector(P.x, P.y, P.z); }
const FVector ClimbingEyeOffset(-70, 0, 24);
const FVector EyeToFeet(0, 0, 150+ClimbingEyeOffset.Z);
constexpr double HarnessForward = 40;
constexpr double HarnessBelowHold = 50;
constexpr double HarnessSide = 9;
constexpr float BaseViewFov=78;
vf::AttemptCondition ConditionForAttempt()
{
    using Condition = vf::AttemptCondition;
    FString Scenario;
    if (FParse::Value(FCommandLine::Get(), TEXT("VFAutoPlay="), Scenario))
    {
        if (Scenario.Equals(TEXT("wind"), ESearchCase::IgnoreCase)) return Condition::Wind;
        if (Scenario.Equals(TEXT("rockfall"), ESearchCase::IgnoreCase)) return Condition::Rockfall;
        if (Scenario.Equals(TEXT("insects"), ESearchCase::IgnoreCase)) return Condition::Insects;
        if (Scenario.Equals(TEXT("wet"), ESearchCase::IgnoreCase)) return Condition::Wet;
        return Condition::Calm;
    }
    return vf::ClimbSimulation::SelectCondition(static_cast<std::uint32_t>(FMath::Rand()));
}

// Swept geometry keeps every carabiner and lanyard a real lit object in the scene.
void Tube(UProceduralMeshComponent* Mesh, const TArray<FVector>& Points, float Radius, int32 Section = 0)
{
    if (Points.Num() < 2) return;
    constexpr int32 Sides = 10;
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
    FVector U=FVector::ZeroVector;
    for (int32 I = 0; I < Points.Num(); ++I)
    {
        const FVector Tangent=(Points[FMath::Min(I+1,Points.Num()-1)]-Points[FMath::Max(0,I-1)]).GetSafeNormal(UE_SMALL_NUMBER,FVector::UpVector);
        U=(U-FVector::DotProduct(U,Tangent)*Tangent).GetSafeNormal();
        if (U.IsNearlyZero()) U=FVector::CrossProduct(Tangent,FMath::Abs(Tangent.Z)>0.9?FVector::RightVector:FVector::UpVector).GetSafeNormal();
        const FVector V = FVector::CrossProduct(Tangent, U).GetSafeNormal();
        if (I > 0) Length += FVector::Distance(Points[I], Points[I-1]);
        for (int32 J = 0; J < Sides; ++J)
        {
            const float Angle = UE_TWO_PI * J / Sides;
            const FVector N = U * FMath::Cos(Angle) + V * FMath::Sin(Angle);
            Vertices.Add(Points[I] + N * Radius);
            Normals.Add(N);
            UV.Add(FVector2D(static_cast<float>(J)/Sides, Length/12));
            Tangents.Add(FProcMeshTangent(Tangent,false));
            if (!bUpdate && I + 1 < Points.Num())
            {
                const int32 A=I*Sides+J, B=I*Sides+(J+1)%Sides;
                Indices.Append({A,A+Sides,B,B,A+Sides,B+Sides});
            }
        }
    }
    if (bUpdate) Mesh->UpdateMeshSection_LinearColor(Section,Vertices,Normals,UV,{},Tangents);
    else Mesh->CreateMeshSection_LinearColor(Section,Vertices,Indices,Normals,UV,{},Tangents,false);
}

void MakeCarabiner(UProceduralMeshComponent* Mesh)
{
    TArray<FVector> Path;
    for (int32 I=0; I<=38; ++I)
    {
        const float Angle = FMath::DegreesToRadians(52.0f + 276.0f * I/38);
        Path.Add(FVector(0, FMath::Cos(Angle)*3.1f, FMath::Sin(Angle)*6.0f));
    }
    Tube(Mesh, Path, 0.55f);
    Tube(Mesh, {Path.Last(),Path[0]}, 0.42f,1);
    Tube(Mesh, {FMath::Lerp(Path.Last(),Path[0],0.35f),FMath::Lerp(Path.Last(),Path[0],0.70f)},0.75f,2);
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
    Camera->SetRelativeLocation(ClimbingEyeOffset);
    ClimberArms = CreateDefaultSubobject<UFerrataClimberArms>(TEXT("ClimberArms"));
    ClimberArms->SetupAttachment(RootComponent);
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
    Environment = GetWorld()->SpawnActor<AFerrataEnvironment>(EnvironmentClass);
    if (Environment)
    {
        TArray<FVector> Positions;
        TArray<int32> Kinds, Anchors;
        for (const auto& Hold : Climb.Route())
        {
            Positions.Add(Point(Hold.position));
            Kinds.Add(static_cast<int32>(Hold.kind));
        }
        for (const int32 Index : Climb.Anchors()) Anchors.Add(Index);
        Environment->BuildPlacedRoute(Positions, Kinds, Anchors, FittedHardware.Staples.IsEmpty() ? nullptr : &FittedHardware);
    }
    if (!bPlaytest)
    {
        const bool bCurrentSaveExists=UGameplayStatics::DoesSaveGameExist(TEXT("ViaFerrataProgressV2"),0);
        const TCHAR* Slot=bCurrentSaveExists?TEXT("ViaFerrataProgressV2"):TEXT("ViaFerrataProgress");
        if (auto* Save=Cast<UFerrataSave>(UGameplayStatics::LoadGameFromSlot(Slot,0)); Save && Save->Version == 1)
        {
            bCamalenoCompleted = Save->bCamalenoCompleted;
            // The shorter rungs require more moves, so legacy ascent times are incomparable.
            BestSeconds = bCurrentSaveExists && FMath::IsFinite(Save->BestSeconds) && Save->BestSeconds > 0 ? Save->BestSeconds : 0;
        }
    }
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
    TickSound();
    WindAudio->Play();
    if(bPlaytest) GetWorld()->SpawnActor<AFerrataPlaytest>();
}

void AFerrataPawn::SetupPlayerInputComponent(UInputComponent* Input)
{
    Super::SetupPlayerInputComponent(Input);
    Input->BindAction(TEXT("ClimbUp"),IE_Pressed,this,&AFerrataPawn::MoveUp);
    Input->BindAction(TEXT("ClimbDown"),IE_Pressed,this,&AFerrataPawn::MoveDown);
    Input->BindAction(TEXT("ClimbLeft"),IE_Pressed,this,&AFerrataPawn::MoveLeft);
    Input->BindAction(TEXT("ClimbRight"),IE_Pressed,this,&AFerrataPawn::MoveRight);
    Input->BindAction(TEXT("ClipLeft"),IE_Pressed,this,&AFerrataPawn::ToggleLeftClip);
    Input->BindAction(TEXT("ClipRight"),IE_Pressed,this,&AFerrataPawn::ToggleRightClip);
    Input->BindAction(TEXT("Brace"),IE_Pressed,this,&AFerrataPawn::Brace);
    Input->BindAction(TEXT("Recover"),IE_Pressed,this,&AFerrataPawn::Recover);
    Input->BindAction(TEXT("Release"),IE_Pressed,this,&AFerrataPawn::ReleaseHold);
    Input->BindAction(TEXT("Restart"),IE_Pressed,this,&AFerrataPawn::Confirm);
    Input->BindAction(TEXT("Menu"),IE_Pressed,this,&AFerrataPawn::Back);
    Input->BindAction(TEXT("InspectGear"),IE_Pressed,this,&AFerrataPawn::InspectGear);
    Input->BindAction(TEXT("ViewVista"),IE_Pressed,this,&AFerrataPawn::ViewVista);
    Input->BindAxis(TEXT("LookYaw"),this,&AFerrataPawn::LookHorizontal);
    Input->BindAxis(TEXT("LookPitch"),this,&AFerrataPawn::LookVertical);
    Input->BindAxis(TEXT("LookYawRate"),this,&AFerrataPawn::LookStickHorizontal);
    Input->BindAxis(TEXT("LookPitchRate"),this,&AFerrataPawn::LookStickVertical);
}

void AFerrataPawn::MoveUp() { if(Screen==EFerrataScreen::Courses) SelectedCourse=(SelectedCourse+5)%6; else Move(1,0); }
void AFerrataPawn::MoveDown() { if(Screen==EFerrataScreen::Courses) SelectedCourse=(SelectedCourse+1)%6; else Move(-1,0); }
void AFerrataPawn::MoveLeft() { Move(0,-1); }
void AFerrataPawn::MoveRight() { Move(0,1); }
void AFerrataPawn::Move(int Vertical,int Lateral)
{
    const int32 PreviousRow = Climb.State().row;
    if(Screen==EFerrataScreen::Climbing && Climb.Step(Vertical,Lateral))
    {
        StepAnimation=1;
        if(bInspectGear)
        {
            bInspectGear=false;
            bFollowRouteView=true;
        }
        const auto& State=Climb.State();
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
void AFerrataPawn::Clip(int Index)
{
    if(Screen!=EFerrataScreen::Climbing) return;
    if(Climb.ToggleClip(Index))
    {
        ClipHandStarts[Index]=HandPoseTargets[Index];
        ClipStartPoses[Index]=Gear[Index]->GetComponentTransform();
        ClipStartGateAngles[Index]=ClipGateAngles[Index];
        ClipStartGripBlend[Index]=ClipGripBlend[Index];
        bFreeHookReleased[Index]=Climb.State().clips[Index]>=0;
        ClipAnimation[Index]=1;
        bool bAttached = Climb.State().clips[Index]>=0;
        PlayClick(bAttached);
        OnClipChanged(Index,bAttached);
    }
}
void AFerrataPawn::Brace() { if(Screen==EFerrataScreen::Climbing) Climb.Brace(); }
void AFerrataPawn::Recover()
{
    if(Screen==EFerrataScreen::Climbing && Climb.Recover() && bFollowRouteView) FocusRoute();
}
void AFerrataPawn::ReleaseHold() { if(Screen==EFerrataScreen::Climbing) Climb.ForceFall(); }
void AFerrataPawn::Confirm()
{
    if(Screen==EFerrataScreen::Region) Screen=EFerrataScreen::Courses;
    else if(Screen==EFerrataScreen::Courses)
    {
        if(SelectedCourse==0) StartClimb();
        else MenuMessage=TEXT("LOCKED — this first playable build contains Camaleño.");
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
void AFerrataPawn::StartClimb()
{
    Climb.Restart(ConditionForAttempt());
    Screen=EFerrataScreen::Climbing;
    ClimbSeconds=0;
    PendingStickLook=FVector2D::ZeroVector;
    bBlendLookPreset=false;
    bRecordedCompletion=false;
    bRockfallVisualTriggered=false;
    bInspectGear=false; bViewVista=false;
    PreviousPhase=vf::ClimbPhase::Climbing;
    TraverseLean=0;
    CameraPosition=HoldStance(*Climb.GetHold(0))+ClimbingEyeOffset;
    FocusRoute(false);
    ResetHandReach(*Climb.GetHold(0));
    HandAnimationPhase=vf::ClimbPhase::Climbing;
    ClipAnimation[0]=ClipAnimation[1]=0;
    for (int32 I=0; I<2; ++I) { Lanyards[I].Reset(); bFreeHookReleased[I]=true; }
    GearUpdate=0;
    StepAnimation=FaceTuck=0;
    MenuMessage.Empty();
}
void AFerrataPawn::LookHorizontal(float Value)
{
    if((!bPlaytest || bReplayLookInput) && Screen==EFerrataScreen::Climbing && !FMath::IsNearlyZero(Value))
    {
        if(bBlendLookPreset) { LookYaw=Camera->GetComponentRotation().Yaw; LookPitch=FMath::Clamp(Camera->GetComponentRotation().Pitch+12.f*FaceTuck,-80.f,80.f); }
        bBlendLookPreset=false; bInspectGear=false; bViewVista=false;
        bFollowRouteView=false;
        LookYaw=FMath::Clamp(LookYaw+Value*LookSensitivity,-165.0f,165.0f);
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
        if (ScannedCliff && ScannedCliff->IsAvailable()) return RockGripContacts[Hold.row][Side];
        return Point(Hold.position)+FVector(38,Side==0?-11:11,0);
    }
    if (const auto* Staple = FittedHardware.Staples.Find(Hold.row))
    {
        const double CenterRange = Staple->GripWidthCm * 0.5 - 4.5;
        const double Offset = FMath::Clamp(StapleOffset, -CenterRange, CenterRange);
        return Staple->GripCenter + Staple->GripRotation().RotateVector(FVector(0, Offset, 0));
    }
    return Point(Hold.position)+FVector(0,StapleOffset,0);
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
        FVector Position = Staple ? Staple->GripCenter : Point(Hold.position);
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
        FVector Stance = Point(Hold.position);
        if (Hold.kind == vf::HoldKind::Rock) Stance.X -= 19;
        // Preserve room for the harness at the lower part of the climber,
        // including when the wall protrudes beneath a fitted handhold.
        const double HarnessForwardFromStance = ClimbingEyeOffset.X + HarnessForward;
        constexpr double HarnessClearance = 10;
        for (const double Lean : {-vf::ClimbSimulation::LeanOffset, 0., vf::ClimbSimulation::LeanOffset})
        {
            for (const double Side : {-HarnessSide, HarnessSide})
            {
                float RockX = 0;
                if (ScannedCliff->SampleRockX(Stance.Y + Lean + Side, Hold.position.z - HarnessBelowHold, RockX))
                    Stance.X = FMath::Min(Stance.X, RockX - HarnessForwardFromStance - HarnessClearance);
            }
        }
        FittedStances.Add(Stance);
    }
    UE_LOG(LogTemp, Display, TEXT("VIA FERRATA: %d surface-fitted staples and %d independently fitted cable anchors"),
           FittedHardware.Staples.Num(), FittedHardware.Anchors.Num());
}

FVector AFerrataPawn::HoldStance(const vf::Hold& Hold) const
{
    return FittedStances.IsValidIndex(Hold.row) ? FittedStances[Hold.row]
        : Point(Hold.position) + (Hold.kind == vf::HoldKind::Rock ? FVector(26, 0, 0) : FVector::ZeroVector);
}

float AFerrataPawn::GripYawForRow(int32 Row) const
{
    const auto* Staple = FittedHardware.Staples.Find(Row);
    return Staple ? static_cast<float>(Staple->YawDegrees) : 0.0f;
}

float AFerrataPawn::GetTraverseLean() const
{
    const auto& State=Climb.State();
    return State.phase==vf::ClimbPhase::Climbing && Climb.GetHold(State.row)->kind==vf::HoldKind::Rock
        && Climb.NextDirection(1).lateral!=0?26.f:0.f;
}

FRotator AFerrataPawn::RouteView(float* RequiredFov) const
{
    const auto& State=Climb.State();
    const vf::Hold& Hold=*Climb.GetHold(State.row);
    const FVector Eye=HoldStance(Hold)+ClimbingEyeOffset
        +FVector(GetTraverseLean(),State.lean*vf::ClimbSimulation::LeanOffset,0);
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
    if (bInspectGear) { bFollowRouteView=false; SetLookPreset(6,-22); }
    else FocusRoute();
}
void AFerrataPawn::ViewVista()
{
    if(Screen!=EFerrataScreen::Climbing) return;
    bViewVista=!bViewVista; bInspectGear=false;
    if (bViewVista) { bFollowRouteView=false; SetLookPreset(-110,13); }
    else FocusRoute();
}
void AFerrataPawn::LookVertical(float Value)
{
    if((!bPlaytest || bReplayLookInput) && Screen==EFerrataScreen::Climbing && !FMath::IsNearlyZero(Value))
    {
        if(bBlendLookPreset) { LookYaw=Camera->GetComponentRotation().Yaw; LookPitch=FMath::Clamp(Camera->GetComponentRotation().Pitch+12.f*FaceTuck,-80.f,80.f); }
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
        Climb.Tick(Dt);
        ClimbSeconds=static_cast<float>(Climb.State().elapsed);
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
                LookYaw=-110; LookPitch=13;
                bRecordedCompletion=true;
                bCamalenoCompleted=true;
                BestSeconds=BestSeconds>0?FMath::Min(BestSeconds,ClimbSeconds):ClimbSeconds;
                auto* Save=Cast<UFerrataSave>(UGameplayStatics::CreateSaveGameObject(UFerrataSave::StaticClass()));
                Save->bCamalenoCompleted=true; Save->BestSeconds=BestSeconds;
                if(!bPlaytest && !UGameplayStatics::SaveGameToSlot(Save,TEXT("ViaFerrataProgressV2"),0)) MenuMessage=TEXT("Summit reached. Progress could not be saved.");
            }
        }
    }
    const auto& S=Climb.State();
    const auto* Hold=Climb.GetHold(S.row);
    const FVector Position=Hold?Point(Hold->position):FVector::ZeroVector;
    bool bMenu=Screen==EFerrataScreen::Region || Screen==EFerrataScreen::Courses;
    const bool bPaused=Screen==EFerrataScreen::Paused;
    if(!bPaused)
    {
        FVector Target=HoldStance(*Hold)+ClimbingEyeOffset
            +FVector(0,S.lean*vf::ClimbSimulation::LeanOffset,-S.fallDistance);
        if(S.phase==vf::ClimbPhase::Falling || S.phase==vf::ClimbPhase::Arrested) Target.X-=38;
        if(bMenu) Target=FVector(-250,-380,650);
        if (S.phase == vf::ClimbPhase::Falling)
        {
            FHitResult Impact;
            FCollisionQueryParams Query(SCENE_QUERY_STAT(FerrataFallImpact), true, this);
            if (GetWorld()->LineTraceSingleByChannel(Impact, CameraPosition-EyeToFeet,
                Target-EyeToFeet, ECC_Visibility, Query))
            {
                Climb.ReportGroundImpact(FMath::Max(0.0, Position.Z - 150.0 - Impact.ImpactPoint.Z));
                Target.Z = Impact.ImpactPoint.Z+EyeToFeet.Z;
                CameraPosition = Target;
            }
        }
        CameraPosition=FMath::VInterpTo(CameraPosition,Target,Dt,S.phase==vf::ClimbPhase::Falling?18:6);
        float Sway=bCameraSway?FMath::Sin(S.elapsed*1.7)*0.15f+FMath::Sin(S.elapsed*14)*StepAnimation*0.5f:0;
        float Roll=bCameraSway && S.phase==vf::ClimbPhase::Arrested?FMath::Sin(S.elapsed*2)*2:0;
        FaceTuck=FMath::FInterpTo(FaceTuck,!bMenu && S.hazard==vf::HazardKind::Insects && S.braced?1.f:0.f,Dt,8.f);
        // A climber leans chest and head toward bare rock while the harness stays at the feet's stance.
        TraverseLean=FMath::FInterpTo(TraverseLean,bMenu?0.f:GetTraverseLean(),Dt,9.f);
        Camera->SetWorldLocation(CameraPosition+FVector(TraverseLean,0,0));
        const float TargetFov=!bMenu && bFollowRouteView && S.phase==vf::ClimbPhase::Climbing?RouteFov:BaseViewFov;
        Camera->SetFieldOfView(FMath::FInterpTo(Camera->FieldOfView,TargetFov,Dt,9.f));
        const FRotator DesiredView=bMenu?FRotator(-7,155,0):FRotator(FMath::Clamp(LookPitch+Sway-12.f*FaceTuck,-80.f,80.f),LookYaw,Roll);
        const FRotator View=bBlendLookPreset && !bMenu?FMath::RInterpTo(Camera->GetComponentRotation(),DesiredView,Dt,12):DesiredView;
        Camera->SetWorldRotation(View);
        if(bBlendLookPreset && View.Equals(DesiredView,0.15f)) bBlendLookPreset=false;
        StepAnimation=FMath::Max(0.0f,StepAnimation-Dt*3);
        for (int32 I=0; I<2; ++I)
        {
            const int32 ReachingHand=HandReachPhase==1?HandReachLead:HandReachPhase==2?1-HandReachLead:INDEX_NONE;
            if (ClipAnimation[I]<1 || ReachingHand!=1-I)
                ClipAnimation[I]=FMath::Max(0.0f,ClipAnimation[I]-Dt/0.60f);
        }
        if(!bMenu) UpdateGear(Dt);
    }
    for(const auto& M:Gear) M->SetVisibility(!bMenu);
    for(const auto& M:Tethers) M->SetVisibility(!bMenu);
    ClimberArms->SetVisibility(!bMenu && S.phase!=vf::ClimbPhase::Dead);
    if(Environment)
    {
        Environment->SetActorTickEnabled(!bPaused);
        Environment->SetInsects(!bMenu && S.hazard==vf::HazardKind::Insects,
            Camera->GetComponentLocation(), Camera->GetComponentRotation());
        const bool bWet=!bMenu && S.condition==vf::AttemptCondition::Wet;
        const bool bGust=!bMenu && S.hazard==vf::HazardKind::Wind;
        Environment->SetWeather(bWet?0.68f:0.02f,bGust?0.85f:bWet?0.35f:0.18f);
        if(!bRockfallVisualTriggered && S.hazard==vf::HazardKind::Rockfall && S.hazardSeconds<=1.1)
        {
            bRockfallVisualTriggered=true;
            FVector Origin=Point(Climb.GetHold(S.rockfallOriginRow)->position);
            Origin.Y=S.rockfallCenterY;
            Environment->TriggerRockfall(Origin);
        }
    }
    TickSound();
}

void AFerrataPawn::CreateGear()
{
    auto* Steel=LoadObject<UMaterialInterface>(nullptr,TEXT("/Game/Materials/M_Steel.M_Steel"));
    RopeMaterial=LoadObject<UMaterialInterface>(nullptr,TEXT("/Game/Materials/M_Rope.M_Rope"));
    ClimberArms->InitializeArms();
    for(int32 I=0;I<2;++I)
    {
        MakeCarabiner(Gear[I]);
        for(int32 S=0;S<3;++S) if(Steel) Gear[I]->SetMaterial(S,Steel);
        auto* BodyMaterial=LoadObject<UMaterialInterface>(nullptr,I==0?TEXT("/Game/Materials/M_CarabinerLeft.M_CarabinerLeft"):TEXT("/Game/Materials/M_CarabinerRight.M_CarabinerRight"));
        if(BodyMaterial) Gear[I]->SetMaterial(0,BodyMaterial);
        if(RopeMaterial) Tethers[I]->SetMaterial(0,RopeMaterial);
    }
}

int32 AFerrataPawn::GetHandSupportRow(int32 Index) const
{
    const int32 Hand = FMath::Clamp(Index, 0, 1);
    const auto Phase = Climb.State().phase;
    if ((Phase != vf::ClimbPhase::Climbing && Phase != vf::ClimbPhase::Complete) ||
        ClipAnimation[Hand] > 0 || ClipVisualPhase[Hand] != 0)
        return INDEX_NONE;
    return HandSupportRows[Hand];
}

void AFerrataPawn::ResetHandReach(const vf::Hold& Hold)
{
    for (int32 Hand = 0; Hand < 2; ++Hand)
    {
        const FVector Contact = GripContactForHold(Hold, Hand, Hand == 0 ? -11.0 : 11.0);
        HandContacts[Hand] = HandPoseTargets[Hand] = ClipHandStarts[Hand] = Contact;
        HandReaches[Hand] = FHandReach{};
        HandReaches[Hand].Start = HandReaches[Hand].Goal = Contact;
        HandSupportRows[Hand] = HandReaches[Hand].Row = Hold.row;
        HandRelease[Hand] = 0;
        HandRockBlend[Hand] = Hold.kind == vf::HoldKind::Rock ? 1.0f : 0.0f;
        HandGripYaw[Hand] = GripYawForRow(Hold.row);
        ClipAnimation[Hand] = ClipGripBlend[Hand] = ClipGateAngles[Hand] = 0;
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
    Reach.Arc = FVector(-Clearance, Side * (Hand == 0 ? 1.2 : 2.7), Travel.Z >= 0 ? 3.0 : 6.0);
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

    const FVector Destination = Point(Hold.position);
    const vf::Hold* Previous = Climb.GetHold(HandBodyRow);
    const double LateralTravel = Previous ? Destination.Y - Previous->position.y : 0.0;
    const bool bCrossedGap = FMath::Abs(Hold.row - HandBodyRow) > 1;
    int32 Airborne = INDEX_NONE;
    if (HandReachPhase != 0)
        Airborne = HandReachPhase == 1 ? HandReachLead : 1 - HandReachLead;
    const auto SupportSpan = [&](int32 Hand)
    {
        const FVector Offset = HandContacts[Hand] - Destination;
        return FVector(Offset.X * 0.5, Offset.Y, Offset.Z).Size();
    };
    const auto IsClipping = [this](int32 Hand) { return ClipAnimation[Hand] > 0 || ClipVisualPhase[Hand] != 0; };
    int32 AlreadyThere = INDEX_NONE;
    for (int32 Hand = 0; Hand < 2; ++Hand)
        if (HandSupportRows[Hand] == Hold.row) AlreadyThere = Hand;
    HandBodyRow = Hold.row;
    HandReachElapsed = 0;
    for (int32 Hand = 0; Hand < 2; ++Hand)
    {
        auto& Reach = HandReaches[Hand];
        Reach = FHandReach{};
        Reach.Start = Reach.Goal = HandContacts[Hand];
        Reach.Row = HandSupportRows[Hand];
    }

    // On a reversal the feet can move while both hands keep usable contacts.
    if (Airborne == INDEX_NONE && AlreadyThere != INDEX_NONE && SupportSpan(1 - AlreadyThere) <= 76)
        return;

    const auto Cost = [&](int32 Hand)
    {
        const int32 Support = 1 - Hand;
        const double Side = Hand == 0 ? -1.0 : 1.0;
        const double Travel = FVector::Distance(HandContacts[Hand], GripContactForHold(Hold, Hand, 11.0 * Side));
        const double Span = SupportSpan(Support);
        const auto* SupportHold = Climb.GetHold(HandSupportRows[Support]);
        // An easy lateral reach can reuse the same lead while a stretched stance favors moving the lower hand.
        return Travel * 0.45 + Span * 0.63 + FMath::Max(Span - 68, 0.0) * 2.4
            - Side * LateralTravel * 0.75 + (IsClipping(Hand) ? 110.0 : 0.0)
            + (!SupportHold || SupportHold->kind == vf::HoldKind::Loose ? 65.0 : 0.0);
    };
    // Retarget the hand already in flight to preserve the other grip and start from the displayed pose.
    if (Airborne != INDEX_NONE) HandReachLead = Airborne;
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
            HandGripYaw[Hand] = FMath::Lerp(Reach.StartGripYaw, Reach.GoalGripYaw, static_cast<float>(Blend));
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
            if (ClipAnimation[Other] <= 0 && ClipVisualPhase[Other] == 0)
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
    return CameraPosition + FVector(HarnessForward, Side == 0 ? -HarnessSide : HarnessSide, -HarnessBelowHold - ClimbingEyeOffset.Z);
}

void AFerrataPawn::UpdateGear(float Dt)
{
    GearUpdate+=Dt;
    if(GearUpdate<1.0f/60) return;
    const float PoseDt=GearUpdate;
    GearUpdate=0;
    const auto& S=Climb.State();
    const auto* Hold=Climb.GetHold(S.row);
    if(!bHandsInitialized || (S.phase!=HandAnimationPhase && S.phase!=vf::ClimbPhase::Complete))
    {
        for (int32 I=0; I<2; ++I)
        {
            if (S.clips[I]>=0 || bFreeHookReleased[I]) continue;
            Lanyards[I].ReleaseHook(GetClipWorldPose(I),GetHarnessPin(I));
            bFreeHookReleased[I]=true;
        }
        ResetHandReach(*Hold);
    }
    HandAnimationPhase=S.phase;
    AdvanceHandReach(PoseDt);
    ++GearPoseVersion;
    const bool bHanging=S.phase==vf::ClimbPhase::Falling || S.phase==vf::ClimbPhase::Arrested;
    const FVector HarnessCenter=(GetHarnessPin(0)+GetHarnessPin(1))*0.5;
    FVector Targets[2];
    FFerrataThumbGate ThumbGates[2];
    for(int32 I=0;I<2;++I)
    {
        const FVector Pin=GetHarnessPin(I);
        const FFerrataCableSpan* Span=Environment?Environment->GetCableSpan(S.clips[I]):nullptr;
        const FTransform PhysicsPose=Lanyards[I].StepHook(PoseDt,Pin,HarnessCenter,I,Span,bHanging);
        FVector End=PhysicsPose.GetLocation();
        FQuat ClipRotation=PhysicsPose.GetRotation();
        FVector HandTarget=HandContacts[I];
        ClipGateAngles[I]=ClipGripBlend[I]=0;
        ClipVisualPhase[I]=0;
        if(ClipAnimation[I]>0)
        {
            // The hand controls the hook until the gate is clear, then gravity takes over.
            const float Progress=1-ClipAnimation[I];
            const auto Smooth=[](float T) { T=FMath::Clamp(T,0.0f,1.0f); return T*T*(3-2*T); };
            const FVector Start=ClipStartPoses[I].GetLocation();
            const FVector ReleasePosition=Pin+FVector(19,I==0?-12:12,-10);
            const FQuat ReleaseRotation=FRotator(0,15+I*12,0).Quaternion();
            if(Progress<0.3f)
            {
                ClipVisualPhase[I]=1;
                End=Start;
                ClipRotation=ClipStartPoses[I].GetRotation();
                ClipGateAngles[I]=ClipStartGateAngles[I];
                const float Ease=Smooth(Progress/0.3f);
                ClipGripBlend[I]=FMath::Lerp(ClipStartGripBlend[I],1.0f,Ease);
                const FVector Spine=End+ClipRotation.RotateVector(FVector(0,-3.1,0));
                HandTarget=FMath::Lerp(ClipHandStarts[I],Spine,Ease);
            }
            else if(Progress<0.7f)
            {
                ClipVisualPhase[I]=2;
                const float Ease=Smooth((Progress-0.3f)/0.4f);
                if (!Span) { End=ReleasePosition; ClipRotation=ReleaseRotation; }
                const FVector Workspace=CameraPosition+FVector(50,I==0?-14:14,-20);
                End=FMath::Lerp(Start,End,Ease)+FMath::Sin(Ease*UE_PI)*(Workspace-(Start+End)*0.5f);
                ClipRotation=FQuat::Slerp(ClipStartPoses[I].GetRotation(),ClipRotation,Ease).GetNormalized();
                ClipGateAngles[I]=FMath::Lerp(ClipStartGateAngles[I],0.0f,Ease)+FMath::Sin(Ease*UE_PI)*(40-ClipStartGateAngles[I]);
                ClipGripBlend[I]=1;
                HandTarget=End+ClipRotation.RotateVector(FVector(0,-3.1,0));
            }
            else
            {
                ClipVisualPhase[I]=3;
                const float Ease=Smooth((Progress-0.7f)/0.3f);
                if (!Span && !bFreeHookReleased[I])
                {
                    End=ReleasePosition;
                    ClipRotation=ReleaseRotation;
                    Lanyards[I].ReleaseHook(FTransform(ClipRotation,End),Pin);
                    ClipReleaseContact[I]=End+ClipRotation.RotateVector(FVector(0,-3.1,0));
                    bFreeHookReleased[I]=true;
                }
                ClipGripBlend[I]=Span?1-Ease:1-Smooth((Progress-0.7f)/0.12f);
                const FVector Spine=Span?End+ClipRotation.RotateVector(FVector(0,-3.1,0)):ClipReleaseContact[I];
                HandTarget=FMath::Lerp(Spine,HandContacts[I],Ease);
            }
        }
        if (!Span && ClipAnimation[I]<=0 && !bFreeHookReleased[I])
        {
            // A long frame can skip the first released frame of the return animation.
            const FTransform Displayed=GetClipWorldPose(I);
            Lanyards[I].ReleaseHook(Displayed,Pin);
            End=Displayed.GetLocation();
            ClipRotation=Displayed.GetRotation();
            bFreeHookReleased[I]=true;
        }
        Gear[I]->SetWorldLocationAndRotation(End,ClipRotation);
        const float GateAngle=ClipGateAngles[I];
        const FVector GatePivot(0,FMath::Cos(FMath::DegreesToRadians(328.0f))*3.1f,FMath::Sin(FMath::DegreesToRadians(328.0f))*6.0f);
        const FVector GateTop(0,FMath::Cos(FMath::DegreesToRadians(52.0f))*3.1f,FMath::Sin(FMath::DegreesToRadians(52.0f))*6.0f);
        const FVector OpenGate=GatePivot+(GateTop-GatePivot).RotateAngleAxis(GateAngle,FVector::ForwardVector);
        Tube(Gear[I],{GatePivot,OpenGate},0.42f,1);
        Tube(Gear[I],{FMath::Lerp(GatePivot,OpenGate,0.35f),FMath::Lerp(GatePivot,OpenGate,0.70f)},0.75f,2);
        ThumbGates[I].Start=Gear[I]->GetComponentTransform().TransformPosition(FMath::Lerp(GatePivot,OpenGate,0.35f));
        ThumbGates[I].End=Gear[I]->GetComponentTransform().TransformPosition(FMath::Lerp(GatePivot,OpenGate,0.70f));
        TArray<FVector> Rope;
        Lanyards[I].StepRope(PoseDt,Pin,GetClipWorldPose(I),bHanging && Span!=nullptr,Rope);
        const FTransform TetherTransform=Tethers[I]->GetComponentTransform();
        for (FVector& RopePoint : Rope) RopePoint=TetherTransform.InverseTransformPosition(RopePoint);
        Tube(Tethers[I],Rope,0.65f);
        if(S.phase==vf::ClimbPhase::Falling || S.phase==vf::ClimbPhase::Arrested) HandTarget=CameraPosition+FVector(35,I==0?-24:24,-30);
        Targets[I] = HandTarget;
        HandPoseTargets[I]=HandTarget;
    }
    ClimberArms->UpdatePose(Camera->GetComponentLocation(), Targets[0], Targets[1],
        ClipGripBlend[0], ClipGripBlend[1],
        S.phase==vf::ClimbPhase::Falling || S.phase==vf::ClimbPhase::Arrested,
        Screen!=EFerrataScreen::Region && Screen!=EFerrataScreen::Courses && S.phase!=vf::ClimbPhase::Dead,
        HandRelease[0]*(1-ClipGripBlend[0]),HandRelease[1]*(1-ClipGripBlend[1]),
        Gear[0]->GetComponentQuat(),Gear[1]->GetComponentQuat(),ThumbGates[0],ThumbGates[1],
        HandRockBlend[0],HandRockBlend[1],HandGripYaw[0],HandGripYaw[1]);
}

void AFerrataPawn::TickSound()
{
    if(!WindWave || WindWave->GetAvailableAudioByteCount()>12000) return;
    TArray<int16> PCM;
    PCM.SetNumUninitialized(12000);
    float Level=Climb.State().hazard==vf::HazardKind::Wind?0.09f:0.025f;
    const float BuzzLevel=Screen==EFerrataScreen::Climbing && Climb.State().hazard==vf::HazardKind::Insects
        ? (Climb.State().braced?0.004f:0.009f) : 0.0f;
    const float RainLevel=Screen==EFerrataScreen::Climbing && Climb.State().condition==vf::AttemptCondition::Wet?0.022f:0.0f;
    if(Screen!=EFerrataScreen::Climbing) Level*=0.5f;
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
        Sample=static_cast<int16>(FMath::Clamp((Low*2+N*0.08f)*Level*Gust+Buzz+(N-Low)*RainLevel,-1.0f,1.0f)*32767);
    }
    WindWave->QueueAudio(reinterpret_cast<const uint8*>(PCM.GetData()),PCM.Num()*sizeof(int16));
}

void AFerrataPawn::PlayClick(bool bAttached)
{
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
    UGameplayStatics::SpawnSound2D(this,Wave,0.45f);
}
