#include "FerrataCamalenoValleyCanopy.h"

#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/StaticMesh.h"
#include "GameFramework/Actor.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace FerrataCamalenoValleyCanopy
{
namespace
{
    bool ReadCanopyVector(const FJsonObject& Entry, const TCHAR* Key, FVector& Result)
    {
        const TArray<TSharedPtr<FJsonValue>>* Components = nullptr;
        if (!Entry.TryGetArrayField(Key, Components) || Components->Num() != 3) return false;
        for (int32 Index = 0; Index < 3; ++Index)
            if (!(*Components)[Index]->TryGetNumber(Result[Index]) || !FMath::IsFinite(Result[Index])) return false;
        return true;
    }
}

int32 Build(AActor& Owner, USceneComponent& Root, UStaticMesh& Tree, const FTransform& GeographyToSection)
{
    FString Source;
    TSharedPtr<FJsonObject> Data;
    if (!FFileHelper::LoadFileToString(Source, *(FPaths::ProjectContentDir() / TEXT("Geography/camaleno_valley_canopy.json")))
        || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Source), Data) || !Data.IsValid())
        return 0;

    double Version = 0;
    const TArray<TSharedPtr<FJsonValue>>* Sites = nullptr;
    if (!Data->TryGetNumberField(TEXT("schema_version"), Version) || Version != 1
        || !Data->TryGetArrayField(TEXT("trees"), Sites) || Sites->IsEmpty())
        return 0;

    TArray<FTransform> Instances;
    Instances.Reserve(Sites->Num());
    for (const TSharedPtr<FJsonValue>& Value : *Sites)
    {
        const TSharedPtr<FJsonObject>* Entry = nullptr;
        if (!Value->TryGetObject(Entry)) return 0;
        FVector Position, Scale;
        double Bearing = 0;
        if (!ReadCanopyVector(**Entry, TEXT("root_cm"), Position) || !ReadCanopyVector(**Entry, TEXT("scale"), Scale)
            || Scale.GetMin() <= 0.0 || !(*Entry)->TryGetNumberField(TEXT("bearing_degrees"), Bearing)
            || !FMath::IsFinite(Bearing))
            return 0;
        Instances.Emplace(GeographyToSection.TransformRotation(FRotator(0.0, Bearing, 0.0).Quaternion()),
            GeographyToSection.TransformPosition(Position), Scale);
    }

    auto* Canopy = NewObject<UHierarchicalInstancedStaticMeshComponent>(&Owner, TEXT("CamalenoValleyCanopy"));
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
