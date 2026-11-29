#include "FerrataEnvironment.h"
#include "ClimbSimulation.h"
#include "FerrataCamalenoCanopy.h"
#include "FerrataCamalenoCliffToe.h"
#include "FerrataCamalenoDressing.h"
#include "FerrataCamalenoFieldBoundary.h"
#include "FerrataCamalenoPastureDressing.h"
#include "FerrataCamalenoRidge.h"
#include "FerrataCamalenoRoad.h"
#include "FerrataCamalenoValleyCanopy.h"
#include "FerrataCoordinates.h"
#include "FerrataHardwarePlacement.h"
#include "FerrataPandillo.h"
#include "FerrataPenarruscos.h"
#include "FerrataPenarruscosLayout.h"
#include "FerrataPenarruscosRiver.h"
#include "FerrataPenarruscosVillage.h"
#include "FerrataProgress.h"
#include "FerrataSorrosal.h"
#include "FerrataSorrosalLayout.h"
#include "FerrataSorrosalTerrain.h"
#include "FerrataSorrosalWater.h"
#include "FerrataSocueva.h"
#include "FerrataSocuevaChapel.h"
#include "FerrataSocuevaLayout.h"
#include "FerrataValdeon.h"
#include "FerrataValdeonLayout.h"
#include "FerrataValdeonTerrain.h"
#include "FerrataScannedCliff.h"
#include "TerrainCut.h"
#include "Algo/BinarySearch.h"
#include "EngineUtils.h"
#include "Dom/JsonObject.h"
#include "Misc/FileHelper.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

