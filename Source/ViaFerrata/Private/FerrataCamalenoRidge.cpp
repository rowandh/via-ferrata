#include "FerrataCamalenoRidge.h"

#include "Dom/JsonObject.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonSerializer.h"

namespace
{
    constexpr double FadeWidthCm = 12500.0;

    struct FAxisSample
    {
        int32 Cell;
        double Position;
        double Fraction;
    };

    struct FAxis
    {
        TArray<int32> Offsets;
        TArray<FAxisSample> Samples;
    };

    bool ReadIndex(const FJsonObject& Object, FStringView Field, int32& Out)
    {
        const TSharedPtr<FJsonValue> Value = Object.TryGetField(Field);
        double Number;
        if (!Value.IsValid() || Value->Type != EJson::Number || !Value->TryGetNumber(Number) ||
            !FMath::IsFinite(Number) || Number < 0.0 || Number > MAX_int32 || Number != FMath::FloorToDouble(Number))
            return false;
        Out = static_cast<int32>(Number);
        return true;
    }

    bool BuildAxis(TArrayView<const FVector> Vertices, int32 First, int32 Last, int32 Stride,
        double TargetStep, int32 AvailableSamples, FAxis& Out)
    {
        const auto PositionAt = [&](int32 Index)
        {
            const FVector& V = Vertices[Index * Stride];
            return Stride == 1 ? V.X : V.Y;
        };
        for (int32 Cell = First; Cell < Last; ++Cell)
        {
            const double Start = PositionAt(Cell), End = PositionAt(Cell + 1);
            const double Rounded = FMath::FloorToDouble((End - Start) / TargetStep + 0.5);
            const double Splits = FMath::Max(1.0, Rounded);
            if (!FMath::IsFinite(Rounded) || End <= Start || Splits >= AvailableSamples - Out.Samples.Num())
                return false;
            Out.Offsets.Add(Out.Samples.Num());
            for (int32 I = 0; I < static_cast<int32>(Splits); ++I)
            {
                const double Fraction = I / Splits;
                Out.Samples.Add({Cell, FMath::Lerp(Start, End, Fraction), Fraction});
            }
        }
        Out.Offsets.Add(Out.Samples.Num());
        Out.Samples.Add({Last - 1, PositionAt(Last), 1.0});
        return true;
    }

    FIntPoint EdgeKey(int32 A, int32 B)
    {
        return FIntPoint(FMath::Min(A, B), FMath::Max(A, B));
    }

