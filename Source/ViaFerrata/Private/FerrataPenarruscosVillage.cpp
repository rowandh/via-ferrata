#include "FerrataPenarruscosVillage.h"

#include "Dom/JsonObject.h"
#include "GameFramework/Actor.h"
#include "Materials/MaterialInterface.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "ProceduralMeshComponent.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
    constexpr float Limewash = .15f;
    constexpr float Masonry = .32f;
    constexpr float ClayTile = .51f;
    constexpr float GreyTile = .66f;
    constexpr float PaleRoof = .81f;
    constexpr float Window = .96f;
    const FName VillageName(TEXT("PenarruscosVillage"));

    using FJsonRows = TArray<TSharedPtr<FJsonValue>>;

    bool ReadNumbers(const FJsonRows& Row, TArrayView<double> Values)
    {
        if (Row.Num() != Values.Num()) return false;
        for (int32 Index = 0; Index < Values.Num(); ++Index)
        {
            if (!Row[Index]->TryGetNumber(Values[Index]) || !FMath::IsFinite(Values[Index])) return false;
        }
        return true;
    }

    bool ReadRow(const TSharedPtr<FJsonValue>& Value, TArrayView<double> Values)
    {
        const FJsonRows* Row = nullptr;
        return Value->TryGetArray(Row) && ReadNumbers(*Row, Values);
    }

    bool ReadColor(const FJsonObject& Entry, const TCHAR* Key, FLinearColor& Color)
    {
        const FJsonRows* Row = nullptr;
        double RGB[3];
        if (!Entry.TryGetArrayField(Key, Row) || !ReadNumbers(*Row, RGB)) return false;
        for (const double Value : RGB)
            if (Value < 0 || Value > 255 || Value != FMath::FloorToDouble(Value)) return false;
        Color = FLinearColor::FromSRGBColor(FColor(static_cast<uint8>(RGB[0]),
            static_cast<uint8>(RGB[1]), static_cast<uint8>(RGB[2])));
        return true;
    }

    FLinearColor Surface(FLinearColor Color, float Kind)
    {
        Color.A = Kind;
        return Color;
    }

    struct FVillageMesh
    {
        TArray<FVector> Vertices, Normals;
        TArray<int32> Triangles;
        TArray<FVector2D> UV;
        TArray<FLinearColor> Colors;
        const FTransform& Transform;

        explicit FVillageMesh(const FTransform& InTransform) : Transform(InTransform) {}

        void Triangle(const FVector& A, const FVector& B, const FVector& C, const FVector& U,
            const FVector& V, const FLinearColor& Color)
        {
            const FVector NA = Transform.TransformPosition(A);
            const FVector NB = Transform.TransformPosition(B);
            const FVector NC = Transform.TransformPosition(C);
            const FVector Normal = FVector::CrossProduct(NC - NA, NB - NA).GetSafeNormal();
            if (Normal.IsNearlyZero()) return;
            const int32 First = Vertices.Num();
            Vertices.Append({NA, NB, NC});
            Normals.Append({Normal, Normal, Normal});
            Triangles.Append({First, First + 1, First + 2});
            for (const FVector Point : {A, B, C})
            {
                UV.Emplace(FVector::DotProduct(Point, U), FVector::DotProduct(Point, V));
                Colors.Add(Color);
            }
        }

        void Face(const FVector& A, const FVector& B, const FVector& C, const FVector& D,
            const FVector& U, const FVector& V, const FVector& Out, const FLinearColor& Color)
        {
            if (FVector::DotProduct(FVector::CrossProduct(C - A, B - A), Out) > 0.0)
            {
                Triangle(A, B, C, U, V, Color);
                Triangle(A, C, D, U, V, Color);
                return;
            }
            Triangle(A, C, B, U, V, Color);
            Triangle(A, D, C, U, V, Color);
        }
    };

    bool AddTriangles(FVillageMesh& Mesh, const FJsonRows& Faces, const TArray<FVector>& Vertices,
        const FVector& Principal, bool bRoof, const FLinearColor& Color)
    {
        if (Faces.IsEmpty()) return false;
        for (const TSharedPtr<FJsonValue>& Face : Faces)
        {
            double Indices[3];
            if (!ReadRow(Face, Indices)) return false;
            for (const double Index : Indices)
                if (Index < 0 || Index >= Vertices.Num() || Index != FMath::FloorToDouble(Index)) return false;
            const FVector& A = Vertices[static_cast<int32>(Indices[0])];
            const FVector& B = Vertices[static_cast<int32>(Indices[1])];
            const FVector& C = Vertices[static_cast<int32>(Indices[2])];
            const FVector N = FVector::CrossProduct(C - A, B - A).GetSafeNormal();
            if (N.IsNearlyZero() || (bRoof && N.Z <= 0.0)) return false;
            const FVector U = bRoof ? FVector::VectorPlaneProject(Principal, N).GetSafeNormal()
                : FVector::CrossProduct(FVector::UpVector, N).GetSafeNormal();
            const FVector V = bRoof ? FVector::CrossProduct(N, U).GetSafeNormal() : FVector::UpVector;
            Mesh.Triangle(A, B, C, U, V, Color);
        }
        return true;
    }

    void FacadePanel(FVillageMesh& Mesh, const FVector& Center, const FVector& Tangent,
        const FVector& Normal, double HalfWidth, double HalfHeight, const FLinearColor& Color)
    {
        const FVector W = Tangent * HalfWidth, H = FVector::UpVector * HalfHeight;
        Mesh.Face(Center - W - H, Center + W - H, Center + W + H, Center - W + H,
            Tangent, FVector::UpVector, Normal, Color);
    }

    void AddFacade(FVillageMesh& Mesh, const TArray<FVector>& Feet, double Eave, bool bApartments,
        const FLinearColor& Wall, FRandomStream& Detail)
    {
        const FLinearColor Trim = Surface(FLinearColor::LerpUsingHSV(Wall, FLinearColor(.62f,.59f,.52f),.36f), Limewash);
        const FLinearColor Plinth = Surface(FLinearColor(.167f,.153f,.128f), Masonry);
        const FLinearColor PaleCap = Surface(FLinearColor(.41f,.408f,.385f), PaleRoof);
        for (int32 Index = 0; Index < Feet.Num(); ++Index)
        {
            const FVector& A = Feet[Index];
            const FVector& B = Feet[(Index + 1) % Feet.Num()];
            const double Width = FVector::Dist2D(A, B);
            if (Width < 85.0) continue;
            const FVector U = (B - A).GetSafeNormal2D();
            const FVector Normal(U.Y, -U.X, 0);
            const FVector EdgeA = A + Normal * 1.65, EdgeB = B + Normal * 1.65;
            const double PlinthTopA = FMath::Min(A.Z + 105.0, Eave - 32.0);
            const double PlinthTopB = FMath::Min(B.Z + 105.0, Eave - 32.0);
            if (PlinthTopA > A.Z && PlinthTopB > B.Z)
                Mesh.Face(EdgeA, EdgeB, FVector(EdgeB.X,EdgeB.Y,PlinthTopB),
                    FVector(EdgeA.X,EdgeA.Y,PlinthTopA), U, FVector::UpVector, Normal, Plinth);

            const FVector Middle = (A + B) * .5;
            if (bApartments)
            {
                // A narrow coping makes the pale roof edge read against the face below the route.
                const FVector P(A.X, A.Y, Eave + 6), Q(B.X, B.Y, Eave + 6);
                const FVector Lift(0, 0, 24), Thickness = Normal * 12;
                Mesh.Face(P + Thickness, Q + Thickness, Q + Thickness + Lift,
                    P + Thickness + Lift, U, FVector::UpVector, Normal, Trim);
                Mesh.Face(P + Thickness + Lift, Q + Thickness + Lift, Q - Thickness + Lift,
                    P - Thickness + Lift, U, Normal, FVector::UpVector, PaleCap);
                Mesh.Face(Q - Thickness, P - Thickness, P - Thickness + Lift,
                    Q - Thickness + Lift, U, FVector::UpVector, -Normal, Trim);
            }

            if (Width < 224.0 || Eave - Middle.Z < 258.0) continue;
            const int32 Bays = FMath::Clamp(FMath::RoundToInt(Width / (bApartments ? 322.0 : 282.0)), 1, 16);
            for (int32 Bay = 0; Bay < Bays; ++Bay)
            {
                const double Along = (Bay + .5) / Bays;
                const FVector Foot = FMath::Lerp(A,B,Along);
                const double HalfWidth = FMath::Clamp(Width / Bays * .19, 33.0, bApartments ? 64.0 : 54.0);
                const double HalfHeight = bApartments ? 63.0 : 57.0;
                const double FloorHeight = bApartments ? 304.0 : 278.0;
                for (double Z = Eave - 141.0; Z > Foot.Z + 164.0; Z -= FloorHeight)
                {
                    const FVector WindowCenter(Foot.X, Foot.Y, Z);
                    const bool bShutter = Detail.FRand() < .36f;
                    const float Tint = Detail.FRandRange(.78f,1.22f);
                    const FLinearColor Glass = Surface(FLinearColor(.033f*Tint,.043f*Tint,.044f*Tint), Window);
                    FacadePanel(Mesh, WindowCenter + Normal*2.3, U,Normal, HalfWidth+8,HalfHeight+10,Trim);
                    FacadePanel(Mesh, WindowCenter + Normal*3.6, U,Normal, HalfWidth,HalfHeight,Glass);
                    FacadePanel(Mesh, WindowCenter + Normal*4.7, U,Normal, 2.4,HalfHeight,Trim);
                    FacadePanel(Mesh, WindowCenter - FVector(0,0,HalfHeight+7) + Normal*5.3,
                        U,Normal, HalfWidth+11, 4.2,Trim);
                    if (bShutter)
                    {
                        const FLinearColor Timber = Surface(FLinearColor(.123f,.107f,.079f), Masonry);
                        FacadePanel(Mesh, WindowCenter - U*(HalfWidth*.51) + Normal*5.5,
                            U,Normal, HalfWidth*.43,HalfHeight*.89,Timber);
                    }
                }
            }
        }
    }

    bool AddBuilding(FVillageMesh& Mesh, const FJsonObject& Entry, FRandomStream& Detail)
    {
        FLinearColor Wall, Roof;
        FString Role, RoofMaterial;
        double Eave;
        if (!ReadColor(Entry, TEXT("wall_srgb"), Wall) || !ReadColor(Entry, TEXT("roof_srgb"), Roof) ||
            !Entry.TryGetStringField(TEXT("role"), Role) || !Entry.TryGetStringField(TEXT("roof_material"), RoofMaterial) ||
            !Entry.TryGetNumberField(TEXT("eave_z_cm"), Eave) || !FMath::IsFinite(Eave)) return false;
        const FJsonRows *Positions = nullptr, *Walls = nullptr, *Roofs = nullptr, *Outline = nullptr, *Foot = nullptr;
        if (!Entry.TryGetArrayField(TEXT("vertices_cm"), Positions) ||
            !Entry.TryGetArrayField(TEXT("wall_triangles"), Walls) ||
            !Entry.TryGetArrayField(TEXT("roof_triangles"), Roofs) ||
            !Entry.TryGetArrayField(TEXT("footprint_xy_cm"), Outline) ||
            !Entry.TryGetArrayField(TEXT("floor_z_cm"), Foot) ||
            Outline->Num() < 3 || Outline->Num() != Foot->Num()) return false;
        TArray<FVector> Points, Feet;
        Points.Reserve(Positions->Num());
        Feet.Reserve(Outline->Num());
        for (const TSharedPtr<FJsonValue>& Position : *Positions)
        {
            double P[3];
            if (!ReadRow(Position, P)) return false;
            Points.Emplace(P[0], P[1], P[2]);
        }
        for (int32 Index = 0; Index < Outline->Num(); ++Index)
        {
            double P[2], Z;
            if (!ReadRow((*Outline)[Index], P) || !(*Foot)[Index]->TryGetNumber(Z) || !FMath::IsFinite(Z)) return false;
            Feet.Emplace(P[0], P[1], Z);
        }
        FVector Principal = FVector::ForwardVector;
        double Longest = 0.0;
        for (int32 Index = 0; Index < Feet.Num(); ++Index)
        {
            const FVector Span = Feet[(Index + 1) % Feet.Num()] - Feet[Index];
            if (Span.SizeSquared2D() <= Longest) continue;
            Principal = Span.GetSafeNormal2D();
            Longest = Span.SizeSquared2D();
        }
        const bool bApartments = Role == TEXT("apartment_cluster");
        const float RoofClass = RoofMaterial == TEXT("light_parapet") ? PaleRoof
            : RoofMaterial == TEXT("clay_tile") ? ClayTile : GreyTile;
        if (!AddTriangles(Mesh,*Walls,Points,Principal,false,Surface(Wall,Limewash)) ||
            !AddTriangles(Mesh,*Roofs,Points,Principal,true,Surface(Roof,RoofClass))) return false;
        AddFacade(Mesh,Feet,Eave,bApartments,Wall,Detail);
        return true;
    }
}

