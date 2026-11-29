#include "FerrataScannedCliff.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Math/RotationMatrix.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Serialization/MemoryReader.h"
#if WITH_EDITOR
#include "StaticMeshCompiler.h"
#endif

namespace
{
constexpr double HandRockCellCm = 4.0;

FIntPoint HandRockCell(double Y, double Z)
{
    return {FMath::FloorToInt32(Y / HandRockCellCm), FMath::FloorToInt32(Z / HandRockCellCm)};
}
}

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
    if (Mesh != High) LoadHandRockSurface();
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

void AFerrataScannedCliff::LoadHandRockSurface()
{
    const FString Path = FPaths::ProjectContentDir() / TEXT("Geography/camaleno_hand_rock.bin");
    TArray<uint8> Data;
    if (!FFileHelper::LoadFileToArray(Data, *Path) || Data.Num() < 8)
    {
        UE_LOG(LogTemp, Warning, TEXT("Camaleno handhold scan patches are unavailable: %s"), *Path);
        return;
    }

    FMemoryReader Reader(Data, true);
    char Format[4];
    Reader.Serialize(Format, sizeof(Format));
    uint32 Count = 0;
    Reader << Count;
    constexpr int64 BytesPerTriangle = 9 * sizeof(float);
    if (FMemory::Memcmp(Format, "VFR1", sizeof(Format)) != 0 || Count == 0
        || static_cast<int64>(Count) * BytesPerTriangle != Reader.TotalSize() - Reader.Tell())
    {
        UE_LOG(LogTemp, Warning, TEXT("Camaleno handhold scan patch file is invalid: %s"), *Path);
        return;
    }

    HandRockTriangles.Reserve(Count);
    for (uint32 I = 0; I < Count; ++I)
    {
        FVector3f Corners[3];
        for (FVector3f& Corner : Corners)
        {
            float X, Y, Z;
            Reader << X << Y << Z;
            Corner = FVector3f(GetActorTransform().TransformPosition(FVector(X, -Y, Z)));
        }
        const FVector3f AB = Corners[1] - Corners[0], AC = Corners[2] - Corners[0];
        const double Area = static_cast<double>(AB.Y) * AC.Z - static_cast<double>(AB.Z) * AC.Y;
        if (!FMath::IsFinite(Area) || FMath::Abs(Area) < 1.e-7) continue;
        const int32 Index = HandRockTriangles.Add({Corners[0], AB, AC, 1.0 / Area});
        const FVector3f Min = Corners[0].ComponentMin(Corners[1]).ComponentMin(Corners[2]);
        const FVector3f Max = Corners[0].ComponentMax(Corners[1]).ComponentMax(Corners[2]);
        const FIntPoint First = HandRockCell(Min.Y, Min.Z), Last = HandRockCell(Max.Y, Max.Z);
        for (int32 Y = First.X; Y <= Last.X; ++Y)
            for (int32 Z = First.Y; Z <= Last.Y; ++Z)
                HandRockCells.FindOrAdd(FIntPoint(Y, Z)).Add(Index);
    }
    UE_LOG(LogTemp, Display, TEXT("Camaleno handhold surface: %d original scan triangles in %d cells"),
        HandRockTriangles.Num(), HandRockCells.Num());
}

bool AFerrataScannedCliff::SampleHandRockX(double Y, double Z, float& X) const
{
    const TArray<int32>* Cell = HandRockCells.Find(HandRockCell(Y, Z));
    if (!Cell) return false;
    double Nearest = TNumericLimits<double>::Max();
    for (const int32 Index : *Cell)
    {
        const FHandRockTriangle& T = HandRockTriangles[Index];
        const double Dy = Y - T.Origin.Y, Dz = Z - T.Origin.Z;
        const double U = (Dy * T.EdgeAC.Z - Dz * T.EdgeAC.Y) * T.InverseArea;
        const double V = (T.EdgeAB.Y * Dz - T.EdgeAB.Z * Dy) * T.InverseArea;
        if (U >= -1.e-6 && V >= -1.e-6 && U + V <= 1.000001)
            Nearest = FMath::Min(Nearest, T.Origin.X + U * T.EdgeAB.X + V * T.EdgeAC.X);
    }
    if (Nearest == TNumericLimits<double>::Max()) return false;
    X = static_cast<float>(Nearest);
    return true;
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