    bool CheckTopology(const FerrataCamalenoRidge::FMesh& Mesh, const FAxis& East, const FAxis& South,
        TArrayView<const int32> Remap)
    {
        TMap<FIntPoint, uint8> Edges;
        Edges.Reserve(Mesh.Triangles.Num() / 2 + Mesh.BoundaryPairs.Num() / 2);
        double TwiceArea = 0.0;
        for (int32 I = 0; I < Mesh.Triangles.Num(); I += 3)
        {
            const int32 Indices[] = {Mesh.Triangles[I], Mesh.Triangles[I + 1], Mesh.Triangles[I + 2]};
            const FVector& A = Mesh.Vertices[Indices[0]];
            const FVector Normal = FVector::CrossProduct(Mesh.Vertices[Indices[1]] - A, Mesh.Vertices[Indices[2]] - A);
            if (Normal.ContainsNaN() || Normal.Z >= 0.0) return false;
            TwiceArea -= Normal.Z;
            for (int32 Side = 0; Side < 3; ++Side)
            {
                const int32 From = Indices[Side], To = Indices[(Side + 1) % 3];
                const uint8 Direction = From < To ? 1 : 2;
                uint8& Used = Edges.FindOrAdd(EdgeKey(From, To));
                if (Used & Direction) return false;
                Used |= Direction;
            }
        }
        const double ExpectedArea = 2.0 * (Mesh.Bounds.Max.X - Mesh.Bounds.Min.X) * (Mesh.Bounds.Max.Y - Mesh.Bounds.Min.Y);
        if (!FMath::IsFinite(ExpectedArea) || !FMath::IsNearlyEqual(TwiceArea, ExpectedArea, ExpectedArea * 1e-9))
            return false;

        int32 OpenEdges = 0;
        for (const auto& Edge : Edges)
            if (Edge.Value != 3) ++OpenEdges;
        if (OpenEdges != Mesh.BoundaryPairs.Num()) return false;

        const int32 FineWidth = East.Samples.Num();
        const int32 Bottom = South.Offsets.Last() * FineWidth;
        const int32 Right = East.Offsets.Last();
        const auto IsBoundaryEdge = [&](int32 From, int32 To)
        {
            const int32 A = Remap[From], B = Remap[To];
            return Edges.FindRef(EdgeKey(A, B)) == (A < B ? 1 : 2);
        };
        for (int32 I = 1; I < East.Offsets.Num(); ++I)
        {
            const int32 A = East.Offsets[I - 1], B = East.Offsets[I];
            if (!IsBoundaryEdge(B, A) || !IsBoundaryEdge(Bottom + A, Bottom + B)) return false;
        }
        for (int32 I = 1; I < South.Offsets.Num(); ++I)
        {
            const int32 A = South.Offsets[I - 1] * FineWidth, B = South.Offsets[I] * FineWidth;
            if (!IsBoundaryEdge(A, B) || !IsBoundaryEdge(B + Right, A + Right)) return false;
        }
        return true;
    }
}

