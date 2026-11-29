#pragma once

#include "CoreMinimal.h"
#include "Math/RandomStream.h"
#include "Templates/Function.h"

#include <array>

class UProceduralMeshComponent;

namespace FerrataRockfall
{
    constexpr int32 MainFragments = 10;
    constexpr int32 MaxFragments = 23;

    struct FFragment
    {
        FVector Position = FVector::ZeroVector;
        FVector Velocity = FVector::ZeroVector;
        FVector SpinAxis = FVector::UpVector;
        FQuat Rotation = FQuat::Identity;
        double Radius = 0.0;
        double Spin = 0.0;
        double ReleaseAt = 0.0;
        double ExpiresAt = 0.0;
        int32 Contacts = 0;
        bool bVisible = false;
        bool bSettled = false;
    };

    struct FEvent
    {
        std::array<FFragment, MaxFragments> Fragments;
        FRandomStream Random;
        double Age = 0.0;
        int32 FittedOrigins = 0;
        int32 Impacts = 0;
        int32 ChipsReleased = 0;
        bool bActive = false;
    };

    struct FImpact
    {
        FVector Center, Contact, Normal;
        double T = 0.0;
    };

    using FSampleFace = TFunctionRef<bool(const FVector&, const FVector&, double&)>;
    using FSweep = TFunctionRef<bool(const FVector&, const FVector&, double, FImpact&)>;

    void Begin(FEvent& Event, const FVector& Reference, const FVector& IntoWall, int32 Seed, FSampleFace SampleFace);
    void Update(FEvent& Event, double Delta, FSweep Sweep);
    void BuildFragmentMesh(UProceduralMeshComponent& Mesh, int32 Variant);
}