#include "Camera/PlayerCameraManager.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PostProcessComponent.h"
#include "Components/SceneComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/VolumetricCloudComponent.h"
#include "GameFramework/Pawn.h"
#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "ProceduralMeshComponent.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
    constexpr double StartingLedgeMinX = -220.0;
    constexpr double StartingLedgeMaxX = 70.0;
    constexpr double StartingLedgeHalfWidth = 220.0;
    constexpr double StartingLedgeHeight = -150.0;
    constexpr int32 StartingGroundSide = 81;
    constexpr float ClearCloudBaseKm = 1.1f;
    const FName CloudCoverageParameter(TEXT("Cloud_GlobalCoverage"));
    const FName CloudDensityParameter(TEXT("Cloud_GlobalDensity"));

    FVector2D ImageryUV(double Longitude, double Latitude, const FVector4& Bounds)
    {
        return FVector2D((Longitude - Bounds.X) / (Bounds.Z - Bounds.X),
                         (Bounds.W - Latitude) / (Bounds.W - Bounds.Y));
    }

    bool ReadDetailImageryBounds(const FJsonObject& Data, const FVector4& Region, FVector4& Detail)
    {
        const TSharedPtr<FJsonObject>* Imagery = nullptr;
        const TArray<TSharedPtr<FJsonValue>>* Bounds = nullptr;
        if (!Data.TryGetObjectField(TEXT("imagery_bounds_crs84"), Imagery) || !Imagery->IsValid() ||
            !(*Imagery)->TryGetArrayField(TEXT("near"), Bounds) || Bounds->Num() != 4)
            return false;
        for (int32 I = 0; I < 4; ++I)
            if (!(*Bounds)[I]->TryGetNumber(Detail[I]) || !FMath::IsFinite(Detail[I])) return false;
        return Region.X <= Detail.X && Detail.X < Detail.Z && Detail.Z <= Region.Z &&
               Region.Y <= Detail.Y && Detail.Y < Detail.W && Detail.W <= Region.W;
    }

    float Noise(float X, float Y, int32 Seed)
    {
        return FMath::PerlinNoise2D(FVector2D(X + Seed * 0.017, Y - Seed * 0.023));
    }

    bool ReadTransitionCut(const FString& TerrainPath, const FTransform& GeographyToSection, vf::CutRectangle& Rect)
    {
        FString Source;
        TSharedPtr<FJsonObject> Data;
        if (!FFileHelper::LoadFileToString(Source, *(FPaths::ProjectContentDir()/TEXT("Geography/upper_section_rock_footprint.json"))) ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Source),Data) || !Data.IsValid()) return false;
        double Schema=0, TerrainSchema=0, Yaw=0;
        FString ExpectedHash;
        const TArray<TSharedPtr<FJsonValue>> *Bounds=nullptr, *Translation=nullptr;
        if (!Data->TryGetNumberField(TEXT("schema_version"),Schema) || Schema!=1 ||
            !Data->TryGetNumberField(TEXT("source_terrain_schema_version"),TerrainSchema) || TerrainSchema!=2 ||
            !Data->TryGetStringField(TEXT("source_terrain_sha1"),ExpectedHash) ||
            !Data->TryGetArrayField(TEXT("rectangle_xy_cm"),Bounds) || Bounds->Num()!=4 ||
            !Data->TryGetArrayField(TEXT("section_to_geography_translation_cm"),Translation) || Translation->Num()!=3 ||
            !Data->TryGetNumberField(TEXT("section_to_geography_yaw_degrees"),Yaw) || !FMath::IsFinite(Yaw)) return false;
        double B[4], P[3];
        for (int32 I=0; I<4; ++I)
            if (!(*Bounds)[I]->TryGetNumber(B[I]) || !FMath::IsFinite(B[I]) || FMath::Abs(B[I])>10000) return false;
        for (int32 I=0; I<3; ++I)
            if (!(*Translation)[I]->TryGetNumber(P[I]) || !FMath::IsFinite(P[I])) return false;
        if (!(B[0]<B[2] && B[1]<B[3])) return false;
        const FTransform Recorded(FRotator(0,Yaw,0),FVector(P[0],P[1],P[2]));
        if (!Recorded.Inverse().Equals(GeographyToSection,1.e-5)) return false;
        TArray<uint8> Bytes;
        if (!FFileHelper::LoadFileToArray(Bytes,*TerrainPath)) return false;
        FSHAHash ActualHash;
        FSHA1::HashBuffer(Bytes.GetData(),Bytes.Num(),ActualHash.Hash);
        if (!ActualHash.ToString().Equals(ExpectedHash,ESearchCase::IgnoreCase)) return false;
        Rect={B[0],B[1],B[2],B[3]};
        return true;
    }

    struct FSurface
    {
        TArray<FVector> Vertices;
        TArray<int32> Triangles;
        TArray<FVector2D> UV;
        TArray<FVector2D> LocalUV;
        TArray<FVector2D> NearUV;
        TArray<FLinearColor> Colors;
        TArray<FVector> PreservedNormals;
        TArray<FProcMeshTangent> PreservedTangents;

        void BuildBasis(TArray<FVector>& Normals, TArray<FProcMeshTangent>& Tangents) const
        {
            // The generated grids already share vertices; avoid the library's quadratic overlap search.
            TArray<FVector> TangentX, TangentY;
            Normals.Init(FVector::ZeroVector, Vertices.Num());
            TangentX.Init(FVector::ZeroVector, Vertices.Num());
            TangentY.Init(FVector::ZeroVector, Vertices.Num());
            for (int32 I = 0; I < Triangles.Num(); I += 3)
            {
                const int32 A = Triangles[I], B = Triangles[I+1], C = Triangles[I+2];
                const FVector AB = Vertices[B] - Vertices[A], AC = Vertices[C] - Vertices[A];
                const FVector N = FVector::CrossProduct(AC, AB);
                const FVector2D U = UV[B] - UV[A], V = UV[C] - UV[A];
                const double Determinant = U.X * V.Y - V.X * U.Y;
                const FVector TX = FMath::Abs(Determinant) > 1.e-10 ? (AB * V.Y - AC * U.Y) / Determinant : AB;
                const FVector TY = FMath::Abs(Determinant) > 1.e-10 ? (AC * U.X - AB * V.X) / Determinant : AC;
                for (int32 Index : {A, B, C})
                {
                    Normals[Index] += N;
                    TangentX[Index] += TX;
                    TangentY[Index] += TY;
                }
            }
            Tangents.Reset();
            Tangents.Reserve(Vertices.Num());
            for (int32 I = 0; I < Vertices.Num(); ++I)
            {
                Normals[I] = Normals[I].GetSafeNormal();
                const FVector TX = (TangentX[I] - Normals[I] * FVector::DotProduct(Normals[I], TangentX[I])).GetSafeNormal();
                Tangents.Add(FProcMeshTangent(TX, FVector::DotProduct(FVector::CrossProduct(Normals[I], TX), TangentY[I]) < 0));
            }
        }

        void Finish(UProceduralMeshComponent* Mesh, bool bCollision, int32 SectionIndex = 0,
                    const TArray<int32>* SectionTriangles = nullptr)
        {
            for (const FVector& Vertex : Vertices)
                if (!ensureMsgf(!Vertex.ContainsNaN(), TEXT("Non-finite vertex in %s"), *Mesh->GetName())) return;
            TArray<FVector> Normals;
            TArray<FProcMeshTangent> Tangents;
            if (PreservedNormals.Num() == Vertices.Num() && PreservedTangents.Num() == Vertices.Num())
            {
                Normals=MoveTemp(PreservedNormals);
                Tangents=MoveTemp(PreservedTangents);
            }
            else BuildBasis(Normals,Tangents);
            Mesh->CreateMeshSection_LinearColor(SectionIndex, Vertices, SectionTriangles ? *SectionTriangles : Triangles,
                Normals, UV, LocalUV, NearUV, {}, Colors, Tangents, bCollision);
        }

        void CutRectangle(const vf::CutRectangle& Rect)
        {
            // Preserve the original shading outside the hole, including at new clipped vertices.
            BuildBasis(PreservedNormals,PreservedTangents);
            TArray<int32> Retained;
            Retained.Reserve(Triangles.Num());
            int32 Affected=0, AddedVertices=0;
            double RemovedArea=0;
            for (int32 T=0; T<Triangles.Num(); T+=3)
            {
                const int32 Ids[]={Triangles[T],Triangles[T+1],Triangles[T+2]};
                const FVector P[]={Vertices[Ids[0]],Vertices[Ids[1]],Vertices[Ids[2]]};
                if (FMath::Max3(P[0].X,P[1].X,P[2].X)<=Rect.minX || FMath::Min3(P[0].X,P[1].X,P[2].X)>=Rect.maxX ||
                    FMath::Max3(P[0].Y,P[1].Y,P[2].Y)<=Rect.minY || FMath::Min3(P[0].Y,P[1].Y,P[2].Y)>=Rect.maxY)
                { Retained.Append({Ids[0],Ids[1],Ids[2]}); continue; }
                vf::CutTriangle Input;
                for (int32 I=0; I<3; ++I)
                { Input[I].x=P[I].X; Input[I].y=P[I].Y; Input[I].bary[I]=1; }
                const auto Fragments=vf::SubtractRectangle(Input,Rect);
                RemovedArea+=FMath::Abs(vf::CutAreaTwice(Input))*0.5;
                ++Affected;
                for (const auto& Triangle:Fragments)
                {
                    RemovedArea-=FMath::Abs(vf::CutAreaTwice(Triangle))*0.5;
                    for (const auto& Point:Triangle)
                    {
                        FVector Position=FVector::ZeroVector, Normal=FVector::ZeroVector, Tangent=FVector::ZeroVector;
                        FVector2D Tex=FVector2D::ZeroVector, Local=FVector2D::ZeroVector, Near=FVector2D::ZeroVector;
                        for (int32 I=0; I<3; ++I)
                        {
                            const double W=Point.bary[I]; const int32 Index=Ids[I];
                            Position+=P[I]*W; Normal+=PreservedNormals[Index]*W;
                            Tangent+=PreservedTangents[Index].TangentX*W;
                            Tex+=UV[Index]*W; Local+=LocalUV[Index]*W; Near+=NearUV[Index]*W;
                        }
                        Normal.Normalize();
                        Tangent=(Tangent-Normal*FVector::DotProduct(Normal,Tangent)).GetSafeNormal();
                        Retained.Add(Vertices.Add(Position));
                        UV.Add(Tex); LocalUV.Add(Local); NearUV.Add(Near);
                        PreservedNormals.Add(Normal);
                        PreservedTangents.Add(FProcMeshTangent(Tangent,PreservedTangents[Ids[0]].bFlipTangentY));
                        ++AddedVertices;
                    }
                }
            }
            Triangles=MoveTemp(Retained);
            UE_LOG(LogTemp,Display,TEXT("Upper rock terrain cut: %d intersecting triangles, %d boundary vertices, %.3fm2 removed"),Affected,AddedVertices,RemovedArea/10000);
            ensureMsgf(FMath::Abs(RemovedArea-(Rect.maxX-Rect.minX)*(Rect.maxY-Rect.minY))<0.1,TEXT("Terrain cut area differs from covered rock footprint"));
        }

        void Quad(int32 A, int32 B, int32 C, int32 D)
        {
            // UE's clockwise front faces and tangent builder use the reverse of the usual edge cross product.
            Triangles.Append({A, C, B, A, D, C});
        }
    };

    FSurface BuildStartingGround(const FSurface& Terrain, int32 Width, int32 Height)
    {
        constexpr double MinX = -640.0;
        constexpr double MinY = -600.0;
        constexpr double Step = 15.0;
        constexpr int32 Side = StartingGroundSide;
        constexpr double TransitionWidth = 125.0;
        FSurface Ground;
        const auto& Vertices = Terrain.Vertices;
        if (MinX < Vertices[0].X || MinX + (Side - 1) * Step > Vertices[Width - 1].X ||
            MinY < Vertices[0].Y || MinY + (Side - 1) * Step > Vertices.Last().Y)
            return Ground;

        TArray<double> East, South;
        for (int32 Col = 0; Col < Width; ++Col) East.Add(Vertices[Col].X);
        for (int32 Row = 0; Row < Height; ++Row) South.Add(Vertices[Row * Width].Y);
        for (int32 Row = 0; Row < Side; ++Row)
        {
            const double Y = MinY + Row * Step;
            const int32 CellRow = FMath::Min(Algo::UpperBound(South, Y) - 1, Height - 2);
            for (int32 Col = 0; Col < Side; ++Col)
            {
                const double X = MinX + Col * Step;
                const int32 CellCol = FMath::Min(Algo::UpperBound(East, X) - 1, Width - 2);
                const int32 A = CellRow * Width + CellCol;
                const int32 C = A + Width + 1;
                const double U = (X - Vertices[A].X) / (Vertices[C].X - Vertices[A].X);
                const double V = (Y - Vertices[A].Y) / (Vertices[C].Y - Vertices[A].Y);
                const int32 B = A + (U >= V ? 1 : Width);
                const double First = 1.0 - FMath::Max(U, V);
                const double Middle = FMath::Abs(U - V);
                const double Last = FMath::Min(U, V);
                const double HeightCm = Vertices[A].Z * First + Vertices[B].Z * Middle + Vertices[C].Z * Last;
                const auto SampleUV = [&](const TArray<FVector2D>& UV) { return UV[A] * First + UV[B] * Middle + UV[C] * Last; };

                const double OutsideX = FMath::Max(0.0, FMath::Max(StartingLedgeMinX - X, X - StartingLedgeMaxX));
                const double OutsideY = FMath::Max(0.0, FMath::Abs(Y) - StartingLedgeHalfWidth);
                const double Outside = FVector2D(OutsideX, OutsideY).Size();
                const double Lift = FMath::Max(StartingLedgeHeight - HeightCm, 0.0) *
                    (1.0 - FMath::SmoothStep(0.0, TransitionWidth, Outside));
                // Keep the foreground ground surface visible wherever it meets the unchanged DEM.
                Ground.Vertices.Add(FVector(X, Y, HeightCm + Lift + 0.4));
                Ground.UV.Add(SampleUV(Terrain.UV));
                Ground.LocalUV.Add(SampleUV(Terrain.LocalUV));
                Ground.NearUV.Add(SampleUV(Terrain.NearUV));
                const double Distance = FVector2D(X + 35.0, Y).Size();
                const float SoilCoverage = static_cast<float>(1.0 - FMath::SmoothStep(360.0, 555.0, Distance));
                Ground.Colors.Add(FLinearColor(1, 1, 1, SoilCoverage));
                if (Row < Side - 1 && Col < Side - 1)
                {
                    const int32 Index = Row * Side + Col;
                    Ground.Quad(Index, Index + 1, Index + Side + 1, Index + Side);
                }
            }
        }
        return Ground;
    }

    struct FSurveySample
    {
        FVector Position;
        FVector2D RegionalUV;
        FVector2D DetailUV;
    };

    // Sample the exact rendered NW-SE triangles, including after the section has been rotated.
    class FTerrainSurvey
    {
    public:
        FTerrainSurvey(const FSurface& InTerrain, int32 Width, int32 Height, const FTransform& GeographyToSection)
            : Terrain(InTerrain), SectionToGeography(GeographyToSection.Inverse())
        {
            East.Reserve(Width);
            South.Reserve(Height);
            for (int32 Col = 0; Col < Width; ++Col)
                East.Add(SectionToGeography.TransformPosition(Terrain.Vertices[Col]).X);
            for (int32 Row = 0; Row < Height; ++Row)
                South.Add(SectionToGeography.TransformPosition(Terrain.Vertices[Row * Width]).Y);
        }

        bool AtSection(double X, double Y, FSurveySample& Sample) const
        {
            const FVector Geography = SectionToGeography.TransformPosition(FVector(X, Y, 0));
            return AtGeography(Geography.X, Geography.Y, Sample);
        }

        bool HeightAtSection(double X, double Y, double& Height) const
        {
            FSurveySample Sample;
            if (!AtSection(X, Y, Sample)) return false;
            Height = Sample.Position.Z;
            return true;
        }

        bool AtGeography(double X, double Y, FSurveySample& Sample) const
        {
            if (X < East[0] || Y < South[0] || X > East.Last() || Y > South.Last()) return false;
            const int32 Column = FMath::Min(Algo::UpperBound(East, X) - 1, East.Num() - 2);
            const int32 Row = FMath::Min(Algo::UpperBound(South, Y) - 1, South.Num() - 2);
            const double U = (X - East[Column]) / (East[Column + 1] - East[Column]);
            const double V = (Y - South[Row]) / (South[Row + 1] - South[Row]);
            const int32 A = Row * East.Num() + Column;
            const int32 B = A + (U >= V ? 1 : East.Num());
            const int32 C = A + East.Num() + 1;
            const double WA = 1.0 - FMath::Max(U, V);
            const double WB = FMath::Abs(U - V);
            const double WC = FMath::Min(U, V);
            Sample.Position = Terrain.Vertices[A] * WA + Terrain.Vertices[B] * WB + Terrain.Vertices[C] * WC;
            Sample.RegionalUV = Terrain.UV[A] * WA + Terrain.UV[B] * WB + Terrain.UV[C] * WC;
            Sample.DetailUV = Terrain.LocalUV[A] * WA + Terrain.LocalUV[B] * WB + Terrain.LocalUV[C] * WC;
            return true;
        }

    private:
        const FSurface& Terrain;
        const FTransform SectionToGeography;
        TArray<double> East, South;
    };

    void SampleValdeonBankPlanting(const FTerrainSurvey& Survey, TArray<FTransform>& Trees, TArray<FTransform> (&Grass)[3])
    {
        const FVector2D Banks[] = {{-1030,-530}, {-585,950}, {3000,-530}, {3850,545}, {2820,2540}, {4110,2830}};
        FRandomStream Random(62041);
        const auto RootAt = [&](double X, double Y, FVector& Root)
        {
            FSurveySample Ground, East, South;
            if (!Survey.AtSection(X, Y, Ground) || !Survey.AtSection(X + 55, Y, East)
                || !Survey.AtSection(X, Y + 55, South) || Ground.Position.Z < -470.0)
                return false;
            const double Rise = FMath::Max(FMath::Abs(East.Position.Z - Ground.Position.Z), FMath::Abs(South.Position.Z - Ground.Position.Z));
            const FVector2D FromBridge(X, Y);
            const FVector2D Axis(3180, 1462);
            const double T = FMath::Clamp(FVector2D::DotProduct(FromBridge, Axis) / Axis.SizeSquared(), 0.0, 1.0);
            if (Rise > 55.0 || (FromBridge - Axis * T).SizeSquared() < FMath::Square(530.0)) return false;
            Root = Ground.Position - FVector(0, 0, 5);
            return true;
        };
        for (const FVector2D& Center : Banks)
        {
            int32 Added = 0;
            for (int32 Candidate = 0; Candidate < 38 && Added < 6; ++Candidate)
            {
                FVector Root;
                if (!RootAt(Center.X + Random.FRandRange(-650.0, 650.0), Center.Y + Random.FRandRange(-690.0, 690.0), Root))
                    continue;
                const bool bSeparated = !Trees.ContainsByPredicate([&](const FTransform& Tree)
                    { return FVector::DistSquared2D(Tree.GetLocation(), Root) < FMath::Square(320.0); });
                if (!bSeparated) continue;
                Trees.Emplace(FRotator(0, Random.FRandRange(0.0, 360.0), 0), Root, FVector(Random.FRandRange(0.30, 0.61)));
                ++Added;
            }
            for (int32 Candidate = 0; Candidate < 170; ++Candidate)
            {
                FVector Root;
                if (RootAt(Center.X + Random.FRandRange(-730.0, 730.0), Center.Y + Random.FRandRange(-805.0, 805.0), Root))
                    Grass[Random.RandRange(0, 2)].Emplace(FRotator(0, Random.FRandRange(0.0, 360.0), 0), Root,
                        FVector(Random.FRandRange(0.65, 1.58)));
            }
        }
    }

    void SamplePenarruscosApproach(const FTerrainSurvey& Survey, int32 Seed, TArray<FTransform> (&Grass)[3], FSurface& Scree)
    {
        namespace Route = vf::penarruscos;
        const FVector Toe = ToUnrealVector(Route::WalkingFloor(Route::ToeRow() - 1));
        const FVector Outward = (ToUnrealVector(Route::WalkingFloor(0)) - Toe).GetSafeNormal2D();
        const FVector Sideways = FVector::CrossProduct(FVector::UpVector, Outward);
        FRandomStream Random(Seed);
        for (int32 I = 0; I < 2200; ++I)
        {
            const double Along = Random.FRandRange(60.0, 1640.0);
            const double Across = Random.FRandRange(-960.0, 980.0);
            const FVector Point = Toe + Outward * Along + Sideways * Across;
            if (FMath::Abs(Across) < 77.0) continue;
            FSurveySample Ground, East, South;
            if (!Survey.AtSection(Point.X, Point.Y, Ground) || !Survey.AtSection(Point.X + 50.0, Point.Y, East)
                || !Survey.AtSection(Point.X, Point.Y + 50.0, South)) continue;
            const double Grade = FVector2D(East.Position.Z - Ground.Position.Z, South.Position.Z - Ground.Position.Z).Size() / 50.0;
            const float Patch = Noise(Point.X / 264.0, Point.Y / 264.0, Seed);
            if (Grade < 0.82 && Patch > -0.07 && Random.FRand() < 0.80)
            {
                Grass[Random.RandRange(0, 2)].Emplace(FRotator(0, Random.FRandRange(0.0, 360.0), 0),
                    Ground.Position - FVector(0, 0, 3.0), FVector(Random.FRandRange(0.52, 1.26)));
            }
            else if (FMath::Abs(Across) > 135.0 && Grade < 1.08 && Patch < 0.17 && Random.FRand() < 0.24)
            {
                constexpr int32 Edges = 7;
                const double Radius = Random.FRandRange(5.0, 29.0);
                const double Height = Radius * Random.FRandRange(0.35, 0.91);
                const double Aspect = Random.FRandRange(0.55, 1.12);
                const double Yaw = Random.FRandRange(0.0, UE_DOUBLE_TWO_PI);
                FVector Bottom[Edges], Crest[Edges];
                for (int32 J = 0; J < Edges; ++J)
                {
                    const double Angle = Yaw + (UE_DOUBLE_TWO_PI / Edges) * (J + Random.FRandRange(-0.17, 0.17));
                    const FVector Shape(FMath::Cos(Angle) * Radius, FMath::Sin(Angle) * Radius * Aspect, 0);
                    Bottom[J] = Ground.Position + Shape + FVector(0, 0, -Radius * (0.38 + Grade));
                    Crest[J] = Ground.Position + Shape * Random.FRandRange(0.53, 0.88)
                        + FVector(0, 0, Height * Random.FRandRange(0.65, 1.12));
                }
                const FVector Top = Ground.Position + FVector(Radius * 0.20, -Radius * 0.15, Height);
                const auto AddFace = [&Scree](const FVector& A, const FVector& B, const FVector& C)
                {
                    for (const FVector& Vertex : {A, C, B})
                    {
                        Scree.Triangles.Add(Scree.Vertices.Add(Vertex));
                        Scree.UV.Emplace(Vertex.X / 75.0, Vertex.Y / 75.0);
                    }
                };
                for (int32 J = 0; J < Edges; ++J)
                {
                    const int32 Next = (J + 1) % Edges;
                    AddFace(Bottom[J], Bottom[Next], Crest[Next]);
                    AddFace(Bottom[J], Crest[Next], Crest[J]);
                    AddFace(Crest[J], Crest[Next], Top);
                }
            }
        }
    }

    constexpr int32 PandilloGroundDepth = 57;
    constexpr int32 PandilloGroundAcross = 125;
    constexpr double PandilloGroundSpacing = 20.0;
    constexpr double PandilloGroundMinX = -920.0;
    constexpr double PandilloGroundMinY = -1750.0;
    constexpr double PandilloGroundMaxX = PandilloGroundMinX + (PandilloGroundDepth - 1) * PandilloGroundSpacing;
    constexpr double PandilloGroundMaxY = PandilloGroundMinY + (PandilloGroundAcross - 1) * PandilloGroundSpacing;

    bool PandilloGroundSample(const FTerrainSurvey& Survey, double X, double Y, FSurveySample& Sample)
    {
        if (!Survey.AtSection(X, Y, Sample)) return false;
        // Stabilize the starting feet with a small contoured turnout that feathers into the DEM.
        const double Distance = FVector2D((X + 92.0) * 1.2, Y * 0.7).Size();
        const double Turnout = 1.0 - FMath::SmoothStep(30.0, 140.0, Distance);
        // The small lift also clears the different triangle diagonals of the two grids.
        Sample.Position.Z += FMath::Max(-154.0 - Sample.Position.Z, 0.0) * Turnout + 2.5;
        return true;
    }

    FSurface BuildPandilloGround(const FTerrainSurvey& Survey)
    {
        FSurface Ground;
        for (int32 Row = 0; Row < PandilloGroundAcross; ++Row)
        {
            const double Y = PandilloGroundMinY + Row * PandilloGroundSpacing;
            for (int32 Col = 0; Col < PandilloGroundDepth; ++Col)
            {
                const double X = PandilloGroundMinX + Col * PandilloGroundSpacing;
                FSurveySample Sample;
                if (!PandilloGroundSample(Survey, X, Y, Sample)) return {};
                const double Edge = FMath::Min(FMath::Min(X - PandilloGroundMinX, PandilloGroundMaxX - X),
                    FMath::Min(Y - PandilloGroundMinY, PandilloGroundMaxY - Y));
                Ground.Vertices.Add(Sample.Position);
                Ground.UV.Add(Sample.RegionalUV);
                Ground.LocalUV.Add(Sample.DetailUV);
                Ground.Colors.Add(FLinearColor(1, 1, 1, FMath::SmoothStep(0.0, 135.0, Edge)));
                if (Row + 1 < PandilloGroundAcross && Col + 1 < PandilloGroundDepth)
                {
                    const int32 A = Row * PandilloGroundDepth + Col;
                    Ground.Quad(A, A + 1, A + PandilloGroundDepth + 1, A + PandilloGroundDepth);
                }
            }
        }
        return Ground;
    }

    FSurface BuildAgualtoWaterfall(const FTerrainSurvey& Survey)
    {
        FSurface Water;
        constexpr int32 Along = 80;
        constexpr int32 Across = 12;
        for (int32 Row = 0; Row <= Along; ++Row)
        {
            const double T = static_cast<double>(Row) / Along;
            // Centre the authored sheet on the surveyed escarpment near the mapped Agualto fall.
            const double East = FMath::Lerp(124700.0, 121800.0, T);
            const double South = -18400.0 + 95.0 * FMath::Sin(T * UE_PI) + 65.0 * T;
            const double Spread = 145.0 + T * 115.0 + 54.0 * FMath::Sin(T * UE_PI);
            for (int32 Col = 0; Col <= Across; ++Col)
            {
                const double U = static_cast<double>(Col) / Across;
                FSurveySample Sample;
                if (!Survey.AtGeography(East, South + (U * 2.0 - 1.0) * Spread, Sample)) return {};
                Sample.Position.Z += 18.0 + 44.0 * FMath::Sin(T * UE_PI);
                Water.Vertices.Add(Sample.Position);
                Water.UV.Add(FVector2D(U, T));
                if (Row < Along && Col < Across)
                {
                    const int32 A = Row * (Across + 1) + Col;
                    Water.Quad(A, A + 1, A + Across + 2, A + Across + 1);
                }
            }
        }
        return Water;
    }

    FVector CableVertex(const FFerrataCableSpan& Span, int32 Index)
    {
        const double T = static_cast<double>(Index) / FFerrataCableSpan::Pieces;
        FVector Point = FMath::Lerp(Span.Start, Span.End, T);
        if (Span.VerticalSagCm > 0) Point.Z -= Span.VerticalSagCm * (4 * T * (1 - T));
        else Point.X -= FMath::Sin(T * UE_PI) * 2.0;
        return Point;
    }

    void AddStaple(FSurface& Surface, const FVector& GripCenter, double YawDegrees,
                   double LeftDepthCm, double RightDepthCm, double GripWidthCm, double BarRootRadius)
    {
        constexpr double BendRadius = 7.0;
        constexpr double BendLength = BendRadius * UE_DOUBLE_HALF_PI;
        const double RibPitch = 1.06 * BarRootRadius;
        constexpr double RibHeight = 0.10;
        constexpr double RollSeamHeight = 0.025;
        constexpr double DiagonalTravel = 1.52;
        constexpr double RibFoot = 0.64;
        constexpr double RibCrown = 0.90;
        constexpr int32 RingsPerRib = 7;
        // Closer samples around the roll seams and the ends of the ribs.
        constexpr double BankSamples[] = {0, 6, 13, 28, 48, 69, 90, 111, 132, 152, 167, 174};
        constexpr int32 BankSides = UE_ARRAY_COUNT(BankSamples);
        constexpr int32 Sides = 2 * BankSides;

        const auto Ramp = [](double Value, double From, double To, double& Slope)
        {
            const double T = FMath::Clamp((Value - From) / (To - From), 0.0, 1.0);
            Slope = 6.0 * T * (1.0 - T) / (To - From);
            return T * T * (3.0 - 2.0 * T);
        };
        struct FRolledProfile
        {
            double U, Sin, Cos;
            double Phase, PhaseSlope, SampleOffset;
            double RibMask, RibMaskSlope;
            double Seam, SeamSlope;
            double Contact;
        };
        FRolledProfile Profiles[Sides + 1];
        for (int32 Side = 0; Side < Sides; ++Side)
        {
            const bool bOpposite = Side >= BankSides;
            const double InBank = BankSamples[Side % BankSides] / 180.0;
            const double U = (InBank + (bOpposite ? 1.0 : 0.0)) * 0.5;
            const double Angle = UE_DOUBLE_TWO_PI * U + FMath::DegreesToRadians(67.5);
            const double Sin = FMath::Sin(Angle), Cos = FMath::Cos(Angle);
            const double DistanceToSeam = FMath::Min(InBank, 1.0 - InBank);
            const double DistanceSlope = (InBank <= 0.5 ? 1.0 : -1.0) / UE_DOUBLE_PI;
            double RibMaskSlope, SeamSlope;
            const double RibMask = Ramp(DistanceToSeam, 0.04, 0.16, RibMaskSlope);
            const double Seam = 1.0 - Ramp(DistanceToSeam, 0.008, 0.046, SeamSlope);
            const double Travel = bOpposite ? -DiagonalTravel : DiagonalTravel;
            const double Phase = (InBank - 0.5) * Travel + (bOpposite ? 0.34 : 0.0);
            Profiles[Side] = {U, Sin, Cos, Phase, 2.0 * Travel, RibMask > 0.0 ? -RibPitch * Phase : 0.0,
                RibMask, RibMaskSlope * DistanceSlope, Seam, -SeamSlope * DistanceSlope,
                FMath::SmoothStep(0.35, 0.96, 0.68 * Cos - 0.73 * Sin)};
        }
        Profiles[Sides] = Profiles[0];
        Profiles[Sides].U = 1.0;

        const FQuat Rotation(FVector::UpVector, FMath::DegreesToRadians(YawDegrees));
        const double GripHalfWidth = GripWidthCm * 0.5;
        const double ShankOffset = GripHalfWidth + BendRadius;
        // Depth includes each bend and the part of its return buried in the cliff.
        const double LeftShank = FMath::Max(0.0, LeftDepthCm - BendRadius);
        const double RightShank = FMath::Max(0.0, RightDepthCm - BendRadius);
        const double GripStart = LeftShank + BendLength;
        const double GripEnd = GripStart + GripWidthCm;
        const double RightShankStart = GripEnd + BendLength;
        const double Length = RightShankStart + RightShank;
        const int32 Rings = FMath::CeilToInt32(Length * RingsPerRib / RibPitch);
        const int32 Base = Surface.Vertices.Num();

        const auto SampleBar = [&](double Distance, FVector& Center, FVector& Along, double& Curvature)
        {
            Curvature = 0.0;
            if (Distance < LeftShank)
            {
                Center = FVector(BendRadius + LeftShank - Distance, -ShankOffset, 0);
                Along = -FVector::ForwardVector;
            }
            else if (Distance < GripStart || (Distance > GripEnd && Distance < RightShankStart))
            {
                const bool bLeft = Distance < GripStart;
                const double Angle = bLeft
                    ? -UE_DOUBLE_HALF_PI - (Distance - LeftShank) / BendRadius
                    : UE_DOUBLE_PI - (Distance - GripEnd) / BendRadius;
                const double Sin = FMath::Sin(Angle);
                const double Cos = FMath::Cos(Angle);
                Center = FVector(BendRadius * (1 + Cos), (bLeft ? -GripHalfWidth : GripHalfWidth) + BendRadius * Sin, 0);
                Along = FVector(Sin, -Cos, 0);
                Curvature = 1.0 / BendRadius;
            }
            else if (Distance <= GripEnd)
            {
                Center = FVector(0, Distance - GripStart - GripHalfWidth, 0);
                Along = FVector::RightVector;
            }
            else
            {
                Center = FVector(BendRadius + Distance - RightShankStart, ShankOffset, 0);
                Along = FVector::ForwardVector;
            }
            Center = GripCenter + Rotation.RotateVector(Center);
            Along = Rotation.RotateVector(Along);
        };

        for (int32 Ring = 0; Ring <= Rings; ++Ring)
        {
            const double RingDistance = Length * Ring / Rings;
            // Follow the diagonal crests within each bank. The ring samples return to the
            // same end plane for the tips of the two shanks.
            const double EndBlend = FMath::SmoothStep(0.0, 2.4 * RibPitch, FMath::Min(RingDistance, Length - RingDistance));
            for (int32 Side = 0; Side <= Sides; ++Side)
            {
                const FRolledProfile& Profile = Profiles[Side];
                const double Distance = RingDistance + EndBlend * Profile.SampleOffset;
                FVector Center, Along;
                double Curvature;
                SampleBar(Distance, Center, Along, Curvature);
                const FVector Across = FVector::CrossProduct(Along, FVector::UpVector);
                const FVector Radial = FVector::UpVector * Profile.Cos + Across * Profile.Sin;
                const FVector Around = Across * Profile.Cos - FVector::UpVector * Profile.Sin;
                // Sweep both rib banks through the bends in the same frame as the bar.
                const double Phase = UE_DOUBLE_TWO_PI * (Distance / RibPitch + Profile.Phase);
                double PhaseSin, PhaseCos, RibSlope;
                FMath::SinCos(&PhaseSin, &PhaseCos, Phase);
                const double Rib = Ramp(0.5 + 0.5 * PhaseCos, RibFoot, RibCrown, RibSlope);
                double TipSlope;
                const bool bLeftHalf = Distance < Length * 0.5;
                const double TipDistance = bLeftHalf ? Distance : Length - Distance;
                const double TipMask = Ramp(TipDistance, 0.5 * RibPitch, 3.0 * RibPitch, TipSlope);
                const double Relief = TipMask * Profile.RibMask * Rib;
                const double Radius = BarRootRadius + RibHeight * Relief + RollSeamHeight * Profile.Seam;
                const double PhaseDerivative = -0.5 * PhaseSin * RibSlope;
                const double ReliefAlong = TipMask * PhaseDerivative * UE_DOUBLE_TWO_PI / RibPitch
                    + Rib * TipSlope * (bLeftHalf ? 1.0 : -1.0);
                const double RadiusAlong = RibHeight * Profile.RibMask * ReliefAlong;
                const double RadiusAround = RibHeight * TipMask * (Profile.RibMaskSlope * Rib
                    + Profile.RibMask * PhaseDerivative * Profile.PhaseSlope) + RollSeamHeight * Profile.SeamSlope;
                const double BendStretch = 1.0 - Curvature * Radius * Profile.Sin;
                const FVector Normal = (Radial - Along * (RadiusAlong / BendStretch)
                    - Around * (RadiusAround / Radius)).GetSafeNormal();

                const double PatinaPhase = Distance * 1.7 + GripCenter.Y * 0.121 + GripCenter.Z * 0.041;
                const double Patina = 0.5 + 0.27 * FMath::Sin(PatinaPhase + 3.2 * Profile.Cos - 2.1 * Profile.Sin)
                    + 0.16 * FMath::Sin(2.8 * PatinaPhase - 5.5 * Profile.Cos - 6.2 * Profile.Sin);
                const double WearArea = FMath::SmoothStep(0.0, 6.0, Distance - GripStart)
                    * FMath::SmoothStep(0.0, 6.0, GripEnd - Distance);
                const double Wear = WearArea * Profile.Contact * (0.26 + 0.74 * Relief);
                const double Gray = 0.427 + 0.047 * Patina + 0.037 * Wear;
                const double Roughness = 0.49 + 0.075 * Patina - 0.14 * Wear;
                Surface.Vertices.Add(Center + Radial * Radius);
                Surface.UV.Add(FVector2D(Profile.U, Distance * 0.16));
                Surface.Colors.Emplace(Gray, Gray + 0.012, Gray + 0.019, Roughness);
                Surface.PreservedNormals.Add(Normal);
                Surface.PreservedTangents.Add(FProcMeshTangent((Around * Radius + Radial * RadiusAround).GetSafeNormal(), false));
                if (Ring > 0 && Side < Sides)
                {
                    const int32 Previous = Base + (Ring - 1) * (Sides + 1) + Side;
                    const int32 Current = Previous + Sides + 1;
                    Surface.Quad(Previous, Previous + 1, Current + 1, Current);
                }
            }
        }
    }
}

