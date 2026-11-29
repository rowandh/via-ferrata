#pragma once

#include "CoreMinimal.h"
#include "Templates/Function.h"

class UProceduralMeshComponent;

namespace FerrataCamalenoDressing
{
    using FHeightQuery = TFunctionRef<bool(double, double, double&)>;
    using FCliffQuery = TFunctionRef<bool(double, double, float&)>;

    // Section centimetres. Each terrain query takes X/Y and the wall query takes Y/Z.
    bool Build(UProceduralMeshComponent& Stone, FHeightQuery TerrainHeight, FHeightQuery StartingGroundHeight,
        FCliffQuery CliffFront, TArray<FTransform> (&Grass)[3], TArray<FTransform>& BankGrass);

    void BuildBankScrub(FHeightQuery TerrainHeight, FHeightQuery StartingGroundHeight,
        const FBox& SourceBounds, TArray<FTransform>& Scrub);
}
