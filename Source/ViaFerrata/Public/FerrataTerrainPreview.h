#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/HUD.h"
#include "FerrataTerrainPreview.generated.h"

class ACameraActor;

UCLASS()
class VIAFERRATA_API AFerrataTerrainPreviewHUD : public AHUD
{
    GENERATED_BODY()
public:
    virtual void DrawHUD() override;
};

/** Camera inspection of the georeferenced Pandillo landscape. */
UCLASS()
class VIAFERRATA_API AFerrataTerrainPreviewMode : public AGameModeBase
{
    GENERATED_BODY()
public:
    AFerrataTerrainPreviewMode();
    virtual void StartPlay() override;
    virtual void Tick(float DeltaSeconds) override;

private:
    TWeakObjectPtr<ACameraActor> View;
    FString CapturePath;
    double StartedAt = 0;
    double TerrainReadyAt = 0;
    int32 ViewIndex = 0;
    bool bCapture = false;
};
