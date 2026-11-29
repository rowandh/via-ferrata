#include "FerrataScannedCliff.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Math/RotationMatrix.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#if WITH_EDITOR
#include "StaticMeshCompiler.h"
#endif

AFerrataScannedCliff::AFerrataScannedCliff()
{
    PrimaryActorTick.bCanEverTick = false;
    Rock = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("ScannedLimestone"));
    SetRootComponent(Rock);
    Rock->SetMobility(EComponentMobility::Movable);
    Rock->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    CollisionRock = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("ScannedLimestoneQueries"));
    CollisionRock->SetupAttachment(Rock);
    CollisionRock->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
    CollisionRock->SetCollisionResponseToAllChannels(ECR_Block);
    CollisionRock->SetVisibility(false);
    CollisionRock->SetCastShadow(false);
}

void AFerrataScannedCliff::BeginPlay()
{
    Super::BeginPlay();
    UStaticMesh* High = LoadObject<UStaticMesh>(nullptr,
        TEXT("/Game/Scans/QuarryCliff/SM_QuarryCliffHigh.SM_QuarryCliffHigh"));
    UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr,
        TEXT("/Game/Scans/QuarryCliff/SM_QuarryCliffRaw.SM_QuarryCliffRaw"));
    if (!Mesh) Mesh = High;
    if (!Mesh || !High) return;
    const bool bUpperSection = FParse::Param(FCommandLine::Get(), TEXT("VFUpperSection"));
    UStaticMesh* TransitionMesh = bUpperSection
        ? LoadObject<UStaticMesh>(nullptr, TEXT("/Game/Scans/QuarryCliff/SM_QuarryCliffTransition.SM_QuarryCliffTransition")) : nullptr;
#if WITH_EDITOR
    // Runtime loading in -game can still trigger editor mesh compilation. Components
    // intentionally have no physics state until that finishes, so fit the route afterward.
    TArray<UStaticMesh*> RequiredMeshes = {High, Mesh};
    if (TransitionMesh) RequiredMeshes.Add(TransitionMesh);
    FStaticMeshCompilingManager::Get().FinishCompilation(RequiredMeshes);
#endif

    // FBX is imported with KeepXYZAxes: UE vertices are (source X, -source Y, source Z).
    // This rotation puts the surveyed upright face toward -X, retaining its real strata.
    const FQuat Orientation = FRotationMatrix::MakeFromXY(FVector(0,1,0), FVector(0,0,-1)).ToQuat();
    SetActorTransform(FTransform(Orientation, FVector(650,350,-112), FVector(1.4)));
    Rock->SetStaticMesh(Mesh);
    CollisionRock->SetStaticMesh(High);
    Rock->SetMobility(EComponentMobility::Static);
    CollisionRock->SetMobility(EComponentMobility::Static);
    CollisionRock->RecreatePhysicsState();
    UMaterialInterface* RenderMaterial = Mesh->GetMaterial(0);
    if (Mesh != High && !bUpperSection)
        if (UMaterialInterface* Stone = LoadObject<UMaterialInterface>(nullptr,
            TEXT("/Game/Materials/M_CamalenoClimbingStone.M_CamalenoClimbingStone")))
            RenderMaterial = Stone;
    if (RenderMaterial)
    {
        RockMaterial = UMaterialInstanceDynamic::Create(RenderMaterial, this);
        Rock->SetMaterial(0, RockMaterial);
    }
    if (TransitionMesh)
    {
        // Derived perimeter joins the actual Raw edge; no overlapping support copies.
        Transition = NewObject<UStaticMeshComponent>(this, TEXT("UpperSectionJoinedTransition"));
        Transition->SetupAttachment(Rock);
        Transition->SetRelativeTransform(FTransform::Identity);
        Transition->SetStaticMesh(TransitionMesh);
        Transition->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
        Transition->SetCollisionResponseToAllChannels(ECR_Block);
        Transition->SetCastShadow(true);
        Transition->SetMobility(EComponentMobility::Static);
        if (UMaterialInterface* Material = TransitionMesh->GetMaterial(0))
        {
            SupportMaterial = UMaterialInstanceDynamic::Create(Material, this);
            Transition->SetMaterial(0, SupportMaterial);
        }
        Transition->RegisterComponent();
        AddInstanceComponent(Transition);
        Transition->RecreatePhysicsState();
        UE_LOG(LogTemp, Display, TEXT("VIA FERRATA: joined Raw-boundary transition; query physics %d, bounds %s"),
            Transition->IsPhysicsStateCreated(), *Transition->Bounds.GetBox().ToString());
    }
    UE_LOG(LogTemp, Display, TEXT("VIA FERRATA: scanned limestone loaded: %s; query bounds %s; physics %d"),
        *Mesh->GetName(), *CollisionRock->Bounds.GetBox().ToString(), CollisionRock->IsPhysicsStateCreated());
}

bool AFerrataScannedCliff::IsAvailable() const
{
    return Rock && Rock->GetStaticMesh();
}

bool AFerrataScannedCliff::HasTransition() const
{
    return Transition && Transition->GetStaticMesh() && Transition->IsPhysicsStateCreated();
}

bool AFerrataScannedCliff::SampleRockX(float Y, float Z, float& X) const
{
    FHitResult Hit;
    if (!TraceRock(FVector(-1500, Y, Z), FVector(2500, Y, Z), Hit)) return false;
    X = Hit.ImpactPoint.X;
    return FMath::IsFinite(X);
}

bool AFerrataScannedCliff::TraceRock(const FVector& Start, const FVector& End, FHitResult& Hit) const
{
    if (!IsAvailable()) return false;
    FCollisionQueryParams Query(SCENE_QUERY_STAT(FerrataCliffPlacement), true);
    // The authored High mesh supplies inexpensive queries; Raw remains the visible surface.
    return CollisionRock->LineTraceComponent(Hit, Start, End, Query);
}

void AFerrataScannedCliff::SetWetness(float Amount)
{
    if (RockMaterial) RockMaterial->SetScalarParameterValue(TEXT("Wetness"), FMath::Clamp(Amount,0.f,1.f));
    if (SupportMaterial) SupportMaterial->SetScalarParameterValue(TEXT("Wetness"), FMath::Clamp(Amount,0.f,1.f));
}
