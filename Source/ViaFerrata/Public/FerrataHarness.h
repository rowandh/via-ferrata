#pragma once

#include "ProceduralMeshComponent.h"
#include "FerrataHarness.generated.h"

UCLASS()
class VIAFERRATA_API UFerrataHarness : public UProceduralMeshComponent
{
    GENERATED_BODY()

public:
    static constexpr double OutletForwardCm = 8.0;
    explicit UFerrataHarness(const FObjectInitializer& ObjectInitializer);
    void UpdatePose(const FVector& LeftPin, const FVector& RightPin, bool bClimberVisible);

protected:
    virtual void BeginPlay() override;

private:
    void BuildGeometry(double HalfPinSpacing);
    double BuiltHalfPinSpacing = -1.0;
};
