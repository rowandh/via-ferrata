#include "FerrataPawn.h"
#include "FerrataEnvironment.h"
#include "FerrataPenarruscosRiverGeometry.h"
#include "FerrataProgress.h"
#include "FerrataSorrosalLayout.h"
#include "FerrataSorrosalWater.h"
#include "Camera/CameraComponent.h"
#include "Components/AudioComponent.h"
#include "Engine/World.h"
#include "ProceduralMeshComponent.h"
#include "Sound/SoundAttenuation.h"
#include "Sound/SoundWave.h"

namespace
{
constexpr const TCHAR* MountainSound = TEXT("/Game/Audio/Ambient/SW_MountainAir.SW_MountainAir");
constexpr const TCHAR* RiverSound = TEXT("/Game/Audio/Ambient/SW_River.SW_River");
constexpr const TCHAR* FallsSound = TEXT("/Game/Audio/Ambient/SW_Waterfall.SW_Waterfall");
constexpr float OpenCutoffHz = 18000.f;

FVector NearestWaterPoint(const TArray<FVector>& Points, const FVector& Eye)
{
    FVector Nearest = Points[0];
    double Distance = FVector::DistSquared(Nearest, Eye);
    for (int32 Index = 1; Index < Points.Num(); ++Index)
    {
        const FVector Candidate = FMath::ClosestPointOnSegment(Eye, Points[Index - 1], Points[Index]);
        const double CandidateDistance = FVector::DistSquared(Candidate, Eye);
        if (CandidateDistance < Distance)
        {
            Nearest = Candidate;
            Distance = CandidateDistance;
        }
    }
    return Nearest;
}
}

UAudioComponent* AFerrataPawn::CreateAmbientLoop(FName Name, const TCHAR* AssetPath, bool bSpatial)
{
    USoundWave* Sound = LoadObject<USoundWave>(nullptr, AssetPath);
    if (!Sound)
    {
        UE_LOG(LogTemp, Warning, TEXT("VF AMBIENT missing %s"), AssetPath);
        return nullptr;
    }
    if (Sound->NumChannels != (bSpatial ? 1 : 2) || !Sound->bLooping || !Sound->IsPlayWhenSilent())
    {
        UE_LOG(LogTemp, Error, TEXT("VF AMBIENT unexpected SoundWave settings for %s (channels=%d loop=%d virtualization=%d)"),
            AssetPath, Sound->NumChannels, Sound->bLooping, static_cast<int32>(Sound->VirtualizationMode));
        return nullptr;
    }

    UAudioComponent* Audio = NewObject<UAudioComponent>(this, Name);
    Audio->bAutoActivate = false;
    Audio->bAutoDestroy = false;
    Audio->bStopWhenOwnerDestroyed = true;
    Audio->bAllowSpatialization = bSpatial;
    Audio->bEnableLowPassFilter = true;
    Audio->LowPassFilterFrequency = OpenCutoffHz;
    Audio->SetSound(Sound);
    Audio->SetVolumeMultiplier(0.f);
    Audio->ComponentTags.Add(TEXT("Ambient"));
    Audio->ComponentTags.Add(bSpatial ? TEXT("AmbientWater") : TEXT("AmbientBed"));
    AddInstanceComponent(Audio);
    Audio->RegisterComponent();
    AmbientLoops.Add(Audio);
    UE_LOG(LogTemp, Display, TEXT("VF AMBIENT loaded %s asset=%s channels=%d duration=%.2fs spatial=%d"),
        *Name.ToString(), AssetPath, Sound->NumChannels, Sound->Duration, bSpatial);
    return Audio;
}

void AFerrataPawn::AddWaterAmbience(FName Name, const TCHAR* AssetPath, TArray<FVector> Centerline,
    float Gain, float InnerRadiusCm, float FalloffCm, bool bTunnelOnly, float StartTime)
{
    if (Centerline.IsEmpty()) return;
    UAudioComponent* Audio = CreateAmbientLoop(Name, AssetPath, true);
    if (!Audio) return;

    // The sound originates just above the surface, clear of channel floor collision.
    for (FVector& Point : Centerline) Point.Z += 30.0;
    FSoundAttenuationSettings Attenuation;
    Attenuation.bAttenuate = true;
    Attenuation.bSpatialize = true;
    Attenuation.DistanceAlgorithm = EAttenuationDistanceModel::Linear;
    Attenuation.AttenuationShape = EAttenuationShape::Sphere;
    Attenuation.AttenuationShapeExtents = FVector(InnerRadiusCm, 0, 0);
    Attenuation.FalloffDistance = FalloffCm;
    Attenuation.bAttenuateWithLPF = true;
    Attenuation.LPFRadiusMin = InnerRadiusCm;
    Attenuation.LPFRadiusMax = InnerRadiusCm + FalloffCm;
    Attenuation.LPFFrequencyAtMin = OpenCutoffHz;
    Attenuation.LPFFrequencyAtMax = 2200.f;
    Attenuation.bEnableOcclusion = true;
    Attenuation.bUseComplexCollisionForOcclusion = true;
    Attenuation.OcclusionTraceChannel = ECC_Visibility;
    Attenuation.OcclusionLowPassFilterFrequency = 1800.f;
    Attenuation.OcclusionVolumeAttenuation = 0.55f;
    Attenuation.OcclusionInterpolationTime = 0.6f;
    Audio->OcclusionCheckInterval = 0.5f;
    Audio->AdjustAttenuation(Attenuation);
    Audio->SetWorldLocation(NearestWaterPoint(Centerline, Camera->GetComponentLocation()));
    Audio->Play(StartTime);
    UE_LOG(LogTemp, Display, TEXT("VF AMBIENT source=%s position=%s pathPoints=%d inner=%.0fcm falloff=%.0fcm gain=%.3f tunnelOnly=%d"),
        *Name.ToString(), *Audio->GetComponentLocation().ToString(), Centerline.Num(), InnerRadiusCm, FalloffCm, Gain, bTunnelOnly);
    AmbientWaterSources.Add({Audio, MoveTemp(Centerline), Gain, bTunnelOnly});
}