FVector FFerrataCableSpan::Sample(double T) const
{
    const double Piece = FMath::Clamp(T, 0.0, 1.0) * Pieces;
    const int32 Index = FMath::Min(FMath::FloorToInt32(Piece), Pieces - 1);
    return FMath::Lerp(CableVertex(*this, Index), CableVertex(*this, Index + 1), Piece - Index);
}

FVector FFerrataCableSpan::Tangent(double T) const
{
    const int32 Index = FMath::Min(FMath::FloorToInt32(FMath::Clamp(T, 0.0, 1.0) * Pieces), Pieces - 1);
    return (CableVertex(*this, Index + 1) - CableVertex(*this, Index)).GetSafeNormal();
}

namespace
{
    struct FRopeFrame
    {
        FVector Axis = FVector::ZeroVector;
        FVector Radial = FVector::ZeroVector;
    };

    struct FRopeRing
    {
        FVector Center, Axis, Radial, Across;
        double Distance;
    };

    FVector RopeJointAxis(const FVector& Incoming, const FVector& Outgoing)
    {
        const FVector Midpoint = (Incoming + Outgoing).GetSafeNormal();
        return Midpoint.IsNearlyZero() ? Outgoing : Midpoint;
    }

    constexpr FLinearColor FittingZinc(0.43f, 0.45f, 0.47f, 0.47f);
    constexpr FLinearColor FittingClamp(0.35f, 0.37f, 0.38f, 0.53f);

    void AddFittingTube(FSurface& Surface, TFunctionRef<FVector(double)> Sample, const FVector& Across,
        double Radius, int32 Segments, int32 Sides, const FLinearColor& Finish)
    {
        const int32 Base = Surface.Vertices.Num();
        for (int32 I = 0; I <= Segments; ++I)
        {
            const double T = static_cast<double>(I) / Segments;
            const FVector Center = Sample(T);
            const FVector Axis = (Sample(T + 0.001) - Sample(T - 0.001)).GetSafeNormal();
            const FVector Up = FVector::CrossProduct(Axis, Across);
            for (int32 Side = 0; Side < Sides; ++Side)
            {
                const double Turn = UE_DOUBLE_TWO_PI * Side / Sides;
                const FVector Radial = Across * FMath::Cos(Turn) + Up * FMath::Sin(Turn);
                Surface.Vertices.Add(Center + Radial * Radius);
                Surface.UV.Emplace(T, static_cast<double>(Side) / Sides);
                Surface.Colors.Add(Finish);
                Surface.PreservedNormals.Add(Radial);
                Surface.PreservedTangents.Emplace(Axis, false);
                if (I == 0) continue;
                const int32 A = Base + (I - 1) * Sides + Side;
                const int32 B = Base + (I - 1) * Sides + (Side + 1) % Sides;
                Surface.Quad(A, B, B + Sides, A + Sides);
            }
        }
    }

    void AddFittingBar(FSurface& Surface, const FVector& A, const FVector& B, double Radius,
        const FLinearColor& Finish, int32 Sides = 10)
    {
        if (A.Equals(B)) return;
        const FVector Axis = (B - A).GetSafeNormal();
        FVector Across, Up;
        Axis.FindBestAxisVectors(Across, Up);
        const int32 Base = Surface.Vertices.Num();
        AddFittingTube(Surface, [&](double T) { return FMath::Lerp(A, B, T); }, Across, Radius, 1, Sides, Finish);
        for (int32 End = 0; End < 2; ++End)
        {
            const int32 Ring = Base + End * Sides;
            const FVector Normal = End == 0 ? -Axis : Axis;
            const int32 Center = Surface.Vertices.Add(End == 0 ? A : B);
            Surface.UV.Emplace(0.5, 0.5);
            Surface.Colors.Add(Finish);
            Surface.PreservedNormals.Add(Normal);
            Surface.PreservedTangents.Emplace(Across, false);
            for (int32 I = 0; I < Sides; ++I)
            {
                const FVector P = Surface.Vertices[Ring + I];
                Surface.Vertices.Add(P);
                Surface.UV.Emplace(0.5, 0.5);
                Surface.Colors.Add(Finish);
                Surface.PreservedNormals.Add(Normal);
                Surface.PreservedTangents.Emplace(Across, false);
                const int32 First = Center + 1 + I, Next = Center + 1 + (I + 1) % Sides;
                if (End == 0) Surface.Triangles.Append({Center, First, Next});
                else Surface.Triangles.Append({Center, Next, First});
            }
        }
    }

    void AddRockFitting(FSurface& Surface, const FVector& Cable, const FVector& Embed, const FVector& WireAxis)
    {
        const FVector IntoRock = (Embed - Cable).GetSafeNormal();
        if (IntoRock.IsNearlyZero()) return;
        FVector Across = FVector::CrossProduct(IntoRock, WireAxis).GetSafeNormal();
        if (Across.IsNearlyZero()) Across = FVector::CrossProduct(IntoRock, FVector::RightVector).GetSafeNormal();
        if (Across.IsNearlyZero()) Across = FVector::UpVector;

        // The cable sits in the front of the eye. A compact clamp makes the joint a transfer stop.
        constexpr double EyeDepth = 2.8;
        const FVector EyeCenter = Cable + IntoRock * EyeDepth;
        AddFittingTube(Surface, [&](double T)
        {
            const double Turn = UE_DOUBLE_TWO_PI * T;
            return EyeCenter + IntoRock * (EyeDepth * FMath::Cos(Turn)) + Across * (3.55 * FMath::Sin(Turn));
        }, FVector::CrossProduct(IntoRock, Across), 0.96, 24, 10, FittingZinc);
        AddFittingBar(Surface, Cable - WireAxis * 1.55, Cable + WireAxis * 1.55, 1.14, FittingClamp);

        const bool bCrestPost = IntoRock.Z < -0.70;
        const FVector Neck = EyeCenter + IntoRock * (EyeDepth - 0.35);
        AddFittingBar(Surface, Neck, Embed + IntoRock * (bCrestPost ? 30.0 : 7.0),
            bCrestPost ? 1.45 : 0.99, FittingZinc);
    }

    double SampleRopeRings(const FFerrataCableSpan& Span, double StartDistance, const FVector& StartAxis,
        const FVector& EndAxis, FRopeFrame& Frame, TArray<FRopeRing>& Rings, bool bIndividualWires)
    {
        FVector Points[FFerrataCableSpan::Pieces + 1], Axes[FFerrataCableSpan::Pieces + 1];
        for (int32 I = 0; I <= FFerrataCableSpan::Pieces; ++I)
            Points[I] = CableVertex(Span, I);
        Axes[0] = StartAxis;
        Axes[FFerrataCableSpan::Pieces] = EndAxis;
        for (int32 I = 1; I < FFerrataCableSpan::Pieces; ++I)
            Axes[I] = RopeJointAxis((Points[I] - Points[I - 1]).GetSafeNormal(),
                (Points[I + 1] - Points[I]).GetSafeNormal());
        const auto AddRing = [&](const FVector& Center, const FVector& Axis, double Distance)
        {
            // Parallel transport follows the sag and shares the frame at each anchor.
            const FVector Reference = Frame.Axis.IsNearlyZero()
                ? (FMath::Abs(Axis.X) < 0.9 ? FVector::ForwardVector : FVector::UpVector)
                : FQuat::FindBetweenNormals(Frame.Axis, Axis).RotateVector(Frame.Radial);
            Frame = {Axis, FVector::VectorPlaneProject(Reference, Axis).GetSafeNormal()};
            Rings.Add({Center, Axis, Frame.Radial, FVector::CrossProduct(Axis, Frame.Radial), Distance});
        };
        double Length = 0;
        const double StepCm = (bIndividualWires ? 0.82 : 2.65) * Span.RadiusCm;
        for (int32 Piece = 0; Piece < FFerrataCableSpan::Pieces; ++Piece)
        {
            const FVector A = Points[Piece], B = Points[Piece + 1];
            const double PieceLength = FVector::Dist(A, B);
            const int32 Steps = FMath::Max(1, FMath::CeilToInt32(PieceLength / StepCm));
            for (int32 Step = 0; Step < Steps; ++Step)
            {
                const double Fraction = static_cast<double>(Step) / Steps;
                AddRing(FMath::Lerp(A, B, Fraction), FMath::Lerp(Axes[Piece], Axes[Piece + 1], Fraction).GetSafeNormal(),
                    StartDistance + Length + Fraction * PieceLength);
            }
            Length += PieceLength;
        }
        AddRing(Span.End, EndAxis, StartDistance + Length);
        return Length;
    }

    void AddRopeCore(FSurface& Surface, const TArray<FRopeRing>& Rings, double Radius)
    {
        constexpr int32 Sides = 12;
        const int32 Base = Surface.Vertices.Num();
        for (int32 I = 0; I < Rings.Num(); ++I)
        {
            const FRopeRing& Ring = Rings[I];
            for (int32 Side = 0; Side < Sides; ++Side)
            {
                double Sin, Cos;
                FMath::SinCos(&Sin, &Cos, UE_DOUBLE_TWO_PI * Side / Sides);
                const FVector Normal = Ring.Radial * Cos + Ring.Across * Sin;
                Surface.Vertices.Add(Ring.Center + Radius * Normal);
                Surface.UV.Emplace(Ring.Distance, static_cast<double>(Side) / Sides);
                Surface.Colors.Emplace(0.18, 0.72, 0.0, 1.0);
                Surface.PreservedNormals.Add(Normal);
                Surface.PreservedTangents.Emplace(Ring.Axis, true);
                if (I == 0) continue;
                const int32 Previous = Base + (I - 1) * Sides;
                const int32 Current = Previous + Sides;
                const int32 NextSide = (Side + 1) % Sides;
                Surface.Quad(Previous + Side, Previous + NextSide, Current + NextSide, Current + Side);
            }
        }
    }

    // Adjacent round wires touch at +/-120 degrees from each wire's outward direction.
    // This profile keeps those grooves and the crowns while omitting the buried circumference.
    constexpr int32 WireProfilePoints = 5;
    constexpr double WireProfileSine[WireProfilePoints] = {-0.866025403784, -0.866025403784, 0, 0.866025403784, 0.866025403784};
    constexpr double WireProfileCosine[WireProfilePoints] = {-0.5, 0.5, 1, 0.5, -0.5};

    struct FWireProfileRing
    {
        FVector Center, Radial, Across;
        int32 Vertex[WireProfilePoints] = {INDEX_NONE, INDEX_NONE, INDEX_NONE, INDEX_NONE, INDEX_NONE};

        FVector NormalAt(int32 Side) const
        {
            return Radial * WireProfileCosine[Side] + Across * WireProfileSine[Side];
        }

        FVector PointAt(int32 Side, double WireRadius) const { return Center + WireRadius * NormalAt(Side); }
    };

    void AddRopeWire(FSurface& Surface, const TArray<FRopeRing>& Rings, TArray<FWireProfileRing>& Profile,
        int32 Strand, int32 Wire, double RopeRadius)
    {
        constexpr double Turn = UE_DOUBLE_TWO_PI / 6.0;
        const double WireRadius = RopeRadius / 9.0;
        const bool bStrand = Wire == INDEX_NONE;
        const double ProfileRadius = bStrand ? 3 * WireRadius : WireRadius;
        const double StrandPitch = 14.0 * RopeRadius;
        const double WirePitch = StrandPitch / 4.0;
        const double HiddenRadiusSquared = FMath::Square(0.51 * RopeRadius);
        const int32 WireId = Strand * 6 + FMath::Max(0, Wire);
        Profile.Reset(Rings.Num());
        for (const FRopeRing& Ring : Rings)
        {
            // Unreal's left-handed coordinates need a negative outer phase for a right-hand lay.
            const double OuterPhase = Strand * Turn - UE_DOUBLE_TWO_PI * FMath::Fmod(Ring.Distance, StrandPitch) / StrandPitch;
            const double InnerPhase = Wire * Turn + Strand * 0.28
                + UE_DOUBLE_TWO_PI * FMath::Fmod(Ring.Distance, WirePitch) / WirePitch;
            double StrandSin, StrandCos, WireSin, WireCos;
            FMath::SinCos(&StrandSin, &StrandCos, OuterPhase);
            FMath::SinCos(&WireSin, &WireCos, OuterPhase + InnerPhase);
            const FVector StrandRadial = Ring.Radial * StrandCos + Ring.Across * StrandSin;
            const FVector WireRadial = bStrand ? StrandRadial : Ring.Radial * WireCos + Ring.Across * WireSin;
            const FVector Offset = 6.0 * WireRadius * StrandRadial + (bStrand ? 0.0 : 2.0 * WireRadius) * WireRadial;
            Profile.Add({Ring.Center + Offset,
                WireRadial, FVector::CrossProduct(Ring.Axis, WireRadial)});
        }

        const auto Vertex = [&](int32 I, int32 Side)
        {
            FWireProfileRing& At = Profile[I];
            int32& Index = At.Vertex[Side];
            if (Index != INDEX_NONE) return Index;
            Index = Surface.Vertices.Add(At.PointAt(Side, ProfileRadius));
            const FVector Along = (Profile[FMath::Min(I + 1, Profile.Num() - 1)].PointAt(Side, ProfileRadius)
                - Profile[FMath::Max(I - 1, 0)].PointAt(Side, ProfileRadius)).GetSafeNormal();
            const FVector Across = At.Across * WireProfileCosine[Side] - At.Radial * WireProfileSine[Side];
            const FVector Normal = FVector::CrossProduct(Across, Along).GetSafeNormal();
            const double Distance = Rings[I].Distance;
            const float Finish = 0.55f + 0.19f * Noise(Distance * 0.24, WireId * 0.48, 141);
            const float Roughness = 0.48f + 0.22f * Noise(Distance * 0.37, WireId * 0.63, 277);
            Surface.UV.Emplace(Distance, static_cast<double>(Side) / (WireProfilePoints - 1));
            Surface.Colors.Emplace(Finish, Roughness, bStrand ? 1.0f : 0.0f, 1.0f);
            Surface.PreservedNormals.Add(Normal);
            Surface.PreservedTangents.Emplace(Along, true);
            return Index;
        };
        for (int32 I = 1; I < Rings.Num(); ++I)
        {
            for (int32 Side = 0; Side + 1 < WireProfilePoints; ++Side)
            {
                // A face fully inside the dark core backing has no visible surface.
                const bool bInsideCore =
                    FVector::DistSquared(Profile[I - 1].PointAt(Side, ProfileRadius), Rings[I - 1].Center) < HiddenRadiusSquared &&
                    FVector::DistSquared(Profile[I - 1].PointAt(Side + 1, ProfileRadius), Rings[I - 1].Center) < HiddenRadiusSquared &&
                    FVector::DistSquared(Profile[I].PointAt(Side, ProfileRadius), Rings[I].Center) < HiddenRadiusSquared &&
                    FVector::DistSquared(Profile[I].PointAt(Side + 1, ProfileRadius), Rings[I].Center) < HiddenRadiusSquared;
                if (bInsideCore) continue;
                Surface.Quad(Vertex(I - 1, Side), Vertex(I - 1, Side + 1), Vertex(I, Side + 1), Vertex(I, Side));
            }
        }
    }

