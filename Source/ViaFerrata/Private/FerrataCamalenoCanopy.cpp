#include "FerrataCamalenoCanopy.h"

#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Components/SceneComponent.h"
#include "Engine/StaticMesh.h"
#include "GameFramework/Actor.h"

namespace FerrataCamalenoCanopy
{
namespace
{
    struct FCrown
    {
        double East, South, Width, Depth, Height, Bearing;
    };

    // Crown centres and horizontal sizes measured in metres on the 2023 PNOA near crop.
    // Heights and bearing adapt the existing CC0 broadleaf mesh to the visible woodland edge.
    constexpr FCrown Sites[] = {
        {-7.95, -11.05, 3.40, 4.70, 4.70, -20},
        {-12.65, -17.05, 3.85, 5.15, 6.05, 18},
        {-5.65, -17.60, 4.15, 4.80, 5.55, -36},
        {-9.55, -22.75, 4.65, 5.40, 7.05, 154},
        {-3.80, -23.45, 4.10, 4.85, 6.10, 38},
        {-2.60, -29.25, 4.70, 5.75, 6.80, 67},
        {-4.50, -34.55, 5.30, 5.65, 7.45, 113},
    };
}

int32 Build(AActor& Owner, USceneComponent& Root, UStaticMesh& Tree,
    FerrataCamalenoDressing::FHeightQuery TerrainHeight)
{
    const FBox Bounds = Tree.GetBoundingBox();
    const FVector Size = Bounds.GetSize(), Center = Bounds.GetCenter();
    if (!Bounds.IsValid || Size.Z < 440.0 || Size.Z > 480.0 || Size.X <= 0.0 || Size.Y <= 0.0)
        return 0;

    TArray<FTransform> Instances;
    Instances.Reserve(UE_ARRAY_COUNT(Sites));
    for (const FCrown& Site : Sites)
    {
        const FVector Scale = FVector(Site.Width, Site.Depth, Site.Height) * 100.0 / Size;
        const FRotator Bearing(0.0, Site.Bearing, 0.0);
        // The scanned crown overhangs its trunk. Fit that offset before sampling the stem elevation.
        const FVector Offset = Bearing.RotateVector(FVector(Center.X * Scale.X, Center.Y * Scale.Y, 0.0));
        FVector Stem = FVector(Site.East * 100.0, Site.South * 100.0, 0.0) - Offset;
        if (!TerrainHeight(Stem.X, Stem.Y, Stem.Z) || !FMath::IsFinite(Stem.Z)) continue;
        Stem.Z -= Bounds.Min.Z * Scale.Z + 4.5;
        Instances.Emplace(Bearing, Stem, Scale);
    }
    if (Instances.IsEmpty()) return 0;

    auto* Canopy = NewObject<UHierarchicalInstancedStaticMeshComponent>(&Owner, TEXT("CamalenoApproachCanopy"));
    Canopy->SetupAttachment(&Root);
    Canopy->SetMobility(Root.GetMobility());
    Canopy->SetStaticMesh(&Tree);
    Canopy->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Canopy->SetCastShadow(true);
    Owner.AddInstanceComponent(Canopy);
    Canopy->RegisterComponent();
    Canopy->AddInstances(Instances, false, false, false);
    return Instances.Num();
}
}
