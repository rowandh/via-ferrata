#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "FerrataScannedCliff.generated.h"

class UStaticMeshComponent;
class UMaterialInstanceDynamic;

/** One surveyed limestone mesh, positioned around the playable route. */
UCLASS()
class VIAFERRATA_API AFerrataScannedCliff : public AActor
{
    GENERATED_BODY()
public:
    AFerrataScannedCliff();
    bool IsAvailable() const;
    bool HasTransition() const;
    bool SampleRockX(float Y, float Z, float& X) const;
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
