#include "FerrataCamalenoRoad.h"

#include "ProceduralMeshComponent.h"

namespace
{
    // Measured in metres east/south of the route datum on the 2023 PNOA near crop.
    // See research/geography-near.json for the raster, world file and CC BY 4.0 credit.
    struct FCarriagewayStation
    {
        double South;
        double WestEdge;
        double EastEdge;
        double CentrePaint;
    };

    constexpr FCarriagewayStation EastCarriageway[] = {
        {-96, -17.70,  -8.76, -12.68},
        {-90, -20.02, -10.96, -15.02},
        {-83, -22.73, -13.58, -17.82},
        {-76, -25.54, -16.16, -20.44},
        {-70, -27.88, -18.02, -22.35},
        {-64, -30.06, -19.46, -24.05},
        {-60, -31.85, -20.38, -24.94},
        {-56, -32.78, -21.08, -25.55},
        {-52, -33.88, -21.61, -25.89},
        {-47, -34.85, -21.83, -26.13},
        {-43, -35.37, -21.75, -26.14},
        {-39, -35.57, -21.51, -25.93},
        {-35, -35.50, -21.19, -25.55},
        {-31, -35.38, -20.65, -25.03},
        {-27, -35.08, -19.83, -24.26},
        {-24, -34.82, -19.28, -23.57},
        {-21, -34.38, -18.33, -22.61},
        {-18, -33.61, -17.40, -21.63},
        {-16, -32.97, -16.78, -21.02},
        {-13, -30.08, -15.49, -19.75},
        {-10, -27.80, -14.41, -18.56},
        { -6, -26.37, -12.79, -16.91},
    };

    constexpr FCarriagewayStation WestCarriageway[] = {
        {-88, -46.56, -39.06, -42.72},
        {-82, -47.60, -39.98, -43.75},
        {-76, -48.50, -41.04, -44.81},
        {-70, -49.13, -41.65, -45.33},
        {-64, -49.50, -41.89, -45.75},
        {-58, -49.44, -41.81, -45.74},
        {-52, -49.18, -41.45, -45.32},
        {-46, -48.66, -40.76, -44.55},
        {-40, -47.75, -39.95, -43.80},
        {-34, -46.72, -38.96, -42.85},
        {-29, -45.68, -38.06, -41.85},
        {-24, -44.56, -36.48, -40.35},
        {-20, -43.53, -35.13, -39.16},
    };

    struct FPaintPoint
    {
        double East;
        double South;
    };

    constexpr FPaintPoint TaperOutline[] = {
        {-29.08, -64.2}, {-29.62, -61.2}, {-29.80, -57.7}, {-30.01, -54.0},
        {-30.12, -49.9}, {-30.14, -45.0}, {-29.99, -40.4}, {-29.77, -36.7},
        {-29.38, -32.2}, {-28.85, -28.2}, {-28.26, -25.1}, {-28.00, -22.5},
        {-28.32, -20.94}, {-29.37, -19.18}, {-30.66, -17.86}, {-31.79, -16.92},
        {-32.76, -16.59}, {-33.39, -16.57},
    };

    // The diagonal bands widen through the taper. The small reverse bar closes the southern tip.
    constexpr FPaintPoint TaperBands[][4] = {
        {{-30.72, -60.55}, {-29.99, -60.85}, {-29.76, -58.83}, {-29.89, -58.53}},
        {{-32.26, -56.15}, {-31.51, -56.56}, {-30.06, -53.06}, {-30.34, -52.65}},
        {{-33.48, -51.40}, {-32.74, -51.87}, {-30.16, -47.16}, {-30.42, -46.69}},
        {{-34.58, -46.65}, {-33.89, -47.15}, {-30.04, -41.50}, {-30.53, -41.01}},
        {{-35.20, -41.19}, {-34.50, -41.74}, {-29.66, -35.21}, {-30.06, -34.66}},
        {{-35.14, -35.54}, {-34.44, -36.09}, {-28.98, -28.90}, {-29.54, -28.35}},
        {{-34.66, -29.32}, {-34.01, -29.85}, {-28.05, -22.37}, {-28.49, -21.83}},
        {{-34.03, -23.07}, {-33.37, -23.58}, {-29.72, -18.83}, {-30.37, -18.32}},
        {{-33.82, -17.39}, {-31.85, -18.42}, {-31.62, -18.15}, {-33.51, -17.04}},
    };

