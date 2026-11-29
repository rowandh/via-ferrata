#pragma once

#include "CoreMinimal.h"
#include "FerrataRockfall.h"
#include "FerrataValdeonBridges.h"
#include "GameFramework/Actor.h"
#include "FerrataEnvironment.generated.h"

class AFerrataScannedCliff;
struct FFerrataHardwarePlacement;
class UProceduralMeshComponent;
class UInstancedStaticMeshComponent;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class UDirectionalLightComponent;
class USkyLightComponent;
class UVolumetricCloudComponent;
class UExponentialHeightFogComponent;

enum class EFerrataSurfaceDetail : uint8 { Terrain, Handhold };

struct FFerrataCableSpan
{
    static constexpr int32 Pieces = 14;
    static constexpr double OuterRadiusCm = 0.60;
    static constexpr double PostRadiusCm = 1.5;
    FVector Start;
    FVector End;
    double RadiusCm = OuterRadiusCm;
    double VerticalSagCm = 0.0;
    TOptional<FVector> StartMount;
    TOptional<FVector> EndMount;
    FVector Sample(double T) const;
    FVector Tangent(double T) const;
};

/** Route hardware, georeferenced terrain and mountain weather. */
UCLASS(Blueprintable)
class VIAFERRATA_API AFerrataEnvironment : public AActor
{
    GENERATED_BODY()

public:
    AFerrataEnvironment();
    virtual void Tick(float DeltaSeconds) override;

    void ConfigureFittedCourse(int32 CourseIndex, const FTransform& SectionToGeography);
    bool IsFittedSceneReady() const { return bFittedTerrainBuilt && bFittedRockBuilt; }
    bool SampleClimbingFaceX(double Y, double Z, float& X) const;
    bool SampleClimbingSurface(const FVector& Point, const FVector& Forward, double& Distance,
        EFerrataSurfaceDetail Detail = EFerrataSurfaceDetail::Terrain) const;
    void UpdateBridgeLoad(int32 ActiveSpan, double Station, double Gust, float DeltaSeconds);
    double GetBridgeDeflection(int32 Span) const { return ValdeonBridges[Span].DeflectionCm; }
    UProceduralMeshComponent* GetBridgeDeck(int32 Span) const { return ValdeonBridges[Span].Deck; }

    UFUNCTION(BlueprintCallable, Category="Ferrata|Environment")
    void BuildRoute(const TArray<FVector>& HoldPositions, const TArray<int32>& HoldKinds,
                    const TArray<int32>& AnchorIndices);
    void BuildPlacedRoute(const TArray<FVector>& Holds, const TArray<int32>& Kinds, const TArray<int32>& Anchors,
                          const FFerrataHardwarePlacement* Placement, const TArray<double>& SpanSagCm = {});

    UFUNCTION(BlueprintCallable, Category="Ferrata|Weather")
    void SetWeather(float StormAmount, float WindStrength);

    UFUNCTION(BlueprintCallable, Category="Ferrata|Weather")
    void TriggerRockfall(FVector AbovePosition);

    void TriggerRockfallFromFace(FVector Origin, FVector IntoWall);
    void ResetRockfall();
    const FerrataRockfall::FEvent& GetRockfallEvent() const { return Rockfall; }

    UFUNCTION(BlueprintCallable, Category="Ferrata|Weather")
    void SetInsects(bool bActive, FVector EyeLocation, FRotator ViewRotation);

    static FVector CableOffset() { return FVector(12.0, 54.0, 0.0); }
    const FFerrataCableSpan* GetCableSpan(int32 Index) const
    {
        return CableSpans.IsValidIndex(Index) ? &CableSpans[Index] : nullptr;
    }

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Ferrata|Art")
    TObjectPtr<UMaterialInterface> LimestoneMaterial;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Ferrata|Art")
    TObjectPtr<UMaterialInterface> TerrainMaterial;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Ferrata|Art")
    TObjectPtr<UMaterialInterface> SteelMaterial;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Ferrata|Art")
    TObjectPtr<UMaterialInterface> RustMaterial;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Ferrata|Art")
    int32 LandscapeSeed = 1986;

    UPROPERTY(EditAnywhere, Category="Ferrata|Geography")
    FString GeographyFilename = TEXT("camaleno_terrain.json");

    UPROPERTY(EditAnywhere, Category="Ferrata|Geography")
    bool bTerrainPreviewOnly = false;

protected:
    virtual void BeginPlay() override;

private:
    using FGrassInstances = TArray<FTransform>[3];

    void BuildEnvironment();
    void BuildSocuevaAlternateCable();
    void BuildGeography(FGrassInstances* DressingGrass = nullptr);
    void BuildWoodland(const FString& PlacementPath);
    void BuildGrass(const TCHAR* Filename, int32 MaxInstances, double RadiusCm, FGrassInstances* DressingGrass = nullptr);
    void AddGrassInstances(const FGrassInstances& Instances);
    void UpdateInsects(float DeltaSeconds);
    void UpdateRockfall(float DeltaSeconds);
    UProceduralMeshComponent* NewSurface(FName Name, UMaterialInterface* Material);

    UPROPERTY() TObjectPtr<AFerrataScannedCliff> ScannedCliff;
    UPROPERTY() TObjectPtr<UProceduralMeshComponent> CableFittings;
    UPROPERTY() TObjectPtr<UProceduralMeshComponent> WireRope;
    UPROPERTY(Transient) TArray<TObjectPtr<UProceduralMeshComponent>> OtherWireSpans;
    UPROPERTY() TObjectPtr<UProceduralMeshComponent> Staples;
    UPROPERTY() TObjectPtr<UProceduralMeshComponent> LooseStaples;
    UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> Rain;
    UPROPERTY(Transient) TArray<TObjectPtr<UProceduralMeshComponent>> RockfallMeshes;
    UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> InsectBodies;
    UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> InsectWings;
    UPROPERTY() TObjectPtr<UDirectionalLightComponent> Sun;
    UPROPERTY() TObjectPtr<USkyLightComponent> SkyLight;
    UPROPERTY() TObjectPtr<UVolumetricCloudComponent> Clouds;
    UPROPERTY() TObjectPtr<UExponentialHeightFogComponent> Fog;
    UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> WeatherCloudMaterial;
    UPROPERTY() TArray<TObjectPtr<UMaterialInstanceDynamic>> WetMaterials;

    TArray<FFerrataCableSpan> CableSpans;
    TArray<FTransform> ValdeonBankTrees;
    FerrataValdeonBridges::FSpan ValdeonBridges[2];
    double BridgeCompression[2] = {};
    double BridgeVelocity[2] = {};
    TArray<FVector> RainOffsets;
    FerrataRockfall::FEvent Rockfall;
    // Opt-in authored upper-wall trial; source geography retains the operator marker datum.
    FTransform GeographyToSection = FTransform::Identity;
    int32 SceneCourseIndex = 0;
    float Storm = 0.0f;
    float Wind = 0.0f;
    float ClearCloudCoverage = 0.0f;
    float ClearCloudDensity = 0.0f;
    float Elapsed = 0.0f;
    float InsectElapsed = 0.0f;
    FVector InsectCenter = FVector::ZeroVector;
    FVector InsectTargetCenter = FVector::ZeroVector;
    FQuat InsectBasis = FQuat::Identity;
    bool bInsectsActive = false;
    bool bEnvironmentBuilt = false;
    bool bStartingGroundBuilt = false;
    bool bFittedTerrainBuilt = false;
    bool bFittedRockBuilt = false;
};