bool FerrataPenarruscosVillage::Build(AActor& Owner, USceneComponent& Parent, const FBuildConfig& Config)
{
    if (FPaths::GetCleanFilename(Config.Filename) != Config.Filename || !Config.GeographyToSection.IsValid()) return false;
    FString Source;
    const FString Path = FPaths::ProjectContentDir() / TEXT("Geography") / Config.Filename;
    TSharedPtr<FJsonObject> Data;
    if (!FFileHelper::LoadFileToString(Source, *Path) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Source), Data) || !Data.IsValid())
    {
        UE_LOG(LogTemp, Error, TEXT("Peñarruscos village could not read %s"), *Path);
        return false;
    }
    FString Terrain, Units;
    const FJsonRows* Buildings = nullptr;
    if (!Data->TryGetStringField(TEXT("source_terrain_sha1"), Terrain) ||
        !Terrain.Equals(Config.ExpectedTerrainSHA1, ESearchCase::IgnoreCase) ||
        !Data->TryGetStringField(TEXT("position_units"), Units) || Units != TEXT("centimeters") ||
        !Data->TryGetArrayField(TEXT("buildings"), Buildings) || Buildings->IsEmpty())
    {
        UE_LOG(LogTemp, Error, TEXT("Peñarruscos village footprint is incompatible with its terrain"));
        return false;
    }
    FVillageMesh Mesh(Config.GeographyToSection);
    FRandomStream Detail(620116);
    for (const TSharedPtr<FJsonValue>& Entry : *Buildings)
    {
        const TSharedPtr<FJsonObject> Value = Entry->AsObject();
        if (Value.IsValid() && AddBuilding(Mesh,*Value,Detail)) continue;
        UE_LOG(LogTemp, Error, TEXT("Invalid Peñarruscos building volume in %s"), *Config.Filename);
        return false;
    }
    UMaterialInterface* Material = LoadObject<UMaterialInterface>(nullptr,
        TEXT("/Game/Penarruscos/Materials/M_PenarruscosVillage.M_PenarruscosVillage"));
    if (!Material)
    {
        UE_LOG(LogTemp, Error, TEXT("Peñarruscos village material unavailable"));
        return false;
    }
    auto* Surface = NewObject<UProceduralMeshComponent>(&Owner,VillageName);
    Surface->SetupAttachment(&Parent);
    Surface->SetMobility(EComponentMobility::Static);
    Surface->SetMaterial(0, Material);
    Surface->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Surface->RegisterComponent();
    Owner.AddInstanceComponent(Surface);
    Surface->CreateMeshSection_LinearColor(0,Mesh.Vertices,Mesh.Triangles,Mesh.Normals,Mesh.UV,Mesh.Colors,{},false);
    UE_LOG(LogTemp, Display, TEXT("Peñarruscos village: %d terrain-fitted buildings, %d exterior triangles"),
        Buildings->Num(), Mesh.Triangles.Num() / 3);
    return true;
}