    double AddWireRope(FSurface& Surface, const FFerrataCableSpan& Span, double StartDistance,
        const FVector& StartAxis, const FVector& EndAxis, FRopeFrame& Frame, bool bIndividualWires)
    {
        if (Span.Start.Equals(Span.End, UE_DOUBLE_SMALL_NUMBER)) return 0.0;
        TArray<FRopeRing> Rings;
        const double Length = SampleRopeRings(Span, StartDistance, StartAxis, EndAxis, Frame, Rings, bIndividualWires);
        // Raumer art. 420 provides the 7x7 reference. The core and hidden wire interiors are represented by backing.
        AddRopeCore(Surface, Rings, Span.RadiusCm * 0.55);
        TArray<FWireProfileRing> Profile;
        for (int32 Strand = 0; Strand < 6; ++Strand)
        {
            if (bIndividualWires)
                for (int32 Wire = 0; Wire < 6; ++Wire)
                    AddRopeWire(Surface, Rings, Profile, Strand, Wire, Span.RadiusCm);
            else AddRopeWire(Surface, Rings, Profile, Strand, INDEX_NONE, Span.RadiusCm);
        }
        return Length;
    }
}

AFerrataEnvironment::AFerrataEnvironment()
{
    PrimaryActorTick.bCanEverTick = true;
    SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("EnvironmentRoot")));
    CableFittings = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("RouteCableFittings"));
    WireRope = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("TwistedSteelCable"));
    Staples = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("GalvanizedStaples"));
    LooseStaples = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("LooseStaples"));
    Rain = CreateDefaultSubobject<UInstancedStaticMeshComponent>(TEXT("RainStreaks"));
    InsectBodies = CreateDefaultSubobject<UInstancedStaticMeshComponent>(TEXT("InsectBodies"));
    InsectWings = CreateDefaultSubobject<UInstancedStaticMeshComponent>(TEXT("InsectWings"));
    static ConstructorHelpers::FObjectFinder<UStaticMesh> Cylinder(TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
    static ConstructorHelpers::FObjectFinder<UStaticMesh> Sphere(TEXT("/Engine/BasicShapes/Sphere.Sphere"));
    Rain->SetupAttachment(RootComponent);
    Rain->SetStaticMesh(Cylinder.Object);
    Rain->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    for (UProceduralMeshComponent* Mesh : {CableFittings.Get(), WireRope.Get(), Staples.Get(), LooseStaples.Get()})
    {
        Mesh->SetupAttachment(RootComponent);
        Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    }
    Rain->SetCastShadow(false);
    for (UInstancedStaticMeshComponent* Mesh : {InsectBodies.Get(), InsectWings.Get()})
    {
        Mesh->SetupAttachment(RootComponent);
        Mesh->SetStaticMesh(Sphere.Object);
        Mesh->SetMobility(EComponentMobility::Movable);
        Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Mesh->SetCastShadow(false);
        Mesh->SetVisibility(false);
    }

    Sun = CreateDefaultSubobject<UDirectionalLightComponent>(TEXT("LateAfternoonSun"));
    Sun->SetupAttachment(RootComponent);
    Sun->SetRelativeRotation(FRotator(-42, -55, 0));
    Sun->SetIntensity(65000.0f);
    Sun->SetLightColor(FLinearColor(1.0f, 0.92f, 0.78f));
    Sun->bAtmosphereSunLight = true;
    Sun->bCastCloudShadows = true;
    Sun->CloudShadowStrength = 0.65f;
    Sun->CloudShadowExtent = 12.0f;
    Sun->LightSourceAngle = 0.65f;
    Sun->DynamicShadowDistanceMovableLight = 16000.0f;
    Sun->SetMobility(EComponentMobility::Movable);

    USkyAtmosphereComponent* Atmosphere = CreateDefaultSubobject<USkyAtmosphereComponent>(TEXT("MountainAtmosphere"));
    Atmosphere->SetupAttachment(RootComponent);
    Atmosphere->TransformMode = ESkyAtmosphereTransformMode::PlanetTopAtComponentTransform;
    Atmosphere->SetRelativeLocation(FVector(0, 0, -22000));
    SkyLight = CreateDefaultSubobject<USkyLightComponent>(TEXT("SkyIllumination"));
    SkyLight->SetupAttachment(RootComponent);
    SkyLight->SetMobility(EComponentMobility::Movable);
    SkyLight->SetRealTimeCaptureEnabled(true);
    SkyLight->SetIntensity(1.0f);
    Clouds = CreateDefaultSubobject<UVolumetricCloudComponent>(TEXT("PicosClouds"));
    Clouds->SetupAttachment(RootComponent);
    Clouds->SetLayerBottomAltitude(ClearCloudBaseKm);
    Clouds->SetLayerHeight(1.6f);
    Clouds->SetViewSampleCountScale(1.0f);
    Clouds->SetShadowViewSampleCountScale(0.5f);


    Fog = CreateDefaultSubobject<UExponentialHeightFogComponent>(TEXT("ValleyMist"));
    Fog->SetupAttachment(RootComponent);
    Fog->SetRelativeLocation(FVector(0, 0, -21000));
    Fog->SetFogDensity(0.002f);
    Fog->SetFogHeightFalloff(0.22f);
    // Thin mountain haze: a 1000 m density half-height, independent of the valley mist.
    Fog->SetSecondFogDensity(0.0015f);
    Fog->SetSecondFogHeightFalloff(0.01f);
    Fog->SetSecondFogHeightOffset(-Fog->GetRelativeLocation().Z);
    Fog->FogInscatteringLuminance = FLinearColor(0.57f, 0.67f, 0.72f);
    Fog->bEnableVolumetricFog = true;

    UPostProcessComponent* Grade = CreateDefaultSubobject<UPostProcessComponent>(TEXT("CinematicGrade"));
    Grade->SetupAttachment(RootComponent);
    Grade->bUnbound = true;
    Grade->Settings.bOverride_AutoExposureBias = true;
    Grade->Settings.AutoExposureBias = -0.5f;
    Grade->Settings.bOverride_BloomIntensity = true;
    Grade->Settings.BloomIntensity = 0.18f;
    Grade->Settings.bOverride_VignetteIntensity = true;
    Grade->Settings.VignetteIntensity = 0.22f;
    Grade->Settings.bOverride_ColorSaturation = true;
    Grade->Settings.ColorSaturation = FVector4(0.94f, 0.94f, 0.94f, 1.0f);
    Grade->Settings.bOverride_MotionBlurAmount = true;
    Grade->Settings.MotionBlurAmount = 0.0f;
}

void AFerrataEnvironment::ConfigureFittedCourse(int32 CourseIndex, const FTransform& SectionToGeography)
{
    check(!HasActorBegunPlay());
    check(CourseIndex >= FerrataCourses::Pandillo && CourseIndex < FerrataCourses::Count);
    SceneCourseIndex = CourseIndex;
    bTerrainPreviewOnly = false;
    RootComponent->SetMobility(EComponentMobility::Static);
    GeographyToSection = SectionToGeography.Inverse();
    if (CourseIndex == FerrataCourses::Penarruscos)
    {
        GeographyFilename = TEXT("penarruscos_terrain.json");
        TerrainMaterial = LoadObject<UMaterialInterface>(nullptr,
            TEXT("/Game/Penarruscos/Materials/M_PenarruscosGeography.M_PenarruscosGeography"));
        Sun->SetRelativeRotation(FRotator(-41, -107, 0));
        Sun->LightSourceAngle = 0.8f;
        SkyLight->SetIntensity(1.55f);
        Fog->FogInscatteringLuminance = FLinearColor(0.61f, 0.70f, 0.78f);
        return;
    }
    const bool bPandillo = SceneCourseIndex == FerrataCourses::Pandillo;
    const bool bValdeon = SceneCourseIndex == FerrataCourses::Valdeon;
    const bool bSocueva = SceneCourseIndex == FerrataCourses::Socueva;
    GeographyFilename = bSocueva ? TEXT("socueva_terrain.json") : bValdeon ? TEXT("valdeon_terrain.json")
        : bPandillo ? TEXT("pandillo_terrain.json") : TEXT("sorrosal_terrain.json");
    const TCHAR* TerrainPath = bSocueva ? TEXT("/Game/Socueva/Materials/M_SocuevaGeography.M_SocuevaGeography")
        : bValdeon ? TEXT("/Game/Valdeon/Materials/M_ValdeonGeography.M_ValdeonGeography")
        : bPandillo ? TEXT("/Game/Pandillo/Materials/M_PandilloGeography.M_PandilloGeography")
        : TEXT("/Game/Sorrosal/Materials/M_SorrosalGeography.M_SorrosalGeography");
    TerrainMaterial = LoadObject<UMaterialInterface>(nullptr, TerrainPath);
    Sun->SetRelativeRotation(bSocueva ? FRotator(-47, -142, 0) : bValdeon ? FRotator(-53, -79, 0)
        : bPandillo ? FRotator(-38, -22, 0) : FRotator(-41, -34, 0));
    if (bPandillo) SkyLight->SetIntensity(2.35f);
    if (bValdeon) SkyLight->SetIntensity(1.25f);
    if (bSocueva) SkyLight->SetIntensity(1.15f);
    Fog->FogInscatteringLuminance = bPandillo ? FLinearColor(0.56f, 0.68f, 0.70f) : FLinearColor(0.61f, 0.70f, 0.78f);
}

bool AFerrataEnvironment::SampleClimbingFaceX(double Y, double Z, float& X) const
{
    if (SceneCourseIndex == FerrataCourses::Pandillo) return FerrataPandillo::SampleFaceX(Y, Z, X);
    if (SceneCourseIndex == FerrataCourses::Sorrosal) return FerrataSorrosal::SampleFaceX(Y, Z, X);
    return ScannedCliff && ScannedCliff->SampleRockX(Y, Z, X);
}

bool AFerrataEnvironment::SampleClimbingSurface(const FVector& Point, const FVector& Forward, double& Distance,
    EFerrataSurfaceDetail Detail) const
{
    if (SceneCourseIndex == FerrataCourses::Valdeon) return FerrataValdeon::SampleFace(Point, Forward, Distance);
    if (SceneCourseIndex == FerrataCourses::Socueva) return FerrataSocueva::SampleFace(Point, Forward, Distance);
    if (SceneCourseIndex == FerrataCourses::Penarruscos) return FerrataPenarruscos::SampleFace(Point, Forward, Distance);
    float FaceX = 0;
    const bool bDetailed = Detail == EFerrataSurfaceDetail::Handhold && SceneCourseIndex == FerrataCourses::Camaleno
        && ScannedCliff && ScannedCliff->SampleHandRockX(Point.Y, Point.Z, FaceX);
    if (!bDetailed && !SampleClimbingFaceX(Point.Y, Point.Z, FaceX)) return false;
    Distance = FaceX - Point.X;
    return true;
}

void AFerrataEnvironment::UpdateBridgeLoad(int32 ActiveSpan, double Station, double Gust, float DeltaSeconds)
{
    if (SceneCourseIndex != FerrataCourses::Valdeon) return;
    const double Seconds = FMath::Clamp(static_cast<double>(DeltaSeconds), 0.0, 0.10);
    const int32 Steps = FMath::Max(1, FMath::CeilToInt32(Seconds * 80));
    const double Dt = Seconds / Steps;
    for (int32 Span = 0; Span < 2; ++Span)
    {
        const double Load = Span == ActiveSpan ? vf::valdeon::BridgeSagWeight(Station) : 0.0;
        const double Target = Load * (7.5 + 5.5 * Gust);
        for (int32 Step = 0; Step < Steps; ++Step)
        {
            BridgeVelocity[Span] += ((Target - BridgeCompression[Span]) * 44.0 - BridgeVelocity[Span] * 6.8) * Dt;
            BridgeCompression[Span] += BridgeVelocity[Span] * Dt;
        }
        FerrataValdeonBridges::SetDeflection(ValdeonBridges[Span], BridgeCompression[Span]);
    }
}

