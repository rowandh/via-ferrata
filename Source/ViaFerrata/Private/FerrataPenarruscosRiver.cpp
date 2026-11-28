#include "FerrataPenarruscosRiver.h"

#include "Dom/JsonObject.h"
#include "FerrataCoordinates.h"
#include "FerrataPenarruscosRiverGeometry.h"
#include "GameFramework/Actor.h"
#include "Materials/MaterialInterface.h"
#include "Misc/FileHelper.h"
#include "ProceduralMeshComponent.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace PenarruscosRiverMesh
{
    namespace Layout = vf::penarruscos::river;
    using FJsonValues = TArray<TSharedPtr<FJsonValue>>;

    bool ReadPosition(const FJsonValues& Value, vf::Vec3& Out)
    {
        return Value.Num() == 2 && Value[0].IsValid() && Value[1].IsValid()
            && Value[0]->Type == EJson::Number && Value[1]->Type == EJson::Number
            && Value[0]->TryGetNumber(Out.x) && Value[1]->TryGetNumber(Out.y);
    }

    bool ReadChannel(const FString& Path, const FString& TerrainSha1, std::vector<Layout::Row>& Rows)
    {
        FString Source;
        TSharedPtr<FJsonObject> Object;
        if (!FFileHelper::LoadFileToString(Source, *Path) || Source.Len() > 1250000 ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Source), Object) || !Object.IsValid())
            return false;

        int32 Version = 0;
        FString PairedHash, Order;
        const FJsonValues* Coordinates = nullptr;
        const FJsonValues* Values = nullptr;
        if (!Object->TryGetNumberField(TEXT("schema_version"), Version) || Version != 1
            || !Object->TryGetStringField(TEXT("terrain_sha1"), PairedHash) || PairedHash.Len() != 40
            || !PairedHash.Equals(TerrainSha1, ESearchCase::IgnoreCase)
            || !Object->TryGetStringField(TEXT("row_order"), Order) || Order != TEXT("downstream_to_upstream")
            || !Object->TryGetArrayField(TEXT("axes_cm"), Coordinates) || Coordinates->Num() != 3
            || !Object->TryGetArrayField(TEXT("rows"), Values) || Values->Num() < 2
            || static_cast<std::size_t>(Values->Num()) > Layout::MaxRows)
            return false;
        const TCHAR* Names[] = {TEXT("east"), TEXT("south"), TEXT("up")};
        for (int32 Axis = 0; Axis < 3; ++Axis)
        {
            const auto& Coordinate = (*Coordinates)[Axis];
            FString Direction;
            if (!Coordinate.IsValid() || !Coordinate->TryGetString(Direction) || Direction != Names[Axis])
                return false;
        }

        Rows.reserve(Values->Num());
        for (const auto& Value : *Values)
        {
            const TSharedPtr<FJsonObject>* ObjectRow = nullptr;
            const FJsonValues* Center = nullptr;
            const FJsonValues* Edges = nullptr;
            const FJsonValues* Negative = nullptr;
            const FJsonValues* Positive = nullptr;
            Layout::Row Row{};
            if (!Value.IsValid() || !Value->TryGetObject(ObjectRow) || !ObjectRow->IsValid()
                || !(*ObjectRow)->TryGetArrayField(TEXT("center_xy_cm"), Center) || !ReadPosition(*Center, Row.center)
                || !(*ObjectRow)->TryGetArrayField(TEXT("edges_xy_cm"), Edges) || Edges->Num() != 2
                || !(*Edges)[0].IsValid() || !(*Edges)[1].IsValid()
                || !(*Edges)[0]->TryGetArray(Negative) || !(*Edges)[1]->TryGetArray(Positive)
                || !ReadPosition(*Negative, Row.edge[0]) || !ReadPosition(*Positive, Row.edge[1])
                || !(*ObjectRow)->TryGetNumberField(TEXT("z_cm"), Row.center.z)
                || !(*ObjectRow)->TryGetNumberField(TEXT("distance_upstream_cm"), Row.upstream_cm))
                return false;
            Row.edge[0].z = Row.edge[1].z = Row.center.z;
            Rows.push_back(Row);
        }
        return true;
    }

    bool AgainstGround(const Layout::Mesh& Mesh, FerrataPenarruscosRiver::FGroundHeight SampleGroundZ)
    {
        for (const auto& Vertex : Mesh.vertices)
        {
            const vf::Vec3& P = Vertex.position;
            const double Ground = SampleGroundZ(P.x, P.y);
            if (!FMath::IsFinite(Ground) || FMath::Abs(Ground) >= 10000000.0 || Ground > P.z + 1.0)
                return false;
        }
        return true;
    }
}

