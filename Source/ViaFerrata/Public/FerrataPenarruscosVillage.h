#pragma once

#include "CoreMinimal.h"

class AActor;
class USceneComponent;

namespace FerrataPenarruscosVillage
{
    struct FBuildConfig
    {
        FTransform GeographyToSection = FTransform::Identity;
        FString Filename = TEXT("penarruscos_village.json");
        FString ExpectedTerrainSHA1 = TEXT("59b672d0d9f14a65c409b4f46a88223aa65df583");
    };

    bool Build(AActor& Owner, USceneComponent& Parent, const FBuildConfig& Config = {});
}