    constexpr double Metre = 100.0;
    constexpr double PavementLift = 0.7;
    constexpr double PaintLift = 1.5;
    constexpr double AggregateRepeat = 68.0;

    double CamalenoRoadCross(const FVector2D& A, const FVector2D& B)
    {
        return A.X * B.Y - A.Y * B.X;
    }

    FVector2D PlanPoint(const FVector& Point)
    {
        return FVector2D(Point.X, Point.Y);
    }

    double CamalenoRoadCoverage(double South, bool bEastBranch)
    {
        const double Start = bEastBranch ? -96.0 : -88.0;
        const double End = bEastBranch ? -6.0 : -20.0;
        const double Fade = FMath::Clamp(FMath::Min((South - Start) / 15.0, (End - South) / 10.0), 0.0, 1.0);
        return Fade * Fade * (3.0 - 2.0 * Fade);
    }

    class FCamalenoRoadMesh
    {
    public:
        FCamalenoRoadMesh(const FProcMeshSection& Terrain, int32 Width, int32 Height)
            : Source(Terrain.ProcVertexBuffer), Width(Width), Height(Height)
        {
        }

        void Stamp(const FVector2D (&Metres)[4], double Lift,
                   TFunctionRef<FLinearColor(const FVector2D&)> Color)
        {
            FVector2D Outline[4];
            for (int32 I = 0; I < 4; ++I) Outline[I] = Metres[I] * Metre;
            double Area = 0.0;
            FVector2D Min = Outline[0], Max = Min;
            for (int32 I = 0; I < 4; ++I)
            {
                Area += CamalenoRoadCross(Outline[I], Outline[(I + 1) % 4]);
                Min.X = FMath::Min(Min.X, Outline[I].X);
                Min.Y = FMath::Min(Min.Y, Outline[I].Y);
                Max.X = FMath::Max(Max.X, Outline[I].X);
                Max.Y = FMath::Max(Max.Y, Outline[I].Y);
            }
            if (FMath::Abs(Area) < 0.02) return;
            const double Side = Area > 0.0 ? 1.0 : -1.0;
            const int32 EastStart = Cell(Min.X, true), EastEnd = Cell(Max.X, true);
            const int32 SouthEnd = Cell(Max.Y, false);
            for (int32 Row = Cell(Min.Y, false); Row <= SouthEnd; ++Row)
                for (int32 Col = EastStart; Col <= EastEnd; ++Col)
                {
                    const int32 A = Row * Width + Col, C = A + Width + 1;
                    ClipTriangle(Source[A], Source[C], Source[A + 1], Outline, Side, Lift, Color);
                    ClipTriangle(Source[A], Source[A + Width], Source[C], Outline, Side, Lift, Color);
                }
        }

        int32 Finish(UProceduralMeshComponent& Mesh) const
        {
            if (Triangles.IsEmpty()) return 0;
            Mesh.SetCollisionEnabled(ECollisionEnabled::NoCollision);
            Mesh.SetCastShadow(false);
            Mesh.CreateMeshSection_LinearColor(0, Points, Triangles, Normals, DetailUV, PhotoUV, {}, {},
                                               Colors, Tangents, false);
            return Triangles.Num() / 3;
        }