void AFerrataEnvironment::BeginPlay()
{
    Super::BeginPlay();
    if (SceneCourseIndex == FerrataCourses::Camaleno && !bTerrainPreviewOnly)
    {
        if (auto* Grade = FindComponentByClass<UPostProcessComponent>())
        {
            // Let the bright valley clear quickly after a turn from the sheltered wall.
            Grade->Settings.bOverride_AutoExposureSpeedUp = true;
            Grade->Settings.bOverride_AutoExposureSpeedDown = true;
            Grade->Settings.AutoExposureSpeedUp = 9.0f;
            Grade->Settings.AutoExposureSpeedDown = 2.8f;
        }
    }
    if (UMaterialInterface* CloudMaterial = LoadObject<UMaterialInterface>(nullptr,
        TEXT("/Game/Materials/MI_PicosClouds.MI_PicosClouds")))
    {
        WeatherCloudMaterial = UMaterialInstanceDynamic::Create(CloudMaterial, this);
        ClearCloudCoverage = WeatherCloudMaterial->K2_GetScalarParameterValue(CloudCoverageParameter);
        ClearCloudDensity = WeatherCloudMaterial->K2_GetScalarParameterValue(CloudDensityParameter);
        Clouds->SetMaterial(WeatherCloudMaterial);
    }
    if (bTerrainPreviewOnly)
    {
        BuildGeography();
        BuildWoodland(FPaths::ProjectSavedDir() / TEXT("Geography/pandillo_trees.json"));
        SetActorTickEnabled(false);
        Rain->SetVisibility(false);
        return;
    }
    if (SceneCourseIndex == FerrataCourses::Camaleno && FParse::Param(FCommandLine::Get(), TEXT("VFUpperSection")))
    {
        // Authored trial on the real hillside, not a surveyed cable/anchor location.
        GeographyToSection = FTransform(FRotator(0, 17.4, 0), FVector(8500, -6500, 5370)).Inverse();
        UE_LOG(LogTemp, Display, TEXT("VIA FERRATA: VFUpperSection trial; geographic offset (8500,-6500,5370) cm, inward yaw 17.4 deg; native fit unaccepted"));
    }
    // Bootstrap creates these after the native class default object has loaded.
    if (!LimestoneMaterial) LimestoneMaterial = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Materials/M_Limestone.M_Limestone"));
    if (!TerrainMaterial && SceneCourseIndex == FerrataCourses::Camaleno)
        TerrainMaterial = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Materials/M_Terrain.M_Terrain"));
    if (!SteelMaterial) SteelMaterial = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Materials/M_Steel.M_Steel"));
    if (!RustMaterial) RustMaterial = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Materials/M_Rust.M_Rust"));
    UMaterialInterface* CableMaterial = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Materials/M_WireRope.M_WireRope"));
    WireRope->SetMaterial(0, CableMaterial ? CableMaterial : SteelMaterial.Get());
    UMaterialInterface* StapleMaterial = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Materials/M_StapleSteel.M_StapleSteel"));
    Staples->SetMaterial(0, StapleMaterial ? StapleMaterial : SteelMaterial.Get());
    CableFittings->SetMaterial(0, Staples->GetMaterial(0));
    CableFittings->SetMaterial(1, Staples->GetMaterial(0));
    LooseStaples->SetMaterial(0, RustMaterial);
    if (UMaterialInterface* InsectMaterial = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Materials/M_Glove.M_Glove")))
    {
        InsectBodies->SetMaterial(0, InsectMaterial);
        InsectWings->SetMaterial(0, InsectMaterial);
    }
    if (UMaterialInterface* RainMaterial = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Materials/M_Rain.M_Rain")))
        Rain->SetMaterial(0, RainMaterial);
    BuildEnvironment();
    FRandomStream Random(LandscapeSeed);
    for (int32 I = 0; I < 440; ++I)
    {
        RainOffsets.Add(FVector(Random.FRandRange(-380, 75), Random.FRandRange(-360, 360), Random.FRandRange(0, 700)));
        Rain->AddInstance(FTransform(FQuat::Identity, FVector::ZeroVector, FVector(0.001, 0.001, 0.2)));
    }
    Rain->SetVisibility(false);
}

UProceduralMeshComponent* AFerrataEnvironment::NewSurface(FName Name, UMaterialInterface* Material)
{
    UProceduralMeshComponent* Mesh = NewObject<UProceduralMeshComponent>(this, Name);
    Mesh->SetupAttachment(RootComponent);
    Mesh->bUseAsyncCooking = true;
    Mesh->RegisterComponent();
    AddInstanceComponent(Mesh);
    if (Material)
    {
        UMaterialInstanceDynamic* Wet = UMaterialInstanceDynamic::Create(Material, this);
        Mesh->SetMaterial(0, Wet);
        WetMaterials.Add(Wet);
    }
    return Mesh;
}

void AFerrataEnvironment::BuildEnvironment()
{
    if (bEnvironmentBuilt) return;
    bEnvironmentBuilt = true;

    if (SceneCourseIndex == FerrataCourses::Pandillo)
    {
        BuildGeography();
        BuildWoodland(FPaths::ProjectContentDir() / TEXT("Geography/pandillo_trees.json"));
        UMaterialInterface* FaceMaterial = LoadObject<UMaterialInterface>(nullptr,
            TEXT("/Game/Pandillo/Materials/M_PandilloCliff.M_PandilloCliff"));
        if (!FaceMaterial) FaceMaterial = LoadObject<UMaterialInterface>(nullptr,
            TEXT("/Game/Materials/M_PicosMountain.M_PicosMountain"));
        if (!FaceMaterial) FaceMaterial = LimestoneMaterial;
        UProceduralMeshComponent* Face = NewSurface(TEXT("PandilloRockFace"), FaceMaterial);
        FerrataPandillo::BuildFace(*Face);
        bFittedRockBuilt = Face->GetNumSections() == 1;
        return;
    }

    if (SceneCourseIndex == FerrataCourses::Sorrosal)
    {
        BuildGeography();
        BuildWoodland(FPaths::ProjectContentDir() / TEXT("Geography/sorrosal_trees.json"));
        UMaterialInterface* Flysch = LoadObject<UMaterialInterface>(nullptr,
            TEXT("/Game/Sorrosal/Materials/M_SorrosalFlysch.M_SorrosalFlysch"));
        if (!Flysch || !SteelMaterial)
        {
            UE_LOG(LogTemp, Error, TEXT("Sorrosal fitted rock or steel material missing"));
            return;
        }
        UProceduralMeshComponent* Face = NewSurface(TEXT("SorrosalRockFace"), Flysch);
        UProceduralMeshComponent* Tunnel = NewSurface(TEXT("SorrosalTunnel"), Flysch);
        UProceduralMeshComponent* Steel = NewSurface(TEXT("SorrosalSteel"), SteelMaterial);
        UProceduralMeshComponent* Bridge = NewSurface(TEXT("SorrosalBridge"), SteelMaterial);
        FerrataSorrosal::BuildFace(*Face);
        FerrataSorrosal::BuildStructures(*Tunnel, *Steel, *Bridge);
        bFittedRockBuilt = Face->GetNumSections() > 0 && Tunnel->GetNumSections() > 0
            && Steel->GetNumSections() > 0 && Bridge->GetNumSections() > 0;
        return;
    }

    if (SceneCourseIndex == FerrataCourses::Valdeon)
    {
        BuildGeography();
        BuildWoodland(FPaths::ProjectContentDir() / TEXT("Geography/valdeon_trees.json"));
        UMaterialInterface* Rock = LoadObject<UMaterialInterface>(nullptr,
            TEXT("/Game/Valdeon/Materials/M_ValdeonLimestone.M_ValdeonLimestone"));
        UMaterialInterface* Steel = Staples->GetMaterial(0);
        if (!Rock || !Steel)
        {
            UE_LOG(LogTemp, Error, TEXT("Valdeon fitted limestone or galvanized steel material missing"));
            return;
        }
        UProceduralMeshComponent* Walls = NewSurface(TEXT("ValdeonLimestone"), Rock);
        FerrataValdeon::BuildRock(*Walls);
        bFittedRockBuilt = Walls->GetNumSections() > 0 && FerrataValdeonBridges::Build(*this, *Steel, ValdeonBridges);
        return;
    }

    if (SceneCourseIndex == FerrataCourses::Socueva)
    {
        BuildGeography();
        BuildWoodland(FPaths::ProjectContentDir() / TEXT("Geography/socueva_trees.json"));
        BuildGrass(TEXT("socueva_grass.json"), 4000, 35001.0);
        UMaterialInterface* Rock = LoadObject<UMaterialInterface>(nullptr,
            TEXT("/Game/Socueva/Materials/M_SocuevaLimestone.M_SocuevaLimestone"));
        if (!Rock)
        {
            UE_LOG(LogTemp, Error, TEXT("Socueva fitted limestone material missing"));
            return;
        }
        UProceduralMeshComponent* Walls = NewSurface(TEXT("SocuevaLimestone"), Rock);
        FerrataSocueva::BuildRock(*Walls);
        bFittedRockBuilt = Walls->GetNumSections() > 0 && FerrataSocuevaChapel::Build(*this, *RootComponent, *Rock);
        return;
    }

    if (SceneCourseIndex == FerrataCourses::Penarruscos)
    {
        BuildGeography();
        BuildWoodland(FPaths::ProjectContentDir() / TEXT("Geography/penarruscos_trees.json"));
        return;
    }

    for (TActorIterator<AFerrataScannedCliff> It(GetWorld()); It; ++It)
    {
        if (It->IsAvailable()) { ScannedCliff = *It; break; }
    }
    if (!ScannedCliff)
    {
    // A dense near wall resolves strata and fractures in silhouette, while scan maps supply surface detail.
    FSurface Wall;
    constexpr int32 Across = 180;
    constexpr int32 Up = 180;
    for (int32 ZI = 0; ZI <= Up; ++ZI)
    {
        const float Z = FMath::Lerp(-22000.0f, 7200.0f, ZI / float(Up));
        for (int32 YI = 0; YI <= Across; ++YI)
        {
            const float Y = FMath::Lerp(-8500.0f, 8500.0f, YI / float(Across));
            const float Broad = Noise(Y / 1900, Z / 2100, LandscapeSeed);
            const float Fractures = FMath::Abs(Noise(Y / 290, Z / 410, LandscapeSeed + 6));
            const float Strata = FMath::Sin(Z / 175 + Y / 560) * 0.5f + 0.5f;
            const float DistanceFromRoute = FMath::Clamp((FMath::Abs(Y) - 360.0f) / 1100.0f, 0.0f, 1.0f);
            const float X = 54.0f + Fractures * 30.0f + Strata * 9.0f + DistanceFromRoute * (280.0f + Broad * 420.0f);
            Wall.Vertices.Add(FVector(X, Y, Z));
            Wall.UV.Add(FVector2D(Y / 180, Z / 180));
            const float Shade = 0.82f + 0.18f * Noise(Y / 650, Z / 440, LandscapeSeed + 12);
            Wall.Colors.Add(FLinearColor(Shade, Shade * 0.98f, Shade * 0.94f));
            if (ZI < Up && YI < Across)
            {
                const int32 A = ZI * (Across + 1) + YI;
                Wall.Quad(A, A + Across + 1, A + Across + 2, A + 1); // Face toward the climber (-X).
            }
        }
    }
    Wall.Finish(NewSurface(TEXT("LimestoneEscarpment"), LimestoneMaterial), true);

    // Separate close-up patch avoids spending distant-cliff triangles on features smaller than a hand.
    FSurface Close;
    constexpr int32 PatchAcross = 100;
    constexpr int32 PatchUp = 230;
    for (int32 ZI = 0; ZI <= PatchUp; ++ZI)
    {
        const float Z = -150.0f + ZI * 9.0f;
        for (int32 YI = 0; YI <= PatchAcross; ++YI)
        {
            const float Y = -450.0f + YI * 9.0f;
            const float N = Noise(Y / 75, Z / 110, LandscapeSeed);
            const float Layer = FMath::Abs(FMath::Sin(Z / 33 + Y / 160));
            const float X = 48.0f + (N + 1.0f) * 3.5f + Layer * 2.0f;
            Close.Vertices.Add(FVector(X, Y, Z));
            Close.UV.Add(FVector2D(Y / 180, Z / 180));
            Close.Colors.Add(FLinearColor(0.88f + N * 0.06f, 0.87f + N * 0.06f, 0.84f + N * 0.05f));
            if (ZI < PatchUp && YI < PatchAcross)
            {
                const int32 A = ZI * (PatchAcross + 1) + YI;
                Close.Quad(A, A + PatchAcross + 1, A + PatchAcross + 2, A + 1);
            }
        }
    }
    Close.Finish(NewSurface(TEXT("HandScaleLimestone"), LimestoneMaterial), false);

    }
    FGrassInstances DressingGrass;
    BuildGeography(&DressingGrass);
    BuildWoodland(FPaths::ProjectContentDir() / TEXT("Geography/camaleno_trees.json"));
    BuildGrass(TEXT("grass.json"), 3000, 8001.0, &DressingGrass);
    UMaterialInterface* Vegetation = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Materials/M_Vegetation.M_Vegetation"));

    FSurface Ledge;
    Ledge.Vertices = {FVector(StartingLedgeMinX,-StartingLedgeHalfWidth,StartingLedgeHeight),
        FVector(StartingLedgeMaxX,-StartingLedgeHalfWidth,StartingLedgeHeight),
        FVector(StartingLedgeMaxX,StartingLedgeHalfWidth,StartingLedgeHeight),
        FVector(StartingLedgeMinX,StartingLedgeHalfWidth,StartingLedgeHeight)};
    Ledge.UV = {FVector2D(0,0), FVector2D(2,0), FVector2D(2,2), FVector2D(0,2)};
    Ledge.Colors.Init(FLinearColor::White, 4);
    Ledge.Quad(0, 1, 2, 3);
    UProceduralMeshComponent* LedgeMesh = NewSurface(TEXT("StartingLedge"), LimestoneMaterial);
    LedgeMesh->SetVisibility(!bStartingGroundBuilt);
    LedgeMesh->SetCastShadow(!bStartingGroundBuilt);
    Ledge.Finish(LedgeMesh, true);
    if (bStartingGroundBuilt) return;

    // Small close vegetation grows from cracks; the valley remains inexpensive textured terrain.
    FSurface Grass;
    FRandomStream Random(LandscapeSeed + 7);
    for (int32 Tuft = 0; Tuft < 70; ++Tuft)
    {
        const FVector Root(-200 + Random.FRand() * 200, -215 + Random.FRand() * 430, -149);
        for (int32 Blade = 0; Blade < 5; ++Blade)
        {
            const float Angle = Random.FRand() * 2 * PI;
            const FVector AcrossBlade(2 * FMath::Cos(Angle), 2 * FMath::Sin(Angle), 0);
            const FVector Tip = Root + FVector(Random.FRandRange(-8,8), Random.FRandRange(-8,8), Random.FRandRange(12,32));
            const int32 Base = Grass.Vertices.Num();
            Grass.Vertices.Append({Root - AcrossBlade, Root + AcrossBlade, Tip});
            Grass.UV.Append({FVector2D(0,0), FVector2D(1,0), FVector2D(0.5,1)});
            Grass.Colors.Append({FLinearColor(0.12,0.22,0.07), FLinearColor(0.12,0.22,0.07), FLinearColor(0.28,0.36,0.10)});
            Grass.Triangles.Append({Base, Base+1, Base+2});
        }
    }
    Grass.Finish(NewSurface(TEXT("LedgeGrasses"), Vegetation), false);
}

void AFerrataEnvironment::BuildGeography(FGrassInstances* DressingGrass)
{
    FString Source;
    TSharedPtr<FJsonObject> Data;
    const FString Directory = bTerrainPreviewOnly ? FPaths::ProjectSavedDir() : FPaths::ProjectContentDir();
    const FString Path = Directory / TEXT("Geography") / GeographyFilename;
    if (GeographyFilename != FPaths::GetCleanFilename(GeographyFilename)) return;
    const bool bCamaleno = GeographyFilename == TEXT("camaleno_terrain.json");
    const bool bUpperSection = bCamaleno && FParse::Param(FCommandLine::Get(), TEXT("VFUpperSection"));
    const bool bRefineRidge = bCamaleno && ScannedCliff && !bTerrainPreviewOnly && !bUpperSection
        && GeographyToSection.Equals(FTransform::Identity)
        && !FParse::Param(FCommandLine::Get(), TEXT("VFBaselineRidge"));
    FString TerrainSha1;
    bool bLoaded = false;
    if (SceneCourseIndex == FerrataCourses::Penarruscos || bRefineRidge)
    {
        TArray<uint8> Bytes;
        bLoaded = FFileHelper::LoadFileToArray(Bytes, *Path) && !Bytes.IsEmpty();
        if (bLoaded)
        {
            FSHAHash Hash;
            FSHA1::HashBuffer(Bytes.GetData(), Bytes.Num(), Hash.Hash);
            TerrainSha1 = Hash.ToString();
            FFileHelper::BufferToString(Source, Bytes.GetData(), Bytes.Num());
        }
    }
    else
    {
        bLoaded = FFileHelper::LoadFileToString(Source, *Path);
    }
    if (!bLoaded ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Source), Data) || !Data.IsValid())
    {
        UE_LOG(LogTemp, Error, TEXT("Terrain grid unavailable: %s"), *Path);
        return;
    }
    const int32 Width = Data->GetIntegerField(TEXT("width"));
    const int32 Height = Data->GetIntegerField(TEXT("height"));
    const TArray<TSharedPtr<FJsonValue>>& Elevation = Data->GetArrayField(TEXT("heights_m"));
    const TArray<TSharedPtr<FJsonValue>>& Bounds = Data->GetArrayField(TEXT("bounds_crs84"));
    const TArray<TSharedPtr<FJsonValue>>* Longitudes = nullptr;
    const TArray<TSharedPtr<FJsonValue>>* Latitudes = nullptr;
    if (Data->GetIntegerField(TEXT("schema_version")) != 2 ||
        !Data->TryGetArrayField(TEXT("longitude_samples"), Longitudes) ||
        !Data->TryGetArrayField(TEXT("latitude_samples"), Latitudes) ||
        Width < 2 || Height < 2 || Width > 1024 || Height > 1024 ||
        Longitudes->Num() != Width || Latitudes->Num() != Height ||
        Elevation.Num() != Width * Height || Bounds.Num() != 4)
    {
        UE_LOG(LogTemp, Error, TEXT("Invalid real terrain dimensions"));
        return;
    }
    const TSharedPtr<FJsonObject> Origin = Data->GetObjectField(TEXT("origin"));
    const TSharedPtr<FJsonObject> Scale = Data->GetObjectField(TEXT("meters_per_degree"));
    const double West = Bounds[0]->AsNumber(), South = Bounds[1]->AsNumber();
    const double East = Bounds[2]->AsNumber(), North = Bounds[3]->AsNumber();
    for (int32 Col = 0; Col < Width; ++Col)
    {
        const double Value = (*Longitudes)[Col]->AsNumber();
        if (!FMath::IsFinite(Value) || (Col > 0 && Value <= (*Longitudes)[Col-1]->AsNumber()))
        {
            UE_LOG(LogTemp, Error, TEXT("Invalid terrain longitude samples"));
            return;
        }
    }
    for (int32 Row = 0; Row < Height; ++Row)
    {
        const double Value = (*Latitudes)[Row]->AsNumber();
        if (!FMath::IsFinite(Value) || (Row > 0 && Value >= (*Latitudes)[Row-1]->AsNumber()))
        {
            UE_LOG(LogTemp, Error, TEXT("Invalid terrain latitude samples"));
            return;
        }
    }
    if (!(West < East && South < North) ||
        !FMath::IsNearlyEqual((*Longitudes)[0]->AsNumber(), West, 1e-9) ||
        !FMath::IsNearlyEqual(Longitudes->Last()->AsNumber(), East, 1e-9) ||
        !FMath::IsNearlyEqual((*Latitudes)[0]->AsNumber(), North, 1e-9) ||
        !FMath::IsNearlyEqual(Latitudes->Last()->AsNumber(), South, 1e-9))
    {
        UE_LOG(LogTemp, Error, TEXT("Terrain sample axes do not match imagery bounds"));
        return;
    }
    const double Lat = Origin->GetNumberField(TEXT("latitude"));
    const double Lon = Origin->GetNumberField(TEXT("longitude"));
    const FVector4 Region(West, South, East, North);
    FVector4 Detail;
    if (!bCamaleno && (!TerrainMaterial || !ReadDetailImageryBounds(*Data, Region, Detail)))
    {
        UE_LOG(LogTemp, Error, TEXT("Terrain material or detail imagery bounds unavailable: %s"), *Path);
        return;
    }
    // The playable scan base is registered near the operator's route-location marker.
    // The DEM supplies geography, not surveyed placement of individual anchors.
    const double BaseHeight = Origin->GetNumberField(TEXT("elevation_m")) + Data->GetNumberField(TEXT("route_elevation_offset_m"));
    FSurface Terrain;
    Terrain.Vertices.Reserve(Width * Height);
    Terrain.UV.Reserve(Width * Height);
    Terrain.LocalUV.Reserve(Width * Height);
    if (bCamaleno) Terrain.NearUV.Reserve(Width * Height);
    const double LongitudeScale = Scale->GetNumberField(TEXT("longitude")) * 100;
    const double LatitudeScale = Scale->GetNumberField(TEXT("latitude")) * 100;
    for (int32 Row = 0; Row < Height; ++Row)
    {
        const double Latitude = (*Latitudes)[Row]->AsNumber();
        const double V = (North - Latitude) / (North - South);
        for (int32 Col = 0; Col < Width; ++Col)
        {
            const double Longitude = (*Longitudes)[Col]->AsNumber();
            const double U = (Longitude - West) / (East - West);
            const double Z = Elevation[Row * Width + Col]->AsNumber();
            if (!FMath::IsFinite(Z))
            {
                UE_LOG(LogTemp, Error, TEXT("Invalid terrain elevation"));
                return;
            }
            Terrain.Vertices.Add(GeographyToSection.TransformPosition(FVector(
                (Longitude - Lon) * LongitudeScale, (Lat - Latitude) * LatitudeScale, (Z - BaseHeight) * 100)));
            Terrain.UV.Add(FVector2D(U, V));
            if (bCamaleno)
            {
                Terrain.LocalUV.Add(FVector2D((Longitude + 4.724011) / 0.0246, (43.147471 - Latitude) / 0.018));
                Terrain.NearUV.Add(FVector2D((Longitude + 4.714786) / 0.00615, (43.140721 - Latitude) / 0.0045));
            }
            else Terrain.LocalUV.Add(ImageryUV(Longitude, Latitude, Detail));
            if (Row < Height - 1 && Col < Width - 1)
            {
                const int32 A = Row * Width + Col;
                Terrain.Quad(A, A + 1, A + Width + 1, A + Width);
            }
        }
    }
    if (!bCamaleno)
    {
        if (SceneCourseIndex == FerrataCourses::Sorrosal) FerrataSorrosalTerrain::Conform(Terrain.Vertices);
        if (SceneCourseIndex == FerrataCourses::Valdeon) FerrataValdeonTerrain::Conform(Terrain.Vertices);
        if (SceneCourseIndex == FerrataCourses::Socueva)
            for (FVector& Vertex : Terrain.Vertices)
                Vertex.Z = FerrataSocuevaChapel::ConformTerrainHeight(Vertex.X, Vertex.Y, Vertex.Z);
        UProceduralMeshComponent* Surface = NewSurface(TEXT("GeoreferencedTerrain"), TerrainMaterial);
        Terrain.Finish(Surface, true);
        UE_LOG(LogTemp, Display, TEXT("%s: %dx%d terrain vertices, datum %.2f m"), *GeographyFilename, Width, Height, BaseHeight);
        if (SceneCourseIndex == FerrataCourses::Sorrosal)
        {
            const FTerrainSurvey Survey(Terrain, Width, Height, GeographyToSection);
            bFittedTerrainBuilt = Surface->GetNumSections() > 0 && FerrataSorrosalWater::Build(*this,
                FerrataSorrosalWater::MakeLayout(), [&Survey](double X, double Y)
                {
                    FSurveySample Sample;
                    return Survey.AtSection(X, Y, Sample) ? Sample.Position.Z : -TNumericLimits<double>::Max();
                }, WetMaterials);
        }
        if (SceneCourseIndex == FerrataCourses::Pandillo)
        {
            const FTerrainSurvey Survey(Terrain, Width, Height, GeographyToSection);
            UMaterialInterface* GroundMaterial = LoadObject<UMaterialInterface>(nullptr,
                TEXT("/Game/Pandillo/Materials/M_PandilloGround.M_PandilloGround"));
            if (!GroundMaterial)
                UE_LOG(LogTemp, Warning, TEXT("Pandillo turnout scan material unavailable, using orthophotos"));
            FSurface Ground = BuildPandilloGround(Survey);
            if (!Ground.Triangles.IsEmpty())
            {
                UProceduralMeshComponent* Turnout = NewSurface(TEXT("PandilloTurnout"),
                    GroundMaterial ? GroundMaterial : TerrainMaterial.Get());
                Ground.Finish(Turnout, true);
                bFittedTerrainBuilt = Surface->GetNumSections() == 1 && Turnout->GetNumSections() == 1;
                TArray<FTransform> Grass[3];
                FRandomStream Random(LandscapeSeed + 602);
                for (int32 I = 0; I < 740; ++I)
                {
                    const double X = Random.FRandRange(PandilloGroundMinX + 30.0, -90.0);
                    const double Y = Random.FRandRange(PandilloGroundMinY + 30.0, PandilloGroundMaxY - 30.0);
                    if (FVector2D(X + 95.0, Y).Size() < 150.0 || Noise(X / 125.0, Y / 125.0, LandscapeSeed) < -0.2f)
                        continue;
                    FSurveySample Sample;
                    if (PandilloGroundSample(Survey, X, Y, Sample))
                        Grass[Random.RandRange(0, 2)].Add(FTransform(FRotator(0, Random.FRandRange(0.0, 360.0), 0),
                            Sample.Position - FVector(0, 0, 1.8), FVector(Random.FRandRange(0.55, 1.18))));
                }
                AddGrassInstances(Grass);
            }
            if (UMaterialInterface* WaterMaterial = LoadObject<UMaterialInterface>(nullptr,
                TEXT("/Game/Pandillo/Materials/M_PandilloWaterfall.M_PandilloWaterfall")))
            {
                FSurface Water = BuildAgualtoWaterfall(Survey);
                if (!Water.Triangles.IsEmpty())
                {
                    UProceduralMeshComponent* Waterfall = NewSurface(TEXT("AgualtoWaterfall"), WaterMaterial);
                    Waterfall->SetCollisionEnabled(ECollisionEnabled::NoCollision);
                    Waterfall->SetCastShadow(false);
                    Water.Finish(Waterfall, false);
                    UE_LOG(LogTemp, Display, TEXT("Pandillo: animated Agualto sheet across %d triangles"), Water.Triangles.Num() / 3);
                }
            }
        }
        if (SceneCourseIndex == FerrataCourses::Valdeon)
        {
            UMaterialInterface* Water = LoadObject<UMaterialInterface>(nullptr,
                TEXT("/Game/Sorrosal/Materials/M_SorrosalWaterSurface.M_SorrosalWaterSurface"));
            if (!Water)
            {
                UE_LOG(LogTemp, Error, TEXT("Valdeon river material missing"));
                return;
            }
            UProceduralMeshComponent* Cares = NewSurface(TEXT("ValdeonCaresRiver"), Water);
            FerrataValdeonTerrain::BuildCares(*Cares);
            bFittedTerrainBuilt = Surface->GetNumSections() > 0 && Cares->GetNumSections() == 1;
            const FTerrainSurvey Survey(Terrain, Width, Height, GeographyToSection);
            TArray<FTransform> Grass[3];
            SampleValdeonBankPlanting(Survey, ValdeonBankTrees, Grass);
            AddGrassInstances(Grass);
        }
        if (SceneCourseIndex == FerrataCourses::Socueva) bFittedTerrainBuilt = Surface->GetNumSections() == 1;
        if (SceneCourseIndex == FerrataCourses::Penarruscos)
        {
            const FTerrainSurvey Survey(Terrain, Width, Height, GeographyToSection);
            const auto GroundHeight = [&Survey](double X, double Y, double& Z)
            {
                return Survey.HeightAtSection(X, Y, Z);
            };
            bFittedTerrainBuilt = Surface->GetNumSections() == 1 && FerrataPenarruscosRiver::Build(*this,
                Directory / TEXT("Geography/penarruscos_deva.json"), TerrainSha1, [&GroundHeight](double X, double Y)
                {
                    double Z = 0.0;
                    return GroundHeight(X, Y, Z) ? Z : -TNumericLimits<double>::Max();
                });
            UMaterialInterface* Rock = LoadObject<UMaterialInterface>(nullptr,
                TEXT("/Game/Penarruscos/Materials/M_PenarruscosLimestone.M_PenarruscosLimestone"));
            if (!Rock)
            {
                UE_LOG(LogTemp, Error, TEXT("Peñarruscos fitted limestone material missing"));
                return;
            }
            UProceduralMeshComponent* Walls = NewSurface(TEXT("PenarruscosLimestone"), Rock);
            const bool bRockBuilt = FerrataPenarruscos::BuildRock(*Walls, GroundHeight);
            TArray<FTransform> Grass[3];
            FSurface Scree;
            SamplePenarruscosApproach(Survey, LandscapeSeed + 211, Grass, Scree);
            AddGrassInstances(Grass);
            if (!Scree.Triangles.IsEmpty())
            {
                UProceduralMeshComponent* LooseStone = NewSurface(TEXT("PenarruscosApproachScree"), Rock);
                LooseStone->SetCollisionEnabled(ECollisionEnabled::NoCollision);
                Scree.Finish(LooseStone, false);
            }
            FerrataPenarruscosVillage::FBuildConfig Village;
            Village.GeographyToSection = GeographyToSection;
            Village.ExpectedTerrainSHA1 = TerrainSha1;
            bFittedRockBuilt = bRockBuilt && FerrataPenarruscosVillage::Build(*this, *RootComponent, Village);
        }
        return;
    }
    UMaterialInterface* Material = nullptr;
    UMaterialInterface* Foreground = ScannedCliff && !bUpperSection
        ? LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Materials/M_CamalenoForeground.M_CamalenoForeground"))
        : nullptr;
    bool bJoinedTransition=false;
    if (bUpperSection && ScannedCliff && ScannedCliff->HasTransition())
    {
        vf::CutRectangle Rect;
        if (ReadTransitionCut(Path,GeographyToSection,Rect))
        {
            Terrain.CutRectangle(Rect);
            bJoinedTransition=true;
        }
        else UE_LOG(LogTemp,Warning,TEXT("Upper rock footprint does not match current terrain/transform; retaining complete terrain"));
    }
    if (bUpperSection && !bJoinedTransition)
        Material = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Materials/M_CamalenoUpperRockTrial.M_CamalenoUpperRockTrial"));
    if (Foreground) Material = Foreground;
    if (!Material)
        Material = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Materials/M_CamalenoGeographyDetail.M_CamalenoGeographyDetail"));
    UProceduralMeshComponent* Surface = NewSurface(TEXT("RealCamalenoGeography"), Material);
    if (bUpperSection && !bJoinedTransition)
        if (UMaterialInstanceDynamic* Trial = Cast<UMaterialInstanceDynamic>(Surface->GetMaterial(0)))
            Trial->SetScalarParameterValue(TEXT("SectionRockStrength"), 1.f);
    FerrataCamalenoRidge::FMesh Ridge;
    if (bRefineRidge && FerrataCamalenoRidge::Build(TerrainSha1, Width, Height, BaseHeight,
            Terrain.Vertices, Terrain.UV, Terrain.LocalUV, Terrain.NearUV, Terrain.Triangles, Ridge))
    {
        // Keep the complete coarse grid for shading, road fitting and the other local terrain queries.
        Terrain.Finish(Surface, true, 0, &Ridge.OutsideTriangles);
        const auto& CoarseVertices = Surface->GetProcMeshSection(0)->ProcVertexBuffer;
        FSurface DetailSurface;
        DetailSurface.Vertices = MoveTemp(Ridge.Vertices);
        DetailSurface.Triangles = MoveTemp(Ridge.Triangles);
        DetailSurface.UV = MoveTemp(Ridge.UV);
        DetailSurface.LocalUV = MoveTemp(Ridge.LocalUV);
        DetailSurface.NearUV = MoveTemp(Ridge.NearUV);
        DetailSurface.BuildBasis(DetailSurface.PreservedNormals, DetailSurface.PreservedTangents);
        for (const FIntPoint& Pair : Ridge.BoundaryPairs)
        {
            DetailSurface.PreservedNormals[Pair.X] = CoarseVertices[Pair.Y].Normal;
            DetailSurface.PreservedTangents[Pair.X] = CoarseVertices[Pair.Y].Tangent;
        }
        Surface->SetMaterial(1, Surface->GetMaterial(0));
        DetailSurface.Finish(Surface, true, 1);
        UE_LOG(LogTemp, Display, TEXT("Camaleno ridge: %d IGN triangles, %d matched edge vertices"),
            DetailSurface.Triangles.Num() / 3, Ridge.BoundaryPairs.Num());
    }
    else
    {
        Terrain.Finish(Surface, true);
        if (bRefineRidge) UE_LOG(LogTemp, Warning, TEXT("Camaleno ridge data unavailable; using the original terrain"));
    }
    UE_LOG(LogTemp, Display, TEXT("Real Camaleno terrain: %dx%d vertices, route datum %.2f m"), Width, Height, BaseHeight);
    if (!ScannedCliff || bUpperSection) return;

    if (const FProcMeshSection* TerrainSection = Surface->GetProcMeshSection(0))
        if (UMaterialInterface* RoadMaterial = LoadObject<UMaterialInterface>(nullptr,
            TEXT("/Game/Materials/M_CamalenoRoad.M_CamalenoRoad")))
        {
            UProceduralMeshComponent* Road = NewSurface(TEXT("CamalenoRoadSurface"), RoadMaterial);
            const int32 Triangles = FerrataCamalenoRoad::Build(*Road, *TerrainSection, Width, Height);
            UE_LOG(LogTemp, Display, TEXT("VIA FERRATA: Camaleno PNOA road surface built with %d triangles"), Triangles);
        }

    if (UMaterialInterface* Limestone = LoadObject<UMaterialInterface>(nullptr,
        TEXT("/Game/Penarruscos/Materials/M_PenarruscosLimestone.M_PenarruscosLimestone")))
    {
        const FTerrainSurvey Survey(Terrain, Width, Height, GeographyToSection);
        const auto GroundHeight = [&Survey](double X, double Y, double& Z)
        {
            return Survey.HeightAtSection(X, Y, Z);
        };
        UProceduralMeshComponent* FieldBoundary = NewSurface(TEXT("CamalenoFieldBoundary"), Limestone);
        const int32 Triangles = FerrataCamalenoFieldBoundary::Build(*FieldBoundary, GroundHeight);
        UE_LOG(LogTemp, Display, TEXT("Camaleno field boundary: %d fitted display triangles"), Triangles);
    }

    UMaterialInterface* GroundMaterial = Foreground ? Foreground : LoadObject<UMaterialInterface>(nullptr,
        TEXT("/Game/Materials/M_CamalenoStartingGround.M_CamalenoStartingGround"));
    if (!GroundMaterial) return;
    FSurface Ground = BuildStartingGround(Terrain, Width, Height);
    if (Ground.Vertices.IsEmpty()) return;

    UProceduralMeshComponent* GroundMesh = NewSurface(TEXT("StartingGroundSurface"), GroundMaterial);
    GroundMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    GroundMesh->SetCastShadow(false);
    if (Foreground)
        if (UMaterialInstanceDynamic* GroundInstance = Cast<UMaterialInstanceDynamic>(GroundMesh->GetMaterial(0)))
            GroundInstance->SetScalarParameterValue(TEXT("StartingGroundCoverage"), 1.f);
    Ground.Finish(GroundMesh, false);
    bStartingGroundBuilt = true;
    UE_LOG(LogTemp, Display, TEXT("VIA FERRATA: contoured starting ground built with %d triangles"), Ground.Triangles.Num() / 3);

    if (Foreground && DressingGrass)
    {
        UMaterialInterface* StoneMaterial = LoadObject<UMaterialInterface>(nullptr,
            TEXT("/Game/Penarruscos/Materials/M_PenarruscosLimestone.M_PenarruscosLimestone"));
        if (!StoneMaterial) StoneMaterial = LimestoneMaterial.Get();
        UProceduralMeshComponent* Stones = NewSurface(TEXT("CamalenoLimestoneScree"), StoneMaterial);
        Stones->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        const FTerrainSurvey TerrainSurvey(Terrain, Width, Height, GeographyToSection);
        const FTerrainSurvey StartingSurvey(Ground, StartingGroundSide, StartingGroundSide, FTransform::Identity);
        const auto TerrainHeight = [&TerrainSurvey](double X, double Y, double& Z)
        {
            return TerrainSurvey.HeightAtSection(X, Y, Z);
        };
        const auto StartingGroundHeight = [&StartingSurvey](double X, double Y, double& Z)
        {
            return StartingSurvey.HeightAtSection(X, Y, Z);
        };
        const auto CliffFront = [this](double Y, double Z, float& X)
        {
            return ScannedCliff->SampleRockX(static_cast<float>(Y), static_cast<float>(Z), X);
        };
        UProceduralMeshComponent* Toe = NewSurface(TEXT("CamalenoCliffToe"), StoneMaterial);
        const int32 ToeFaces = FerrataCamalenoCliffToe::Build(*Toe, TerrainHeight, StartingGroundHeight, CliffFront);
        UE_LOG(LogTemp, Display, TEXT("Camaleno cliff toe: %d fitted display triangles"), ToeFaces);
        TArray<FTransform> BankGrass;
        FerrataCamalenoDressing::Build(*Stones, TerrainHeight, StartingGroundHeight, CliffFront, *DressingGrass, BankGrass);
        const auto AddBankCover = [this](FName Name, UStaticMesh* Mesh, const TArray<FTransform>& Instances,
            int32 FadeStart, int32 FadeEnd, bool bShadow)
        {
            if (!Mesh || Instances.IsEmpty()) return;
            auto* Cover = NewObject<UHierarchicalInstancedStaticMeshComponent>(this, Name);
            Cover->SetupAttachment(RootComponent);
            Cover->SetMobility(EComponentMobility::Static);
            Cover->SetStaticMesh(Mesh);
            Cover->SetCollisionEnabled(ECollisionEnabled::NoCollision);
            Cover->SetCastShadow(bShadow);
            Cover->SetCullDistances(FadeStart, FadeEnd);
            Cover->RegisterComponent();
            AddInstanceComponent(Cover);
            Cover->AddInstances(Instances, false, false, false);
        };
        UStaticMesh* Tuft = LoadObject<UStaticMesh>(nullptr,
            TEXT("/Game/Scans/Grass/SM_GrassMedium01_C.SM_GrassMedium01_C"));
        AddBankCover(TEXT("CamalenoBankGrass"), Tuft, BankGrass, 3800, 5400, false);

        TArray<FTransform> Scrub;
        if (UStaticMesh* Shrub = LoadObject<UStaticMesh>(nullptr,
            TEXT("/Game/Scans/Vegetation/SM_TreeSmall02.SM_TreeSmall02")))
        {
            FerrataCamalenoDressing::BuildBankScrub(TerrainHeight, StartingGroundHeight, Shrub->GetBoundingBox(), Scrub);
            AddBankCover(TEXT("CamalenoBankScrub"), Shrub, Scrub, 4600, 6400, true);
            const int32 CanopyCount = FerrataCamalenoCanopy::Build(*this, *RootComponent, *Shrub, TerrainHeight);
            UE_LOG(LogTemp, Display, TEXT("Camaleno approach: %d PNOA-fitted broadleaf crowns"), CanopyCount);
            const int32 PastureCount = FerrataCamalenoPastureDressing::Build(*this, *RootComponent, *Shrub, TerrainHeight);
            UE_LOG(LogTemp, Display, TEXT("Camaleno pasture: %d fitted roadside crowns"), PastureCount);
        }
        UE_LOG(LogTemp, Display, TEXT("Camaleno bank: %d fitted ground-cover tufts and %d scrub crowns"), BankGrass.Num(), Scrub.Num());
    }
}

