#pragma once
#include "CoreMinimal.h"
#include "GameFramework/SaveGame.h"
#include "FerrataSave.generated.h"

UCLASS()
class VIAFERRATA_API UFerrataSave : public USaveGame
{
    GENERATED_BODY()
public:
    UPROPERTY() int32 Version = 1;
    UPROPERTY(BlueprintReadWrite, Category="Progress") bool bCamalenoCompleted = false;
    UPROPERTY(BlueprintReadWrite, Category="Progress") float BestSeconds = 0;
    // Each saved entry records completion. A zero time means there is no valid record yet.
    UPROPERTY(BlueprintReadOnly, Category="Progress") TMap<int32, float> LaterCourseBestSeconds;
};
