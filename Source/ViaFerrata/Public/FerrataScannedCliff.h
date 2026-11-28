#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "FerrataScannedCliff.generated.h"

class UStaticMeshComponent;
class UMaterialInstanceDynamic;

/** Visible limestone scan and its simplified placement and collision mesh. */
UCLASS()
class VIAFERRATA_API AFerrataScannedCliff : public AActor
{
    GENERATED_BODY()
public:
    AFerrataScannedCliff();
    bool IsAvailable() const;
    bool HasTransition() const;
    bool SampleRockX(float Y, float Z, float& X) const;
    bool TraceRock(const FVector& Start, const FVector& End, FHitResult& Hit) const;
    void SetWetness(float Amount);

protected:
    virtual void BeginPlay() override;

private:
    UPROPERTY() TObjectPtr<UStaticMeshComponent> Rock;
    UPROPERTY() TObjectPtr<UStaticMeshComponent> CollisionRock;
    UPROPERTY() TObjectPtr<UStaticMeshComponent> Transition;
    UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> RockMaterial;
    UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> SupportMaterial;
};