void AFerrataEnvironment::BuildWoodland(const FString& PlacementPath)
{
    FString Source;
    TSharedPtr<FJsonObject> Data;
    if (!FFileHelper::LoadFileToString(Source, *PlacementPath) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Source), Data) || !Data.IsValid()) return;
    UStaticMesh* Tree = LoadObject<UStaticMesh>(nullptr, TEXT("/Game/Scans/Vegetation/SM_TreeSmall02.SM_TreeSmall02"));
    if (!Tree) return;
    auto* Woodland = NewObject<UHierarchicalInstancedStaticMeshComponent>(this, TEXT("PNOAWoodland"));
    Woodland->SetupAttachment(RootComponent);
    Woodland->SetMobility(EComponentMobility::Static);
    Woodland->SetStaticMesh(Tree);
    Woodland->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Woodland->SetCastShadow(true);
    Woodland->RegisterComponent();
    AddInstanceComponent(Woodland);
    TArray<FTransform> Instances;
    for (const TSharedPtr<FJsonValue>& Value : Data->GetArrayField(TEXT("trees")))
    {
        const TSharedPtr<FJsonObject> Entry = Value->AsObject();
        const FVector Position(Entry->GetNumberField(TEXT("x")), Entry->GetNumberField(TEXT("y")), Entry->GetNumberField(TEXT("z")));
        const double Scale = Entry->GetNumberField(TEXT("scale"));
        Instances.Add(FTransform(
            GeographyToSection.TransformRotation(FRotator(0, Entry->GetNumberField(TEXT("yaw")), 0).Quaternion()),
            GeographyToSection.TransformPosition(Position), FVector(Scale)));
    }
    // Local experiment only: one inspection tree first; eight requires an explicit second flag.
    if (!bTerrainPreviewOnly && SceneCourseIndex == FerrataCourses::Camaleno && FParse::Param(FCommandLine::Get(), TEXT("VFBroadCanopy")))
    {
        int32 TrialCount = 1;
        FParse::Value(FCommandLine::Get(), TEXT("VFBroadCanopyCount="), TrialCount);
        if (TrialCount != 1 && TrialCount != 8)
        {
            UE_LOG(LogTemp, Warning, TEXT("VFBroadCanopyCount supports only 1 or 8; using single-tree inspection."));
            TrialCount = 1;
        }
        UStaticMesh* Canopy = LoadObject<UStaticMesh>(nullptr, TEXT("/Game/Scans/CanopyTrial/SM_JacarandaTrial.SM_JacarandaTrial"));
        const double Height = Canopy ? Canopy->GetBounds().BoxExtent.Z * 2 : 0;
        if (!Canopy || Height < 1800 || Height > 2100 || Canopy->GetStaticMaterials().Num() != 3)
        {
            UE_LOG(LogTemp, Error, TEXT("Broad canopy trial unavailable: run import_jacaranda.py and inspect its metadata. Keeping accepted woodland."));
        }
        else
        {
            const FVector Vista = FRotator(0, -110, 0).Vector();
            TArray<int32> Candidates, Selected;
            for (int32 Index = 0; Index < Instances.Num(); ++Index)
            {
                const FVector Position = Instances[Index].GetLocation();
                const double Distance = Position.Size2D();
                if (Distance >= 6000 && Distance <= 25000 &&
                    FVector::DotProduct(Position.GetSafeNormal2D(), Vista) >= FMath::Cos(FMath::DegreesToRadians(35.f)))
                    Candidates.Add(Index);
            }
            Candidates.Sort([&Instances](int32 A, int32 B) {
                const double DA = Instances[A].GetLocation().SizeSquared2D();
                const double DB = Instances[B].GetLocation().SizeSquared2D();
                return DA == DB ? A < B : DA < DB;
            });
            for (int32 Index : Candidates)
            {
                bool bSeparated = true;
                for (int32 Other : Selected)
                    bSeparated &= FVector::DistSquared2D(Instances[Index].GetLocation(), Instances[Other].GetLocation()) >= FMath::Square(2000.0);
                if (bSeparated) Selected.Add(Index);
                if (Selected.Num() == TrialCount) break;
            }
            if (Selected.Num() == TrialCount)
            {
                auto* Trial = NewObject<UHierarchicalInstancedStaticMeshComponent>(this, TEXT("BroadCanopyTrial"));
                Trial->SetupAttachment(RootComponent);
                Trial->SetMobility(EComponentMobility::Static);
                Trial->SetStaticMesh(Canopy);
                Trial->SetCollisionEnabled(ECollisionEnabled::NoCollision);
                Trial->SetCastShadow(true);
                Trial->SetCullDistances(30000, 35000);
                Trial->RegisterComponent();
                AddInstanceComponent(Trial);
                TArray<FTransform> CanopyInstances, Retained;
                for (int32 Index = 0; Index < Instances.Num(); ++Index)
                {
                    if (!Selected.Contains(Index)) { Retained.Add(Instances[Index]); continue; }
                    FTransform Placement = Instances[Index];
                    Placement.SetScale3D(FVector(0.8)); // Authored mature tree: about15.6m high,19.5m wide.
                    CanopyInstances.Add(Placement);
                    UE_LOG(LogTemp, Display, TEXT("Broad canopy source index %d: root %s, horizontal distance %.1fm"),
                        Index, *Placement.GetLocation().ToString(), Placement.GetLocation().Size2D()/100);
                }
                Trial->AddInstances(CanopyInstances, false, false, false);
                Instances = MoveTemp(Retained);
                UE_LOG(LogTemp, Display, TEXT("VFBroadCanopy: %d Jacaranda replacements; approximate nonlocal species, no accepted placement file changed."), TrialCount);
            }
            else UE_LOG(LogTemp, Warning, TEXT("Broad canopy trial found only %d separated sites; keeping accepted woodland."), Selected.Num());
        }
    }
    if (SceneCourseIndex == FerrataCourses::Valdeon)
    {
        UE_LOG(LogTemp, Display, TEXT("Valdeon: %d near-bank tree roots fitted to the rendered terrain"), ValdeonBankTrees.Num());
        Instances.Append(MoveTemp(ValdeonBankTrees));
    }
    Woodland->AddInstances(Instances, false, false, false);
    if (SceneCourseIndex == FerrataCourses::Camaleno && !bTerrainPreviewOnly)
    {
        const int32 DistantCrowns = FerrataCamalenoValleyCanopy::Build(*this, *RootComponent, *Tree, GeographyToSection);
        UE_LOG(LogTemp, Display, TEXT("Camaleno valley: %d surveyed woodland crowns"), DistantCrowns);
    }
    UE_LOG(LogTemp, Display, TEXT("PNOA woodland: %d authored tree instances"), Instances.Num());
}

