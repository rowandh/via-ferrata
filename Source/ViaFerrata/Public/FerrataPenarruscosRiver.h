#pragma once

#include "CoreMinimal.h"

class AActor;

namespace FerrataPenarruscosRiver
{
    using FGroundHeight = TFunctionRef<double(double, double)>;

    // TerrainSha1 hashes the exact loaded terrain file. SampleGroundZ reads
    // that terrain's triangles in section centimetres during this call.
    bool Build(AActor& Owner, const FString& ChannelFile, const FString& TerrainSha1, FGroundHeight SampleGroundZ);
}
