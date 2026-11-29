#pragma once

#include "CoreMinimal.h"
#include "Math/Box2D.h"

namespace FerrataCamalenoRidge
{
    struct FMesh
    {
        TArray<FVector> Vertices;
        TArray<FVector2D> UV;
        TArray<FVector2D> LocalUV;
        TArray<FVector2D> NearUV;
        TArray<int32> Triangles;
        TArray<int32> OutsideTriangles;
        TArray<FIntPoint> BoundaryPairs;
        FBox2D Bounds = FBox2D(ForceInit);
    };

    // OutsideTriangles indexes the original terrain. Out is unchanged on failure.
    // BoundaryPairs maps replacement vertex X to its identical original terrain vertex Y.
    bool Build(FStringView BaseTerrainSha1, int32 Width, int32 Height, double BaseElevationM,
        TArrayView<const FVector> Vertices, TArrayView<const FVector2D> UV,
        TArrayView<const FVector2D> LocalUV, TArrayView<const FVector2D> NearUV,
        TArrayView<const int32> Triangles, FMesh& Out);
}