void AFerrataEnvironment::BuildGrass(const TCHAR* Filename, int32 MaxInstances, double RadiusCm, FGrassInstances* DressingGrass)
{
    FString Source;
    TSharedPtr<FJsonObject> Data;
    if (!FFileHelper::LoadFileToString(Source, *(FPaths::ProjectContentDir() / TEXT("Geography") / Filename)) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Source), Data)) return;
    const TArray<TSharedPtr<FJsonValue>>* Entries = nullptr;
    if (!Data->TryGetArrayField(TEXT("instances"), Entries) || Entries->Num() > MaxInstances)
    {
        UE_LOG(LogTemp, Error, TEXT("Invalid near-field grass placement data"));
        return;
    }
    TArray<FTransform> Instances[3];
    for (const TSharedPtr<FJsonValue>& Value : *Entries)
    {
        const TSharedPtr<FJsonObject> Entry = Value->AsObject();
        double X, Y, Z, Yaw, Scale, Variant;
        if (!Entry.IsValid() || !Entry->TryGetNumberField(TEXT("x"), X) || !Entry->TryGetNumberField(TEXT("y"), Y) ||
            !Entry->TryGetNumberField(TEXT("z"), Z) || !Entry->TryGetNumberField(TEXT("yaw"), Yaw) ||
            !Entry->TryGetNumberField(TEXT("scale"), Scale) || !Entry->TryGetNumberField(TEXT("variant"), Variant) ||
            !FMath::IsFinite(X) || !FMath::IsFinite(Y) || !FMath::IsFinite(Z) || !FMath::IsFinite(Yaw) ||
            !FMath::IsFinite(Scale) || !FMath::IsFinite(Variant) || Scale < 0.5 || Scale > 1.5 ||
            Variant < 0 || Variant > 2 || Variant != FMath::FloorToDouble(Variant) || X*X+Y*Y > FMath::Square(RadiusCm))
        {
            UE_LOG(LogTemp, Error, TEXT("Invalid near-field grass instance"));
            return;
        }
        Instances[static_cast<int32>(Variant)].Add(FTransform(
            GeographyToSection.TransformRotation(FRotator(0, Yaw, 0).Quaternion()),
            GeographyToSection.TransformPosition(FVector(X,Y,Z)), FVector(Scale)));
    }
    if (DressingGrass)
        for (int32 Variant = 0; Variant < 3; ++Variant)
            Instances[Variant].Append(MoveTemp((*DressingGrass)[Variant]));
    AddGrassInstances(Instances);
    UE_LOG(LogTemp, Display, TEXT("%s: %d terrain-fitted grass tufts"), Filename, Entries->Num());
}

void AFerrataEnvironment::AddGrassInstances(const FGrassInstances& Instances)
{
    for (int32 Variant = 0; Variant < 3; ++Variant)
    {
        const FString Name = FString::Printf(TEXT("SM_GrassMedium01_%c"), TEXT('A') + Variant);
        UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, *(TEXT("/Game/Scans/Grass/") + Name + TEXT(".") + Name));
        if (!Mesh) return;
        auto* Grass = NewObject<UHierarchicalInstancedStaticMeshComponent>(this, FName(*FString::Printf(TEXT("MeadowGrass%d"), Variant)));
        Grass->SetupAttachment(RootComponent);
        Grass->SetMobility(EComponentMobility::Static);
        Grass->SetStaticMesh(Mesh);
        Grass->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Grass->SetCastShadow(true);
        Grass->SetCullDistances(4500, 8000);
        Grass->RegisterComponent();
        AddInstanceComponent(Grass);
        Grass->AddInstances(Instances[Variant], false, false, false);
    }
}

void AFerrataEnvironment::BuildRoute(const TArray<FVector>& Holds, const TArray<int32>& Kinds, const TArray<int32>& Anchors)
{
    BuildPlacedRoute(Holds, Kinds, Anchors, nullptr);
}

void AFerrataEnvironment::BuildPlacedRoute(const TArray<FVector>& Holds, const TArray<int32>& Kinds,
                                           const TArray<int32>& Anchors, const FFerrataHardwarePlacement* Placement,
                                           const TArray<double>& SpanSagCm)
{
    CableFittings->ClearAllMeshSections();
    WireRope->ClearAllMeshSections();
    for (UProceduralMeshComponent* SpanMesh : OtherWireSpans) SpanMesh->DestroyComponent();
    OtherWireSpans.Reset();
    Staples->ClearAllMeshSections();
    LooseStaples->ClearAllMeshSections();
    CableSpans.Reset();
    FSurface Sound, Loose;
    const double StapleRadiusCm = SceneCourseIndex == FerrataCourses::Camaleno ? 0.90 : 0.80;
    for (int32 I = 0; I < Holds.Num(); ++I)
    {
        const vf::HoldKind Kind = Kinds.IsValidIndex(I) ? static_cast<vf::HoldKind>(Kinds[I]) : vf::HoldKind::Safe;
        if (Kind == vf::HoldKind::Missing || Kind == vf::HoldKind::Rock) continue;
        FSurface& Mesh = Kind == vf::HoldKind::Loose ? Loose : Sound;
        if (const auto* Staple = Placement ? Placement->Staples.Find(I) : nullptr)
        {
            if (Staple->bDrawStaple)
                AddStaple(Mesh, Staple->GripCenter, Staple->YawDegrees, Staple->LeftDepthCm, Staple->RightDepthCm,
                    Staple->GripWidthCm, StapleRadiusCm);
            continue;
        }
        const FVector P = Holds[I];
        float LeftRockX = P.X + 57, RightRockX = P.X + 57;
        if (ScannedCliff)
        {
            ScannedCliff->SampleRockX(P.Y - 23, P.Z, LeftRockX);
            ScannedCliff->SampleRockX(P.Y + 23, P.Z, RightRockX);
        }
        AddStaple(Mesh, P, 0.0, LeftRockX - P.X + 8.0, RightRockX - P.X + 8.0, 32.0, StapleRadiusCm);
    }
    if (SceneCourseIndex == FerrataCourses::Socueva)
        for (const auto& Staple : vf::socueva::AlternateStaples())
            AddStaple(Sound, ToUnrealVector(Staple.grip), Staple.yaw, Staple.leftDepth, Staple.rightDepth,
                Staple.width, StapleRadiusCm);
    if (!Sound.Triangles.IsEmpty()) Sound.Finish(Staples, false);
    if (!Loose.Triangles.IsEmpty()) Loose.Finish(LooseStaples, false);

    FVector Previous;
    TOptional<FVector> PreviousMount;
    TArray<int32> PlacedAnchorRows;
    bool bHasPrevious = false;
    const double CableRadiusCm = SceneCourseIndex == FerrataCourses::Pandillo ? 0.50 : FFerrataCableSpan::OuterRadiusCm;
    for (int32 Index : Anchors)
    {
        if (!Holds.IsValidIndex(Index)) continue;
        const auto* Anchor = Placement ? Placement->Anchors.Find(Index) : nullptr;
        const FVector CablePoint = Anchor ? Anchor->CablePoint : Holds[Index] + CableOffset();
        FVector Embed;
        if (Anchor) Embed = Anchor->RockMount;
        else
        {
            float RockX = CablePoint.X + 49;
            if (ScannedCliff) ScannedCliff->SampleRockX(CablePoint.Y, CablePoint.Z, RockX);
            Embed = FVector(RockX + 6, CablePoint.Y, CablePoint.Z);
        }
        const bool bBridgePortal = SceneCourseIndex == FerrataCourses::Valdeon
            && (Index == vf::valdeon::BridgeFirst(0) || Index == vf::valdeon::BridgeLast(0)
                || Index == vf::valdeon::BridgeFirst(1) || Index == vf::valdeon::BridgeLast(1));
        TOptional<FVector> Mount;
        if (!bBridgePortal) Mount = Embed;
        if (bHasPrevious)
        {
            const int32 SpanIndex = CableSpans.Num();
            const double Sag = SpanSagCm.IsValidIndex(SpanIndex) ? SpanSagCm[SpanIndex] : 0.0;
            CableSpans.Add({Previous, CablePoint, CableRadiusCm, Sag, PreviousMount, Mount});
        }
        Previous = CablePoint;
        PreviousMount = Mount;
        PlacedAnchorRows.Add(Index);
        bHasPrevious = true;
    }
    const auto IsSorrosalBridgeAnchor = [&](int32 Anchor)
    {
        return SceneCourseIndex == FerrataCourses::Sorrosal && vf::sorrosal::IsBridge(PlacedAnchorRows[Anchor]);
    };
    FSurface Fittings;
    if (CableSpans.IsEmpty() && PreviousMount.IsSet() && !IsSorrosalBridgeAnchor(0))
        AddRockFitting(Fittings, Previous, PreviousMount.GetValue(), FVector::UpVector);
    FRopeFrame RopeFrame;
    double CableLength = 0;
    for (int32 I = 0; I < CableSpans.Num(); ++I)
    {
        const FFerrataCableSpan& Span = CableSpans[I];
        FVector StartAxis = Span.Tangent(0.0), EndAxis = Span.Tangent(1.0);
        if (I > 0) StartAxis = RopeJointAxis(CableSpans[I - 1].Tangent(1.0), StartAxis);
        if (I + 1 < CableSpans.Num()) EndAxis = RopeJointAxis(EndAxis, CableSpans[I + 1].Tangent(0.0));
        if (I == 0 && Span.StartMount.IsSet() && !IsSorrosalBridgeAnchor(I))
            AddRockFitting(Fittings, Span.Start, Span.StartMount.GetValue(), StartAxis);
        if (Span.EndMount.IsSet() && !IsSorrosalBridgeAnchor(I + 1))
            AddRockFitting(Fittings, Span.End, Span.EndMount.GetValue(), EndAxis);
        FSurface CableSurface;
        const bool bIndividualWires = SceneCourseIndex < FerrataCourses::Valdeon
            || (SceneCourseIndex == FerrataCourses::Penarruscos && I < 3);
        CableLength += AddWireRope(CableSurface, Span, CableLength, StartAxis, EndAxis, RopeFrame, bIndividualWires);
        if (CableSurface.Triangles.IsEmpty()) continue;

        // Separate bounds let the renderer cull spans on the far side of the
        // wall while keeping every wire at climbing distance.
        UProceduralMeshComponent* SpanMesh = WireRope.Get();
        if (I > 0)
        {
            SpanMesh = NewObject<UProceduralMeshComponent>(this, NAME_None, RF_Transient);
            SpanMesh->SetupAttachment(RootComponent);
            SpanMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
            SpanMesh->SetMaterial(0, WireRope->GetMaterial(0));
            SpanMesh->RegisterComponent();
            AddInstanceComponent(SpanMesh);
            OtherWireSpans.Add(SpanMesh);
        }
        CableSurface.Finish(SpanMesh, false);
    }
    if (!Fittings.Triangles.IsEmpty()) Fittings.Finish(CableFittings, false);
    if (SceneCourseIndex == FerrataCourses::Socueva) BuildSocuevaAlternateCable();
}