    private:
        int32 Cell(double Coordinate, bool bEast) const
        {
            const int32 Count = bEast ? Width : Height;
            int32 First = 0, Last = Count;
            while (First < Last)
            {
                const int32 Mid = (First + Last) / 2;
                const double Value = bEast ? Source[Mid].Position.X : Source[Mid * Width].Position.Y;
                if (Value <= Coordinate) First = Mid + 1;
                else Last = Mid;
            }
            return FMath::Clamp(First - 1, 0, Count - 2);
        }

        void ClipTriangle(const FProcMeshVertex& A, const FProcMeshVertex& B, const FProcMeshVertex& C,
                          const FVector2D (&Outline)[4], double Side, double Lift,
                          TFunctionRef<FLinearColor(const FVector2D&)> Color)
        {
            // Clip in XY and interpolate XYZ on each source triangle so the overlay follows the exact TIN.
            TArray<FVector, TInlineAllocator<8>> Polygon{A.Position, B.Position, C.Position};
            for (int32 Edge = 0; Edge < 4; ++Edge)
            {
                TArray<FVector, TInlineAllocator<8>> Kept;
                const FVector2D Origin = Outline[Edge], Axis = Outline[(Edge + 1) % 4] - Origin;
                FVector Previous = Polygon.Last();
                double PreviousDistance = Side * CamalenoRoadCross(Axis, PlanPoint(Previous) - Origin);
                for (const FVector& Point : Polygon)
                {
                    const double Distance = Side * CamalenoRoadCross(Axis, PlanPoint(Point) - Origin);
                    if ((PreviousDistance < 0.0) != (Distance < 0.0))
                        Kept.Add(FMath::Lerp(Previous, Point, PreviousDistance / (PreviousDistance - Distance)));
                    if (Distance >= 0.0) Kept.Add(Point);
                    Previous = Point;
                    PreviousDistance = Distance;
                }
                Polygon = MoveTemp(Kept);
                if (Polygon.Num() < 3) return;
            }

            const FVector2D AB = PlanPoint(B.Position - A.Position), AC = PlanPoint(C.Position - A.Position);
            const double Footprint = CamalenoRoadCross(AB, AC);
            if (FMath::Abs(Footprint) < 0.01) return;
            const int32 Start = Points.Num();
            for (const FVector& Point : Polygon)
            {
                const FVector2D XY = PlanPoint(Point), Offset = PlanPoint(Point - A.Position);
                const double V = CamalenoRoadCross(Offset, AC) / Footprint;
                const double W = CamalenoRoadCross(AB, Offset) / Footprint;
                const double U = 1.0 - V - W;
                const FVector Normal = A.Normal * U + B.Normal * V + C.Normal * W;
                const FVector Tangent = A.Tangent.TangentX * U + B.Tangent.TangentX * V + C.Tangent.TangentX * W;
                Points.Add(Point + FVector(0.0, 0.0, Lift));
                Normals.Add(Normal.GetSafeNormal());
                Tangents.Emplace(Tangent.GetSafeNormal(), A.Tangent.bFlipTangentY);
                DetailUV.Add(XY / AggregateRepeat);
                PhotoUV.Add(A.UV2 * U + B.UV2 * V + C.UV2 * W);
                Colors.Add(Color(XY / Metre));
            }
            for (int32 I = 1; I + 1 < Polygon.Num(); ++I)
                if (FMath::Abs(CamalenoRoadCross(PlanPoint(Polygon[I] - Polygon[0]),
                                                PlanPoint(Polygon[I + 1] - Polygon[0]))) > 0.02)
                    Triangles.Append({Start, Start + I, Start + I + 1});
        }

        const TArray<FProcMeshVertex>& Source;
        int32 Width;
        int32 Height;
        TArray<FVector> Points, Normals;
        TArray<FVector2D> DetailUV, PhotoUV;
        TArray<FLinearColor> Colors;
        TArray<FProcMeshTangent> Tangents;
        TArray<int32> Triangles;
    };

