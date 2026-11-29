#pragma once

#include "CoreMinimal.h"

class AActor;
class USceneComponent;
class UStaticMesh;

namespace FerrataCamalenoValleyCanopy
{
    int32 Build(AActor& Owner, USceneComponent& Root, UStaticMesh& Tree, const FTransform& GeographyToSection);
}
