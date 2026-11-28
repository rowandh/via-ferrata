#pragma once

#include "CoreMinimal.h"

class AActor;
class UMaterialInterface;
class UProceduralMeshComponent;

namespace FerrataValdeonBridges
{
    struct FSpan
    {
        int32 Index = INDEX_NONE;
        double DeflectionCm = 0;
        UProceduralMeshComponent* Deck = nullptr;
        UProceduralMeshComponent* Suspension = nullptr;
        TArray<FVector> DeckRest;
        TArray<FVector> SuspensionRest;
        TArray<float> DeckWeights;
        TArray<float> SuspensionWeights;
        TArray<FVector> Scratch;
    };

    bool Build(AActor& Owner, UMaterialInterface& SteelMaterial, FSpan (&Spans)[2]);

    // Positive displacement lowers the loaded span. Return the applied motion so
    // foot placement uses the same geometry and the cable stays separately anchored.
    double SetDeflection(FSpan& Span, double DisplacementCm);
}