void AFerrataPawn::InitializeAmbience()
{
    MountainAmbience = CreateAmbientLoop(TEXT("MountainAmbience"), MountainSound, false);
    if (MountainAmbience) MountainAmbience->Play();
    if (!Environment) return;

    if (ActiveCourse == FerrataCourses::Sorrosal)
    {
        const FTransform Frame = Environment->GetRootComponent()->GetComponentTransform();
        const FSorrosalWaterLayout Water = FerrataSorrosalWater::MakeLayout();
        AddWaterAmbience(TEXT("SorrosalUpperFalls"), FallsSound, {Frame.TransformPosition(Water.Upper.Impact)},
            0.17f, 600.f, 13400.f);
        // The lower fall is farther from the route and starts at a different phase of the recording.
        AddWaterAmbience(TEXT("SorrosalLowerFalls"), FallsSound, {Frame.TransformPosition(Water.Lower.Impact)},
            0.10f, 700.f, 13300.f, false, 11.f);
        TArray<FVector> Headwater, Tunnel;
        for (const FSorrosalWaterChannelPoint& Point : Water.Channels[0]) Headwater.Add(Frame.TransformPosition(Point.Center));
        for (const FSorrosalWaterChannelPoint& Point : Water.Channels.Last()) Tunnel.Add(Frame.TransformPosition(Point.Center));
        AddWaterAmbience(TEXT("SorrosalHeadwater"), RiverSound, MoveTemp(Headwater), 0.18f, 250.f, 3350.f);
        AddWaterAmbience(TEXT("SorrosalTunnelWater"), RiverSound, MoveTemp(Tunnel), 0.16f, 120.f, 1080.f, true);
        return;
    }

    const bool bCares = ActiveCourse == FerrataCourses::Valdeon;
    if (!bCares && ActiveCourse != FerrataCourses::Penarruscos) return;
    const FName MeshName = bCares ? TEXT("ValdeonCaresRiver") : TEXT("PenarruscosDevaSurface");
    // The middle vertex in each surveyed strip row is the local water centerline.
    const int32 Columns = bCares ? 15 : static_cast<int32>(vf::penarruscos::river::CrossSections.size());
    TArray<UProceduralMeshComponent*> Meshes;
    Environment->GetComponents(Meshes);
    for (UProceduralMeshComponent* Mesh : Meshes)
    {
        if (Mesh->GetFName() != MeshName) continue;
        const FProcMeshSection* Section = Mesh->GetProcMeshSection(0);
        if (!Section || Section->ProcVertexBuffer.IsEmpty() || Section->ProcVertexBuffer.Num() % Columns != 0) break;

        TArray<FVector> Path;
        Path.Reserve(Section->ProcVertexBuffer.Num() / Columns);
        const FTransform Frame = Mesh->GetComponentTransform();
        for (int32 Index = Columns / 2; Index < Section->ProcVertexBuffer.Num(); Index += Columns)
            Path.Add(Frame.TransformPosition(Section->ProcVertexBuffer[Index].Position));
        AddWaterAmbience(bCares ? TEXT("CaresRiverAmbience") : TEXT("DevaRiverAmbience"), RiverSound, MoveTemp(Path),
            bCares ? 0.14f : 0.11f, 350.f, bCares ? 11650.f : 19650.f);
        return;
    }
    UE_LOG(LogTemp, Warning, TEXT("VF AMBIENT river centerline unavailable: %s"), *MeshName.ToString());
}

void AFerrataPawn::DuckAmbienceForClick()
{
    AmbientClickDuckSeconds = 0.13f;
    for (UAudioComponent* Audio : AmbientLoops) Audio->AdjustVolume(0.02f, 0.55f);
}

