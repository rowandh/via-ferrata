#include "FerrataGameMode.h"
#include "FerrataPawn.h"
#include "FerrataHUD.h"
#include "GameFramework/PlayerController.h"

AFerrataGameMode::AFerrataGameMode()
{
    DefaultPawnClass = AFerrataPawn::StaticClass();
    HUDClass = AFerrataHUD::StaticClass();
    PlayerControllerClass = APlayerController::StaticClass();
}