bool FerrataCamalenoRidge::Build(FStringView BaseTerrainSha1, int32 Width, int32 Height, double BaseElevationM,
    TArrayView<const FVector> Vertices, TArrayView<const FVector2D> UV,
    TArrayView<const FVector2D> LocalUV, TArrayView<const FVector2D> NearUV,
    TArrayView<const int32> Triangles, FMesh& Out)
{
    const int64 VertexCount = static_cast<int64>(Width) * Height;
    if (BaseTerrainSha1.Len() != 40 || Width < 2 || Height < 2 || !FMath::IsFinite(BaseElevationM) ||
        VertexCount != Vertices.Num() || VertexCount != UV.Num() || VertexCount != LocalUV.Num() ||
        VertexCount != NearUV.Num() || 6 * static_cast<int64>(Width - 1) * (Height - 1) != Triangles.Num())
        return false;

    FString Source;
    TSharedPtr<FJsonObject> Data;
    const FString Path = FPaths::ProjectContentDir() / TEXT("Geography/camaleno_ridge.json");
    if (!FFileHelper::LoadFileToString(Source, *Path) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Source), Data) || !Data.IsValid())
        return false;

    const TArray<TSharedPtr<FJsonValue>>* Heights;
    FString Digest;
    int32 Version, Subdivisions, FirstColumn, LastColumn, FirstRow, LastRow;
    if (!ReadIndex(*Data, TEXT("schema_version"), Version) || Version != 1 ||
        !Data->TryGetStringField(TEXT("base_terrain_sha1"), Digest) ||
        !BaseTerrainSha1.Equals(Digest, ESearchCase::IgnoreCase) ||
        !ReadIndex(*Data, TEXT("subdivisions"), Subdivisions) || (Subdivisions != 3 && Subdivisions != 6) ||
        !ReadIndex(*Data, TEXT("first_column"), FirstColumn) || !ReadIndex(*Data, TEXT("last_column"), LastColumn) ||
        !ReadIndex(*Data, TEXT("first_row"), FirstRow) || !ReadIndex(*Data, TEXT("last_row"), LastRow) ||
        FirstColumn == 0 || FirstRow == 0 || LastColumn <= FirstColumn || LastColumn >= Width - 1 ||
        LastRow <= FirstRow || LastRow >= Height - 1 || !Data->TryGetArrayField(TEXT("heights_m"), Heights))
        return false;

    FMesh Mesh;
    const int32 CoarseColumns = LastColumn - FirstColumn, CoarseRows = LastRow - FirstRow;
    const int32 Perimeter = 2 * (CoarseColumns + CoarseRows);
    Mesh.OutsideTriangles.Reserve(Triangles.Num() - 6 * CoarseColumns * CoarseRows);
    for (int32 Row = 0; Row < Height; ++Row)
    {
        for (int32 Column = 0; Column < Width; ++Column)
        {
            const int32 A = Row * Width + Column;
            const FVector& V = Vertices[A];
            if (V.ContainsNaN() || UV[A].ContainsNaN() || LocalUV[A].ContainsNaN() || NearUV[A].ContainsNaN() ||
                V.X != Vertices[Column].X || V.Y != Vertices[Row * Width].Y ||
                (Column > 0 && V.X <= Vertices[A - 1].X) || (Row > 0 && V.Y <= Vertices[A - Width].Y))
                return false;
            if (Row == Height - 1 || Column == Width - 1) continue;

            const int32 StreamIndex = (Row * (Width - 1) + Column) * 6;
            const int32 B = A + 1, D = A + Width, C = D + 1;
            const int32 Quad[] = {A, C, B, A, D, C};
            for (int32 I = 0; I < 6; ++I)
                if (Triangles[StreamIndex + I] != Quad[I]) return false;
            if (Row < FirstRow || Row >= LastRow || Column < FirstColumn || Column >= LastColumn)
                Mesh.OutsideTriangles.Append(Triangles.GetData() + StreamIndex, 6);
        }
    }

    FAxis East, South;
    const double TargetStep = 3000.0 / Subdivisions;
    if (!BuildAxis(Vertices, FirstColumn, LastColumn, 1, TargetStep, Heights->Num(), East) ||
        !BuildAxis(Vertices, FirstRow, LastRow, Width, TargetStep, Heights->Num(), South))
        return false;

    const int32 FineWidth = East.Samples.Num(), FineHeight = South.Samples.Num();
    const int64 FineCount = static_cast<int64>(FineWidth) * FineHeight;
    if (FineCount != Heights->Num()) return false;
    const int64 KeptCount = static_cast<int64>(FineWidth - 2) * (FineHeight - 2) + Perimeter;
    const int64 IndexCount = 3 * (2 * KeptCount - Perimeter - 2);
    if (IndexCount > MAX_int32) return false;

    Mesh.Bounds = FBox2D(FVector2D(East.Samples[0].Position, South.Samples[0].Position),
        FVector2D(East.Samples.Last().Position, South.Samples.Last().Position));
    Mesh.Vertices.Reserve(static_cast<int32>(KeptCount));
    Mesh.UV.Reserve(static_cast<int32>(KeptCount));
    Mesh.LocalUV.Reserve(static_cast<int32>(KeptCount));
    Mesh.NearUV.Reserve(static_cast<int32>(KeptCount));
    Mesh.Triangles.Reserve(static_cast<int32>(IndexCount));
    Mesh.BoundaryPairs.Reserve(Perimeter);
    TArray<int32> Remap;
    Remap.Reserve(static_cast<int32>(FineCount));

    for (int32 Row = 0; Row < FineHeight; ++Row)
    {
        const FAxisSample& Y = South.Samples[Row];
        const bool bNorthOrSouth = Row == 0 || Row == FineHeight - 1;
        for (int32 Column = 0; Column < FineWidth; ++Column)
        {
            const FAxisSample& X = East.Samples[Column];
            const bool bEastOrWest = Column == 0 || Column == FineWidth - 1;
            const TSharedPtr<FJsonValue>& HeightValue = (*Heights)[Row * FineWidth + Column];
            double HeightM;
            if (!HeightValue.IsValid() || HeightValue->Type != EJson::Number || !HeightValue->TryGetNumber(HeightM) ||
                !FMath::IsFinite(HeightM))
                return false;

            // Collapse intermediate outline samples to the preceding original corner.
            if (bNorthOrSouth && X.Fraction > 0.0 && X.Fraction < 1.0)
            {
                const int32 Previous = Remap[Row * FineWidth + East.Offsets[X.Cell - FirstColumn]];
                Remap.Add(Previous);
                continue;
            }
            if (bEastOrWest && Y.Fraction > 0.0 && Y.Fraction < 1.0)
            {
                const int32 Previous = Remap[South.Offsets[Y.Cell - FirstRow] * FineWidth + Column];
                Remap.Add(Previous);
                continue;
            }
            const int32 Index = Mesh.Vertices.Num();
            Remap.Add(Index);
            if (bNorthOrSouth || bEastOrWest)
            {
                const int32 Base = (Y.Cell + static_cast<int32>(Y.Fraction)) * Width + X.Cell + static_cast<int32>(X.Fraction);
                Mesh.Vertices.Add(Vertices[Base]);
                Mesh.UV.Add(UV[Base]);
                Mesh.LocalUV.Add(LocalUV[Base]);
                Mesh.NearUV.Add(NearUV[Base]);
                Mesh.BoundaryPairs.Emplace(Index, Base);
                continue;
            }

            // Sample the same NW–SE cell diagonal used by FSurface::Quad.
            const int32 A = Y.Cell * Width + X.Cell;
            const int32 B = A + (X.Fraction >= Y.Fraction ? 1 : Width);
            const int32 C = A + Width + 1;
            const double First = 1.0 - FMath::Max(X.Fraction, Y.Fraction);
            const double Middle = FMath::Abs(X.Fraction - Y.Fraction);
            const double Last = FMath::Min(X.Fraction, Y.Fraction);
            const auto Sample = [&](const auto& Values) { return Values[A] * First + Values[B] * Middle + Values[C] * Last; };
            const double EdgeDistance = FMath::Min(FMath::Min(X.Position - Mesh.Bounds.Min.X, Mesh.Bounds.Max.X - X.Position),
                FMath::Min(Y.Position - Mesh.Bounds.Min.Y, Mesh.Bounds.Max.Y - Y.Position));
            const double Blend = FMath::SmoothStep(0.0, FadeWidthCm, EdgeDistance);
            const double Z = FMath::Lerp(Sample(Vertices).Z, (HeightM - BaseElevationM) * 100.0, Blend);
            const FVector Position(X.Position, Y.Position, Z);
            const FVector2D Regional = Sample(UV), Local = Sample(LocalUV), Near = Sample(NearUV);
            if (Position.ContainsNaN() || Regional.ContainsNaN() || Local.ContainsNaN() || Near.ContainsNaN()) return false;
            Mesh.Vertices.Add(Position);
            Mesh.UV.Add(Regional);
            Mesh.LocalUV.Add(Local);
            Mesh.NearUV.Add(Near);
        }
    }

    const auto AddFace = [&](int32 A, int32 B, int32 C)
    {
        if (A != B && B != C && C != A) Mesh.Triangles.Append({A, B, C});
    };
    for (int32 Row = 0; Row < FineHeight - 1; ++Row)
    {
        for (int32 Column = 0; Column < FineWidth - 1; ++Column)
        {
            const int32 I = Row * FineWidth + Column;
            const int32 A = Remap[I], B = Remap[I + 1], C = Remap[I + FineWidth + 1], D = Remap[I + FineWidth];
            AddFace(A, C, B);
            AddFace(A, D, C);
        }
    }
    if (Mesh.Vertices.Num() != KeptCount || Mesh.BoundaryPairs.Num() != Perimeter ||
        Mesh.Triangles.Num() != IndexCount || !CheckTopology(Mesh, East, South, Remap))
        return false;

    Out = MoveTemp(Mesh);
    return true;
}