    void AddCamalenoPavement(FCamalenoRoadMesh& Road, TConstArrayView<FCarriagewayStation> Stations, bool bEast)
    {
        const auto TurnoutAmount = [bEast](double Y) { return bEast ? FMath::Clamp((Y + 19.0) / 6.0, 0.0, 1.0) : 0.0; };
        for (int32 I = 1; I < Stations.Num(); ++I)
        {
            const FCarriagewayStation& A = Stations[I - 1];
            const FCarriagewayStation& B = Stations[I];
            // Beyond the dividing island, the west boundary feathers inside the paved turnout.
            constexpr double ShoulderEast = 0.43;
            const double North[] = {A.WestEdge - FMath::Lerp(0.37, 0.72, TurnoutAmount(A.South)), A.WestEdge, A.WestEdge + 0.30,
                                    A.EastEdge - 0.31, A.EastEdge, A.EastEdge + ShoulderEast};
            const double South[] = {B.WestEdge - FMath::Lerp(0.37, 0.72, TurnoutAmount(B.South)), B.WestEdge, B.WestEdge + 0.30,
                                    B.EastEdge - 0.31, B.EastEdge, B.EastEdge + ShoulderEast};
            constexpr double Gravel[] = {1.0, 0.32, 0.0, 0.0, 0.36, 1.0};
            constexpr double Opacity[] = {0.0, 1.0, 1.0, 1.0, 1.0, 0.0};
            for (int32 Band = 0; Band < 5; ++Band)
            {
                const FVector2D Outline[] = {{North[Band], A.South}, {North[Band + 1], A.South},
                                             {South[Band + 1], B.South}, {South[Band], B.South}};
                Road.Stamp(Outline, PavementLift, [&](const FVector2D& XY)
                {
                    const double Along = FMath::Clamp((XY.Y - A.South) / (B.South - A.South), 0.0, 1.0);
                    const double Left = FMath::Lerp(North[Band], South[Band], Along);
                    const double Right = FMath::Lerp(North[Band + 1], South[Band + 1], Along);
                    const double Across = FMath::Clamp((XY.X - Left) / (Right - Left), 0.0, 1.0);
                    const double GravelMix = FMath::Lerp(Gravel[Band], Gravel[Band + 1], Across)
                        * (Band < 2 ? 1.0 - TurnoutAmount(XY.Y) : 1.0);
                    return FLinearColor(GravelMix, 0.0, 0.0,
                        CamalenoRoadCoverage(XY.Y, bEast) * FMath::Lerp(Opacity[Band], Opacity[Band + 1], Across));
                });
            }
        }
    }

    void AddCamalenoPaint(FCamalenoRoadMesh& Road, const FVector2D (&Outline)[4], bool bEast, float Strength)
    {
        Road.Stamp(Outline, PaintLift, [=](const FVector2D& XY)
        {
            return FLinearColor(0.0, Strength, 0.0, CamalenoRoadCoverage(XY.Y, bEast));
        });
    }

