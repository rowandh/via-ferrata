#pragma once

#include "CoreMinimal.h"

class AActor;
class UMaterialInstanceDynamic;

struct FSorrosalWaterDrop
{
    FVector Lip = FVector::ZeroVector;
    FVector Impact = FVector::ZeroVector;
    double LipHalfWidthCm = 90.0;
    double ImpactHalfWidthCm = 145.0;
    double MistRadiusCm = 260.0;

    double FlightSeconds() const;
    FVector CenterAt(double Fraction) const;
    double HalfWidthAt(double Fraction) const;
};

struct FSorrosalWaterPool
{
    FVector Center = FVector::ZeroVector;
    FVector2D HalfSizeCm = FVector2D(350.0, 230.0);
    double YawDegrees = 0.0;
};

struct FSorrosalWaterChannelPoint
{
    FVector Center;
    double HalfWidthCm;
};

struct FSorrosalWaterLayout
{
    FSorrosalWaterDrop Upper;
    FSorrosalWaterDrop Lower;
    FSorrosalWaterPool ShelfPool;
    FSorrosalWaterPool BasePool;
    TArray<TArray<FSorrosalWaterChannelPoint>> Channels;
};

namespace FerrataSorrosalWater
{
    FSorrosalWaterLayout MakeLayout();
    // Positions are section-local centimetres relative to Owner's environment root.
    bool Build(AActor& Owner, const FSorrosalWaterLayout& Layout,
        TFunctionRef<double(double, double)> SampleGroundZ, TArray<TObjectPtr<UMaterialInstanceDynamic>>& WetMaterials);
}
