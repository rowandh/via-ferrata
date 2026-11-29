#include "FerrataCamalenoPastureDressing.h"

#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "GameFramework/Actor.h"

namespace FerrataCamalenoPastureDressing
{
namespace
{
    struct FCrown
    {
        double East, South, Width, Depth, Height, Bearing;
    };

    // Individual crown centres and widths traced on the 2023 PNOA near image.
    // The primary crown follows IGN vegetation heights. The low scrub varies with the observed footprint.
    constexpr FCrown Sites[] = {
        {-55.03,  -63.53, 4.88, 5.35, 5.14, -26},
        {-59.43,  -82.45, 1.37, 1.55,  .91,  28},
        {-52.71,  -76.34, 1.35, 1.76,  .84, -37},
        {-48.43, -107.71, 1.77, 1.17,  .89, 158},
        {-52.83,  -94.53, 1.50, 1.11,  .68,  12},
        {-52.83,  -79.64, 1.21, 1.05,  .69,  57},
    };
}

int32 Build(AActor& Owner, USceneComponent& Root, UStaticMesh& Tree, FGroundHeight TerrainHeight)
{
    const FBox Bounds = Tree.GetBoundingBox();
    const FVector Size = Bounds.GetSize();
    if (!Bounds.IsValid || Size.GetMin() <= 0.0) return 0;
    const FVector Center = Bounds.GetCenter();

    TArray<FTransform> Instances;
    Instances.Reserve(UE_ARRAY_COUNT(Sites));
    for (const FCrown& Site : Sites)
    {
        const FVector Scale = FVector(Site.Width, Site.Depth, Site.Height) * 100.0 / Size;
        const FRotator Bearing(0.0, Site.Bearing, 0.0);
        const FVector CrownOffset = Bearing.RotateVector(FVector(Center.X * Scale.X, Center.Y * Scale.Y, 0.0));
        FVector Stem = FVector(Site.East * 100.0, Site.South * 100.0, 0.0) - CrownOffset;
        if (!TerrainHeight(Stem.X, Stem.Y, Stem.Z) || !FMath::IsFinite(Stem.Z)) continue;
        Stem.Z -= Bounds.Min.Z * Scale.Z + 4.3;
        Instances.Emplace(Bearing, Stem, Scale);
    }
    if (Instances.IsEmpty()) return 0;

    auto* Canopy = NewObject<UHierarchicalInstancedStaticMeshComponent>(&Owner, TEXT("CamalenoPastureDressing"));
    Canopy->SetupAttachment(&Root);
    Canopy->SetMobility(Root.GetMobility());
    Canopy->SetStaticMesh(&Tree);
    Canopy->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    // The ortho already supplies the ground shadows of these photographed crowns.
    Canopy->SetCastShadow(false);
    Owner.AddInstanceComponent(Canopy);
    Canopy->RegisterComponent();
    Canopy->AddInstances(Instances, false, false, false);
    return Instances.Num();
}
}
