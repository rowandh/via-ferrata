#include "FerrataTerrainPreview.h"
#include "FerrataEnvironment.h"
#include "Camera/CameraActor.h"
#include "Engine/Canvas.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "UnrealClient.h"

namespace
{
    const FName CameraTags[] = {TEXT("Outward"), TEXT("Wall")};
}

void AFerrataTerrainPreviewHUD::DrawHUD()
{
    Super::DrawHUD();
    if (!Canvas) return;
    DrawRect(FLinearColor(0, 0, 0, 0.72f), 0, Canvas->SizeY - 31, Canvas->SizeX, 31);
    DrawText(TEXT("Obra derivada de PNOA 2023 y MDT05-cob1 2008-2015 · CC BY 4.0 · scne.es"),
             FLinearColor::White, 18, Canvas->SizeY - 23);
}

AFerrataTerrainPreviewMode::AFerrataTerrainPreviewMode()
{
    DefaultPawnClass = nullptr;
    HUDClass = AFerrataTerrainPreviewHUD::StaticClass();
    PrimaryActorTick.bCanEverTick = true;
}

void AFerrataTerrainPreviewMode::StartPlay()
{
    Super::StartPlay();
    bCapture = FParse::Param(FCommandLine::Get(), TEXT("VFPreviewCapture"));
    StartedAt = FPlatformTime::Seconds();
}

void AFerrataTerrainPreviewMode::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);
    const double Now = FPlatformTime::Seconds();
    if (Now - StartedAt > 120)
    {
        UE_LOG(LogTemp, Error, TEXT("Pandillo preview did not find the expected terrain or write the capture"));
        FPlatformMisc::RequestExitWithStatus(false, 1);
        return;
    }
    APlayerController* Controller = GetWorld()->GetFirstPlayerController();
    if (!Controller) return;
    if (!View.IsValid())
    {
        for (TActorIterator<ACameraActor> It(GetWorld()); It; ++It)
        {
            if (!It->ActorHasTag(CameraTags[ViewIndex])) continue;
            View = *It;
            Controller->SetViewTarget(*It);
            break;
        }
    }
    if (!View.IsValid()) return;
    if (!bCapture)
    {
        SetActorTickEnabled(false);
        return;
    }
    if (!CapturePath.IsEmpty())
    {
        if (FScreenshotRequest::IsScreenshotRequested() || IFileManager::Get().FileSize(*CapturePath) <= 0) return;
        UE_LOG(LogTemp, Display, TEXT("Pandillo preview saved %s"), *CapturePath);
        if (++ViewIndex == UE_ARRAY_COUNT(CameraTags))
        {
            SetActorTickEnabled(false);
            FPlatformMisc::RequestExit(false);
            return;
        }
        CapturePath.Reset();
        TerrainReadyAt = 0;
        View.Reset();
        return;
    }
    if (TerrainReadyAt == 0)
    {
        FHitResult Hit;
        const FVector Eye = View->GetActorLocation();
        if (!GetWorld()->LineTraceSingleByChannel(Hit, Eye, Eye - FVector(0, 0, 300), ECC_Visibility)) return;
        const auto* Terrain = Cast<AFerrataEnvironment>(Hit.GetActor());
        if (!Terrain || !Terrain->bTerrainPreviewOnly || !FMath::IsNearlyEqual(Hit.Distance, 180.f, 2.f)) return;
        UE_LOG(LogTemp, Display, TEXT("Pandillo %s view: camera is %.2f cm above rendered terrain"),
               *CameraTags[ViewIndex].ToString(), Hit.Distance);
        TerrainReadyAt = Now;
    }
    // Let the camera exposure and streamed imagery settle after switching views.
    if (Now - TerrainReadyAt < 3) return;
    CapturePath = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("TerrainPreviews/Pandillo") /
                  (CameraTags[ViewIndex].ToString().ToLower() + TEXT(".png")));
    IFileManager::Get().MakeDirectory(*FPaths::GetPath(CapturePath), true);
    IFileManager::Get().Delete(*CapturePath);
    FScreenshotRequest::RequestScreenshot(CapturePath, true, false);
}