    void TraceCamalenoPaint(FCamalenoRoadMesh& Road, TConstArrayView<FPaintPoint> Trace, bool bEast,
                          double Width, double Start, double End, float Strength = 1.0f)
    {
        const auto Position = [&](int32 Index) { return FVector2D(Trace[Index].East, Trace[Index].South); };
        const auto EdgeOffset = [&](int32 Index)
        {
            const int32 Before = FMath::Clamp(Index - 1, 0, Trace.Num() - 2);
            const int32 After = FMath::Min(Index, Trace.Num() - 2);
            const FVector2D Incoming = (Position(Before + 1) - Position(Before)).GetSafeNormal();
            const FVector2D Outgoing = (Position(After + 1) - Position(After)).GetSafeNormal();
            const FVector2D Left(Incoming.Y, -Incoming.X), Right(Outgoing.Y, -Outgoing.X);
            const FVector2D Offset = (Left + Right).GetSafeNormal();
            return Offset * (0.5 * Width / FVector2D::DotProduct(Offset, Right));
        };
        for (int32 I = 1; I < Trace.Num(); ++I)
        {
            const FPaintPoint& A = Trace[I - 1];
            const FPaintPoint& B = Trace[I];
            const double Y0 = FMath::Max(A.South, Start), Y1 = FMath::Min(B.South, End);
            if (Y0 >= Y1) continue;
            const double P0 = (Y0 - A.South) / (B.South - A.South);
            const double P1 = (Y1 - A.South) / (B.South - A.South);
            const FVector2D StartPoint(FMath::Lerp(A.East, B.East, P0), Y0);
            const FVector2D EndPoint(FMath::Lerp(A.East, B.East, P1), Y1);
            const FVector2D StartOffset = FMath::Lerp(EdgeOffset(I - 1), EdgeOffset(I), P0);
            const FVector2D EndOffset = FMath::Lerp(EdgeOffset(I - 1), EdgeOffset(I), P1);
            const FVector2D Outline[] = {StartPoint - StartOffset, StartPoint + StartOffset,
                                         EndPoint + EndOffset, EndPoint - EndOffset};
            AddCamalenoPaint(Road, Outline, bEast, Strength);
        }
    }

    void AddCamalenoLaneLines(FCamalenoRoadMesh& Road, TConstArrayView<FCarriagewayStation> Stations, bool bEast)
    {
        TArray<FPaintPoint> WestEdge, EastEdge, Centre;
        for (const FCarriagewayStation& Station : Stations)
        {
            WestEdge.Add({Station.WestEdge + 0.16, Station.South});
            EastEdge.Add({Station.EastEdge - 0.19, Station.South});
            Centre.Add({Station.CentrePaint, Station.South});
        }
        const double Start = Stations[0].South, End = Stations.Last().South;
        TraceCamalenoPaint(Road, EastEdge, bEast, 0.19, Start, End);
        TraceCamalenoPaint(Road, WestEdge, bEast, 0.16, Start, bEast ? -63.0 : End);
        TraceCamalenoPaint(Road, Centre, bEast, 0.14, Start, bEast ? -30.2 : End, bEast ? 0.83f : 0.42f);
        if (bEast)
        {
            constexpr double Dashes[][2] = {{-29.4, -27.8}, {-26.3, -24.8}, {-22.8, -21.2},
                                             {-19.2, -17.5}, {-15.4, -13.8}, {-11.9, -10.4}, {-8.8, -7.2}};
            for (const auto& Dash : Dashes)
                TraceCamalenoPaint(Road, Centre, true, 0.14, Dash[0], Dash[1], 0.79f);
        }
    }
}

int32 FerrataCamalenoRoad::Build(UProceduralMeshComponent& Mesh, const FProcMeshSection& Terrain,
                                int32 Width, int32 Height)
{
    if (Width < 2 || Height < 2 || Terrain.ProcVertexBuffer.Num() != Width * Height) return 0;
    FCamalenoRoadMesh Road(Terrain, Width, Height);
    AddCamalenoPavement(Road, EastCarriageway, true);
    AddCamalenoPavement(Road, WestCarriageway, false);
    AddCamalenoLaneLines(Road, EastCarriageway, true);
    AddCamalenoLaneLines(Road, WestCarriageway, false);
    TraceCamalenoPaint(Road, TaperOutline, true, 0.17, TaperOutline[0].South, TaperOutline[UE_ARRAY_COUNT(TaperOutline) - 1].South);
    for (const auto& Band : TaperBands)
    {
        const FVector2D Outline[] = {{Band[0].East, Band[0].South}, {Band[1].East, Band[1].South},
                                     {Band[2].East, Band[2].South}, {Band[3].East, Band[3].South}};
        AddCamalenoPaint(Road, Outline, true, 0.93f);
    }
    return Road.Finish(Mesh);
}