bool FerrataPenarruscosRiver::Build(AActor& Owner, const FString& ChannelFile, const FString& TerrainSha1,
    FGroundHeight SampleGroundZ)
{
    using namespace PenarruscosRiverMesh;
    auto* Parent = Owner.GetRootComponent();
    auto* Material = LoadObject<UMaterialInterface>(nullptr,
        TEXT("/Game/Sorrosal/Materials/M_SorrosalWaterSurface.M_SorrosalWaterSurface"));
    if (!Parent || !Material)
    {
        UE_LOG(LogTemp, Error, TEXT("Penarruscos Deva is missing its environment root or single-layer water material"));
        return false;
    }
    std::vector<Layout::Row> Profile;
    Layout::Mesh Mesh;
    if (!ReadChannel(ChannelFile, TerrainSha1, Profile) || !Layout::build_mesh(Profile, Mesh))
    {
        UE_LOG(LogTemp, Error, TEXT("Invalid Penarruscos Deva channel or candidate terrain pairing: %s"), *ChannelFile);
        return false;
    }
    if (!AgainstGround(Mesh, SampleGroundZ))
    {
        UE_LOG(LogTemp, Error, TEXT("Penarruscos Deva intersects its fitted ground: %s"), *ChannelFile);
        return false;
    }

    TArray<FVector> Positions, Normals;
    TArray<FVector2D> UV;
    TArray<FLinearColor> Colors;
    TArray<FProcMeshTangent> Tangents;
    TArray<int32> Triangles;
    const auto Count = static_cast<int32>(Mesh.vertices.size());
    Positions.Reserve(Count);
    Normals.Reserve(Count);
    UV.Reserve(Count);
    Colors.Reserve(Count);
    Tangents.Reserve(Count);
    for (const auto& Vertex : Mesh.vertices)
    {
        Positions.Add(ToUnrealVector(Vertex.position));
        Normals.Add(ToUnrealVector(Vertex.normal));
        UV.Emplace(Vertex.transverse_uv, Vertex.downstream_uv);
        Colors.Emplace(1.f, static_cast<float>(Vertex.bank_mask), 0.f, 1.f);
        Tangents.Emplace(ToUnrealVector(Vertex.across), true);
    }
    Triangles.Append(Mesh.triangles.data(), static_cast<int32>(Mesh.triangles.size()));

    auto* Surface = NewObject<UProceduralMeshComponent>(&Owner, TEXT("PenarruscosDevaSurface"));
    Surface->SetupAttachment(Parent);
    Surface->SetCanEverAffectNavigation(false);
    Surface->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Surface->SetCollisionResponseToAllChannels(ECR_Ignore);
    Surface->SetGenerateOverlapEvents(false);
    Surface->SetCastShadow(false);
    Surface->bUseComplexAsSimpleCollision = false;
    Surface->SetMaterial(0, Material);
    Owner.AddInstanceComponent(Surface);
    Surface->RegisterComponent();
    Surface->CreateMeshSection_LinearColor(0, Positions, Triangles, Normals, UV, Colors, Tangents, false);
    UE_LOG(LogTemp, Display, TEXT("Penarruscos Deva: %d river rows, %d rendered triangles"),
        static_cast<int32>(Profile.size()), Triangles.Num() / 3);
    return Surface->GetNumSections() == 1;
}