void AFerrataPawn::TickAmbience(float Dt)
{
    const auto& State = Climb.State();
    const bool bClimbing = Screen == EFerrataScreen::Climbing;
    const bool bPaused = Screen == EFerrataScreen::Paused;
    const bool bResult = Screen == EFerrataScreen::Result;
    const bool bRouteView = bClimbing || bPaused || bResult;
    const bool bTunnel = bRouteView && ActiveCourse == FerrataCourses::Sorrosal && vf::sorrosal::IsTunnel(State.row);
    const bool bWeatherCue = bRouteView && (State.condition == vf::AttemptCondition::Wet || State.hazard == vf::HazardKind::Wind);
    const FVector Eye = Camera->GetComponentLocation();

    AmbientProbeDelay -= Dt;
    if (bClimbing && AmbientProbeDelay <= 0.f)
    {
        constexpr double ProbeHeightCm = 3000.0;
        AmbientProbeDelay = 0.5f;
        FHitResult Roof;
        const FCollisionQueryParams Query(SCENE_QUERY_STAT(FerrataAmbientExposure), true, this);
        const FVector Start = Eye + FVector(0, 0, 10);
        const bool bCovered = GetWorld()->LineTraceSingleByChannel(Roof, Start, Start + FVector(0, 0, ProbeHeightCm),
            ECC_Visibility, Query);
        AmbientSkyTarget = bCovered ? FMath::Clamp(static_cast<float>(Roof.Distance / ProbeHeightCm), 0.f, 1.f) : 1.f;
    }
    else if (!bRouteView) AmbientSkyTarget = 1.f;

    AmbientExposure = FMath::FInterpTo(AmbientExposure, AmbientSkyTarget, Dt, 3.f);
    AmbientTunnel = FMath::FInterpTo(AmbientTunnel, bTunnel ? 1.f : 0.f, Dt, 4.f);
    float SceneGain = 0.10f;
    if (bClimbing) SceneGain = 1.f;
    else if (bPaused) SceneGain = 0.15f;
    else if (bResult) SceneGain = 0.38f;
    AmbientMix = FMath::FInterpTo(AmbientMix, SceneGain, Dt, 5.f);

    if (AmbientClickDuckSeconds > 0.f)
    {
        AmbientClickDuckSeconds -= Dt;
        if (AmbientClickDuckSeconds <= 0.f)
            for (UAudioComponent* Audio : AmbientLoops) Audio->AdjustVolume(0.25f, 1.f);
    }
    const auto Mix = [&](UAudioComponent* Audio, float Gain, float TunnelCutoffHz) {
        if (!Audio) return;
        const float Volume = FMath::FInterpTo(Audio->VolumeMultiplier, Gain * AmbientMix, Dt, 5.f);
        if (!FMath::IsNearlyEqual(Audio->VolumeMultiplier, Volume, 0.00001f)) Audio->SetVolumeMultiplier(Volume);

        const float Cutoff = OpenCutoffHz * FMath::Pow(TunnelCutoffHz / OpenCutoffHz, AmbientTunnel);
        if (!FMath::IsNearlyEqual(Audio->LowPassFilterFrequency, Cutoff, 1.f))
        {
            Audio->LowPassFilterFrequency = Cutoff;
            Audio->SetLowPassFilterFrequency(Cutoff);
        }
    };

    const float AirGain = FMath::Lerp(0.15f, 0.28f, AmbientExposure) * (bWeatherCue ? 0.72f : 1.f);
    Mix(MountainAmbience, AirGain * FMath::Lerp(1.f, 0.12f, AmbientTunnel), 950.f);
    for (const FAmbientWaterSource& Source : AmbientWaterSources)
    {
        if (bRouteView && Source.Centerline.Num() > 1)
        {
            const FVector Point = NearestWaterPoint(Source.Centerline, Eye);
            if (!Source.Component->GetComponentLocation().Equals(Point, 1.0)) Source.Component->SetWorldLocation(Point);
        }
        const float Enclosure = Source.bTunnelOnly ? AmbientTunnel : FMath::Lerp(1.f, 0.17f, AmbientTunnel);
        const float WaterGain = bRouteView ? Source.Gain * Enclosure * (bWeatherCue ? 0.82f : 1.f) : 0.f;
        Mix(Source.Component, WaterGain, Source.bTunnelOnly ? 6500.f : 1250.f);
    }

    if (WindAudio && !FMath::IsNearlyEqual(WindAudio->VolumeMultiplier, AmbientMix, 0.00001f))
        WindAudio->SetVolumeMultiplier(AmbientMix);
    const int32 LogState = static_cast<int32>(Screen) * 100 + static_cast<int32>(State.condition) * 10 + (bTunnel ? 1 : 0);
    if (LogState != AmbientLastLogState)
    {
        AmbientLastLogState = LogState;
        UE_LOG(LogTemp, Display, TEXT("VF AMBIENT state course=%d screen=%d condition=%d tunnel=%d exposure=%.3f mix=%.3f loops=%d"),
            ActiveCourse, static_cast<int32>(Screen), static_cast<int32>(State.condition), bTunnel, AmbientExposure, AmbientMix, AmbientLoops.Num());
    }
}