void AFerrataEnvironment::BuildSocuevaAlternateCable()
{
    const auto& Anchors = vf::socueva::AlternateAnchors();
    TArray<FFerrataCableSpan, TInlineAllocator<3>> Spans;
    for (std::size_t Index = 0; Index < Anchors.size(); ++Index)
    {
        const FVector Cable = ToUnrealVector(Anchors[Index].cable);
        if (Index > 0) Spans.Add({ToUnrealVector(Anchors[Index - 1].cable), Cable});
    }

    // The left branch shares the fork landscape. Only the direct line enters the playable cable list.
    FRopeFrame Frame;
    FSurface Branch, Fittings;
    double Length = 0.0;
    for (int32 Index = 0; Index < Spans.Num(); ++Index)
    {
        const auto& Span = Spans[Index];
        const FVector Start = Index == 0 ? Span.Tangent(0) : RopeJointAxis(Spans[Index - 1].Tangent(1), Span.Tangent(0));
        const FVector End = Index + 1 == Spans.Num() ? Span.Tangent(1) : RopeJointAxis(Span.Tangent(1), Spans[Index + 1].Tangent(0));
        if (Index == 0) AddRockFitting(Fittings, Span.Start, ToUnrealVector(Anchors[0].mount), Start);
        AddRockFitting(Fittings, Span.End, ToUnrealVector(Anchors[Index + 1].mount), End);
        Length += AddWireRope(Branch, Span, Length, Start, End, Frame, false);
    }
    UProceduralMeshComponent* Mesh = NewSurface(TEXT("SocuevaK4Cable"), WireRope->GetMaterial(0));
    Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Branch.Finish(Mesh, false);
    if (!Fittings.Triangles.IsEmpty()) Fittings.Finish(CableFittings, false, 1);
    OtherWireSpans.Add(Mesh);
}

void AFerrataEnvironment::SetWeather(float StormAmount, float WindStrength)
{
    const float PreviousStorm = Storm;
    Storm = FMath::Clamp(StormAmount, 0.0f, 1.0f);
    if (ScannedCliff) ScannedCliff->SetWetness(Storm);
    Wind = FMath::Clamp(WindStrength, -1.0f, 1.0f);
    if (WeatherCloudMaterial && Storm != PreviousStorm)
    {
        const float RainClouds = FMath::SmoothStep(0.08f, 0.68f, Storm);
        WeatherCloudMaterial->SetScalarParameterValue(CloudCoverageParameter, ClearCloudCoverage + 0.39f * RainClouds);
        WeatherCloudMaterial->SetScalarParameterValue(CloudDensityParameter, ClearCloudDensity * (1.0f + 1.4f * RainClouds));
        Clouds->SetLayerBottomAltitude(FMath::Lerp(ClearCloudBaseKm, 0.58f, RainClouds));
    }
    const bool bCamaleno = SceneCourseIndex == FerrataCourses::Camaleno;
    Sun->SetIntensity(FMath::Lerp(bCamaleno ? 65000.0f : 60000.0f, 13000.0f, Storm));
    const FLinearColor ClearLight = bCamaleno ? FLinearColor(1.0f,0.92f,0.78f) : FLinearColor(0.96f,0.98f,1.0f);
    Sun->SetLightColor(FMath::Lerp(ClearLight, FLinearColor(0.76f,0.84f,1.0f), Storm));
    Sun->SetLightSourceAngle(Storm>0.08f?6.5f:0.65f);
    Fog->SetFogDensity(FMath::Lerp(0.002f, 0.009f, Storm));
    Fog->SetFogHeightFalloff(0.22f);
    Fog->SetRelativeLocation(FVector(0, 0, FMath::Lerp(-21000.0f, -12500.0f, Storm)));
    // Secondary height is relative to the moving fog component; retain local Z=0.
    Fog->SetSecondFogHeightOffset(-Fog->GetRelativeLocation().Z);
    if (bCamaleno && Storm != PreviousStorm)
    {
        // Build aerial perspective through the distant ridges while keeping the wall clear.
        Fog->SetSecondFogDensity(FMath::Lerp(0.00235f, 0.00365f, Storm));
        if (USkyAtmosphereComponent* Atmosphere = FindComponentByClass<USkyAtmosphereComponent>())
        {
            // Let the low clouds and valley mist provide distance cues in rain.
            const float WetBlend = FMath::SmoothStep(0.02f, 0.68f, Storm);
            Atmosphere->SetAerialPespectiveViewDistanceScale(FMath::Lerp(2.6f, 1.0f, WetBlend));
        }
    }
    Rain->SetVisibility(Storm > 0.08f);
    for (UMaterialInstanceDynamic* Material : WetMaterials) Material->SetScalarParameterValue(TEXT("Wetness"), Storm);
}

void AFerrataEnvironment::TriggerRockfall(FVector AbovePosition)
{
    TriggerRockfallFromFace(AbovePosition, FVector::ForwardVector);
}

void AFerrataEnvironment::ResetRockfall()
{
    Rockfall = FerrataRockfall::FEvent{};
    for (UProceduralMeshComponent* Mesh : RockfallMeshes)
        Mesh->SetVisibility(false);
}

void AFerrataEnvironment::TriggerRockfallFromFace(FVector Origin, FVector IntoWall)
{
    if (Origin.ContainsNaN() || IntoWall.ContainsNaN()) return;
    if (RockfallMeshes.IsEmpty())
    {
        UMaterialInstanceDynamic* Stone = LimestoneMaterial ? UMaterialInstanceDynamic::Create(LimestoneMaterial, this) : nullptr;
        if (Stone)
        {
            Stone->SetScalarParameterValue(TEXT("Wetness"), Storm);
            WetMaterials.Add(Stone);
        }
        for (int32 I = 0; I < FerrataRockfall::MaxFragments; ++I)
        {
            UProceduralMeshComponent* Mesh = NewObject<UProceduralMeshComponent>(this,
                FName(*FString::Printf(TEXT("RockfallFragment%d"), I)));
            Mesh->SetupAttachment(RootComponent);
            Mesh->SetMobility(EComponentMobility::Movable);
            Mesh->SetCastShadow(I < FerrataRockfall::MainFragments);
            Mesh->SetVisibility(false);
            if (Stone) Mesh->SetMaterial(0, Stone);
            FerrataRockfall::BuildFragmentMesh(*Mesh, I);
            Mesh->RegisterComponent();
            AddInstanceComponent(Mesh);
            RockfallMeshes.Add(Mesh);
        }
    }
    else ResetRockfall();

    const FTransform& Frame = GetActorTransform();
    const FCollisionQueryParams Query(SCENE_QUERY_STAT(FerrataRockfallOrigin), true,
        UGameplayStatics::GetPlayerPawn(this, 0));
    const auto FindFace = [&](const FVector& Point, const FVector& Forward, double& Distance)
    {
        if (SampleClimbingSurface(Point, Forward, Distance)) return true;
        FHitResult Hit;
        if (!GetWorld()->LineTraceSingleByChannel(Hit, Frame.TransformPosition(Point - Forward * 110.0),
            Frame.TransformPosition(Point + Forward * 240.0), ECC_Visibility, Query)) return false;
        Distance = FVector::DotProduct(Frame.InverseTransformPosition(Hit.ImpactPoint) - Point, Forward);
        return true;
    };
    FerrataRockfall::Begin(Rockfall, Origin, IntoWall, LandscapeSeed + SceneCourseIndex * 61, FindFace);
    UE_LOG(LogTemp, Display, TEXT("Rockfall: %d fragments, %d sampled above-face releases near %s"),
        FerrataRockfall::MainFragments, Rockfall.FittedOrigins, *Origin.ToCompactString());
}

void AFerrataEnvironment::UpdateRockfall(float DeltaSeconds)
{
    if (!Rockfall.bActive) return;
    const FTransform& Frame = GetActorTransform();
    const FCollisionQueryParams Query(SCENE_QUERY_STAT(FerrataRockfallSurface), true,
        UGameplayStatics::GetPlayerPawn(this, 0));
    const double Scale = Frame.GetMaximumAxisScale();
    const auto Sweep = [&](const FVector& Start, const FVector& End, double Radius, FerrataRockfall::FImpact& Impact)
    {
        FHitResult Hit;
        if (!GetWorld()->SweepSingleByChannel(Hit, Frame.TransformPosition(Start), Frame.TransformPosition(End),
            FQuat::Identity, ECC_Visibility, FCollisionShape::MakeSphere(Radius * Scale), Query)) return false;
        Impact.Normal = Frame.InverseTransformVectorNoScale(Hit.ImpactNormal).GetSafeNormal();
        if (Impact.Normal.IsNearlyZero()) return false;
        Impact.Center = Frame.InverseTransformPosition(Hit.Location);
        if (Hit.bStartPenetrating) Impact.Center += Impact.Normal * (Hit.PenetrationDepth / Scale + 0.6);
        Impact.Contact = Hit.bStartPenetrating ? Impact.Center - Impact.Normal * Radius
            : Frame.InverseTransformPosition(Hit.ImpactPoint);
        Impact.T = Hit.Time;
        return true;
    };
    FerrataRockfall::Update(Rockfall, DeltaSeconds, Sweep);
    for (int32 I = 0; I < RockfallMeshes.Num(); ++I)
    {
        UProceduralMeshComponent* Mesh = RockfallMeshes[I];
        const FerrataRockfall::FFragment& Fragment = Rockfall.Fragments[I];
        if (Fragment.bVisible)
        {
            Mesh->SetRelativeTransform(FTransform(Fragment.Rotation, Fragment.Position, FVector(Fragment.Radius)));
            if (!Mesh->IsVisible()) Mesh->SetVisibility(true);
        }
        else if (Mesh->IsVisible()) Mesh->SetVisibility(false);
    }
    if (!Rockfall.bActive)
        UE_LOG(LogTemp, Display, TEXT("Rockfall finished: %d surface contacts, %d breakup chips"),
            Rockfall.Impacts, Rockfall.ChipsReleased);
}

void AFerrataEnvironment::SetInsects(bool bActive, FVector EyeLocation, FRotator ViewRotation)
{
    if (!bActive)
    {
        if (bInsectsActive)
        {
            InsectBodies->SetVisibility(false);
            InsectWings->SetVisibility(false);
            InsectBodies->ClearInstances();
            InsectWings->ClearInstances();
        }
        bInsectsActive = false;
        InsectElapsed = 0;
        return;
    }
    if (EyeLocation.ContainsNaN() || ViewRotation.ContainsNaN()) return;
    // Stay between face and held rung: the eye is only60cm behind the rung.
    // A farther forward cloud would disappear into the scanned cliff.
    InsectTargetCenter = EyeLocation + ViewRotation.Vector() * 30.0;
    if (!bInsectsActive)
    {
        bInsectsActive = true;
        InsectElapsed = 0;
        InsectCenter = InsectTargetCenter;
        InsectBasis = ViewRotation.Quaternion();
        for (int32 I = 0; I < 8; ++I)
        {
            InsectBodies->AddInstance(FTransform::Identity);
            InsectWings->AddInstance(FTransform::Identity);
            InsectWings->AddInstance(FTransform::Identity);
        }
        UpdateInsects(0);
        InsectBodies->SetVisibility(true);
        InsectWings->SetVisibility(true);
    }
}

void AFerrataEnvironment::UpdateInsects(float DeltaSeconds)
{
    if (!bInsectsActive) return;
    InsectElapsed += DeltaSeconds;
    // Smooth pursuit and independent paths remain in world space; turning the
    // head does not rigidly pin eight silhouettes to fixed screen positions.
    InsectCenter = FMath::VInterpTo(InsectCenter, InsectTargetCenter, DeltaSeconds, 2.0f);
    for (int32 I = 0; I < 8; ++I)
    {
        const float Phase = I * 2.399963f;
        const float T = InsectElapsed * (2.5f + I * 0.17f);
        const FVector Offset(8 * FMath::Sin(T * 1.7f + Phase),
            23 * FMath::Sin(T + Phase) + 2 * FMath::Sin(T * 4.3f),
            13 * FMath::Cos(T * 1.3f + Phase) + 2 * FMath::Sin(T * 3.7f));
        const FVector Position = InsectCenter + InsectBasis.RotateVector(Offset);
        const FQuat BodyRotation = InsectBasis * FRotator(
            12 * FMath::Sin(T + Phase), FMath::RadiansToDegrees(T * .8f + Phase), 0).Quaternion();
        // Engine sphere diameter100cm: a4mm long,1.8mm wide fly body.
        InsectBodies->UpdateInstanceTransform(I,
            FTransform(BodyRotation, Position, FVector(.004, .0018, .0018)), true, I == 7);
        const float Flap = FMath::Sin(InsectElapsed * 2 * PI * (24 + I) + Phase) * 0.85f;
        for (int32 Wing = 0; Wing < 2; ++Wing)
        {
            const float Side = Wing == 0 ? -1.0f : 1.0f;
            const FVector LocalWing(0, Side * .24f * FMath::Cos(Flap), .24f * FMath::Sin(Flap));
            const FQuat WingRotation = BodyRotation * FQuat(FVector::ForwardVector, Side * Flap);
            InsectWings->UpdateInstanceTransform(I * 2 + Wing,
                FTransform(WingRotation, Position + BodyRotation.RotateVector(LocalWing),
                    FVector(.0045, .0018, .00018)), true, I == 7 && Wing == 1);
        }
    }
}

void AFerrataEnvironment::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);
    Elapsed += DeltaSeconds;
    UpdateInsects(DeltaSeconds);
    if (Storm > 0.08f)
    {
        const APlayerCameraManager* Camera = UGameplayStatics::GetPlayerCameraManager(this, 0);
        const FVector Origin = Camera ? GetActorTransform().InverseTransformPosition(Camera->GetCameraLocation()) : FVector::ZeroVector;
        const FVector RainAxis = FVector(Wind * 0.18, 0, 1).GetSafeNormal();
        const FQuat Tilt = FQuat::FindBetweenNormals(FVector::UpVector, RainAxis);
        constexpr double StreakLengthCm = 16.0;
        const FVector HalfStreak = RainAxis * (StreakLengthCm * 0.5);
        const FVector StreakScale(0.0016, 0.0016, StreakLengthCm / 100.0);
        for (int32 I = 0; I < RainOffsets.Num(); ++I)
        {
            const FVector Seed = RainOffsets[I];
            const double Height = 520-FMath::Fmod(Seed.Z+Elapsed*1100.0,700.0);
            const FVector Position = Origin+FVector(Seed.X+Wind*Height*0.18,Seed.Y,Height);
            const double Distance = FMath::PointDistToSegment(Origin, Position - HalfStreak, Position + HalfStreak);
            // Keep blurred streaks from filling the image as they pass the eye.
            const double NearScale = FMath::Lerp(0.02, 1.0, FMath::SmoothStep(55.0, 155.0, Distance));
            Rain->UpdateInstanceTransform(I, FTransform(Tilt, Position, NearScale * StreakScale), false, I == RainOffsets.Num()-1);
        }
    }
    UpdateRockfall(DeltaSeconds);
}
