#pragma once

#include "ClimbSimulation.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <vector>

namespace vf::penarruscos
{
// IGN section coordinates in centimetres, east, south, and up.
enum class Phase { Approach, VerticalToe, LowerOverhang, UpperOverhang, Recovery, Espatarrado, Dihedral, UpperRib, Saddle };

inline Vec3 Add(Vec3 A, Vec3 B) { return {A.x + B.x, A.y + B.y, A.z + B.z}; }
inline Vec3 Subtract(Vec3 A, Vec3 B) { return {A.x - B.x, A.y - B.y, A.z - B.z}; }
inline Vec3 Scale(Vec3 P, double V) { return {P.x * V, P.y * V, P.z * V}; }
inline double Dot(Vec3 A, Vec3 B) { return A.x * B.x + A.y * B.y + A.z * B.z; }
inline double Length(Vec3 P) { return std::hypot(P.x, P.y, P.z); }
inline double Mix(double A, double B, double T) { return A + (B - A) * T; }
inline Vec3 Blend(Vec3 A, Vec3 B, double T) { return Add(A, Scale(Subtract(B, A), T)); }
inline Vec3 Across(Vec3 F) { return {-F.y, F.x, 0}; }

inline Vec3 HorizontalUnit(Vec3 P)
{
    const double N = std::hypot(P.x, P.y);
    return N > 1.e-8 ? Vec3{P.x / N, P.y / N, 0} : Vec3{1, 0, 0};
}

inline double Ease(double V)
{
    const double T = std::clamp(V, 0.0, 1.0);
    return T * T * (3.0 - 2.0 * T);
}

inline double RockNoise(double U, double Z)
{
    const auto Lattice = [](int X, int Y)
    {
        std::uint32_t H = static_cast<std::uint32_t>(X) * 374761393u
            + static_cast<std::uint32_t>(Y) * 668265263u + 13421617u;
        H = (H ^ (H >> 13)) * 1274126177u;
        return static_cast<double>((H ^ (H >> 16)) & 65535u) / 32767.5 - 1.0;
    };
    const int X = static_cast<int>(std::floor(U)), Y = static_cast<int>(std::floor(Z));
    const double Horizontal = Ease(U - X);
    return Mix(Mix(Lattice(X, Y), Lattice(X + 1, Y), Horizontal),
        Mix(Lattice(X, Y + 1), Lattice(X + 1, Y + 1), Horizontal), Ease(Z - Y));
}

inline const Vec3 Into = HorizontalUnit({-.86, -.51, 0});
inline const Vec3 Right = Across(Into);
inline constexpr Vec3 LookoutXY{-9523.5, -5721.5, 0};
inline constexpr double CornerU = 452.0;

// The staged elevations pin the toe and high shoulder. The exposed spine follows the source sequence.
inline constexpr Vec3 WallSpine[] = {
    {-65, -45, 145}, {-80, -67, 480}, {-270, -115, 685}, {-27, -162, 1030},
    {150, -243, 1280}, {200, -263, 1427}, {343, -366, 1660},
    {274, -437, 1840}, {-82, -630, 2060}, {128, -599, 2410},
    {171, -644, 2550}, {50, -850, 2780}, {-425, -1140, 3090},
    {-870, -1475, 3400}, {-1010, -1590, 3520}, {-1019, -1605, 3600},
    {-2060, -1420, 3980}, {-2390, -1680, 4550}, {-2985, -2180, 5030},
    {-3490, -2530, 5470}, {-4270, -2900, 5810}, {-4910, -3155, 6420},
    {-6000, -3800, 7120}, {-6710, -4110, 7520}
};

inline Vec3 SpineAt(double Z)
{
    constexpr auto Count = std::size(WallSpine);
    const auto Next = std::upper_bound(WallSpine, WallSpine + Count, Z,
        [](double V, Vec3 P) { return V < P.z; });
    const auto I = std::clamp<std::ptrdiff_t>(Next - WallSpine - 1, 0, Count - 2);
    const Vec3 A = WallSpine[I], B = WallSpine[I + 1];
    return Blend(A, B, (Z - A.z) / (B.z - A.z));
}

struct FaceGrid
{
    static constexpr int Columns = 159;
    static constexpr int Rows = 365;
    static constexpr double FirstZ = -215.0;
    static constexpr double LastZ = 7540.0;
    static constexpr double Width = 1570.0;
    static constexpr double DZ = (LastZ - FirstZ) / (Rows - 1);
    static constexpr double DU = 2 * Width / (Columns - 1);
    static constexpr double GripCorridor = 150.0;
    std::array<double, Rows> Centers;
    std::array<double, Rows> LeftWidths, RightWidths;
    std::vector<double> Depth;

    double Z(int Row) const { return FirstZ + Row * DZ; }
    double U(int Row, int Column) const
    {
        const double Relative = -Width + Column * DU;
        const double FromCenter = std::abs(Relative);
        if (FromCenter <= GripCorridor) return Centers[Row] + Relative;
        const double Outer = Relative > 0 ? RightWidths[Row] : LeftWidths[Row];
        const double T = (FromCenter - GripCorridor) / (Width - GripCorridor);
        return Centers[Row] + std::copysign(Mix(GripCorridor, Outer, T), Relative);
    }

    Vec3 Point(int Row, int Column) const
    {
        Vec3 P = Add(Scale(Right, U(Row, Column)), Scale(Into, Depth[Row * Columns + Column]));
        P.z = Z(Row);
        return P;
    }

    bool Sample(double UValue, double Height, double& OutDepth) const
    {
        if (Height < FirstZ || Height > LastZ) return false;
        const double HeightRow = (Height - FirstZ) / DZ;
        const int Row = std::min(static_cast<int>(HeightRow), Rows - 2);
        const double V = HeightRow - Row;
        const auto AtHeight = [&](int C) { return Mix(U(Row, C), U(Row + 1, C), V); };
        if (UValue < AtHeight(0) || UValue > AtHeight(Columns - 1)) return false;
        const double Center = Mix(Centers[Row], Centers[Row + 1], V);
        int Column = 0;
        if (std::abs(UValue - Center) < GripCorridor - DU)
            Column = static_cast<int>((UValue - Center + Width) / DU);
        else
        {
            int RightColumn = Columns - 1;
            while (RightColumn - Column > 1)
            {
                const int Middle = (RightColumn + Column) / 2;
                if (UValue >= AtHeight(Middle)) Column = Middle;
                else RightColumn = Middle;
            }
        }
        const double Diagonal = Mix(U(Row, Column), U(Row + 1, Column + 1), V);
        const int I = Row * Columns + Column;
        if (UValue >= Diagonal)
        {
            const double B = (UValue - Diagonal) / (U(Row, Column + 1) - U(Row, Column));
            OutDepth = Depth[I] * (1.0 - V - B) + Depth[I + 1] * B + Depth[I + Columns + 1] * V;
        }
        else
        {
            const double C = (UValue - AtHeight(Column)) / (U(Row + 1, Column + 1) - U(Row + 1, Column));
            OutDepth = Depth[I] * (1.0 - V) + Depth[I + Columns + 1] * C + Depth[I + Columns] * (V - C);
        }
        return true;
    }
};

inline double ToeRelief(double U, double Z, double FromSpine)
{
    // Deep joints and oblique limestone ribs flank the narrow equipped face.
    const double OffRoute = Ease((std::abs(FromSpine) - 191.0) / 139.0);
    const double Height = 1.0 - Ease((Z - 650.0) / 364.0);
    if (OffRoute == 0.0 || Height == 0.0) return 0;
    const double Joint = -413 + .15 * Z + 38 * RockNoise(Z / 310.0, -.73);
    const double Seam = 154 * (1.0 - Ease(std::abs(U - Joint) / 92.0));
    const double LeftRib = 121 * (1.0 - Ease(std::abs(U + 593 - .094 * Z) / 213.0));
    const double RightRib = 112 * (1.0 - Ease(std::abs(U - 503 + .12 * Z) / 180.0));
    const double Bed = Z + .37 * U + 51 * RockNoise(U / 294.0, Z / 393.0);
    const double Steps = 72 * (Ease((Bed - 101) / 53) - Ease((Bed - 219) / 110))
        + 47 * (Ease((Bed - 371) / 49) - Ease((Bed - 491) / 104));
    const double Fracture = RockNoise(U / 178.0, Bed / 164.0);
    return OffRoute * Height * (Seam + Steps - (LeftRib + RightRib) * (.79 + .27 * Fracture));
}

inline const FaceGrid& Face()
{
    static const FaceGrid Surface = []
    {
        FaceGrid Grid;
        Grid.Depth.resize(FaceGrid::Columns * FaceGrid::Rows);
        for (int Y = 0; Y < FaceGrid::Rows; ++Y)
        {
            const double Z = Grid.Z(Y);
            const Vec3 Spine = SpineAt(Z);
            const double Center = Grid.Centers[Y] = Dot(Spine, Right);
            const double UpperRib = Ease((Z - 5390.0) / 785.0);
            Grid.LeftWidths[Y] = Mix(FaceGrid::Width, 355 + 55 * RockNoise(Center / 367, Z / 436), UpperRib);
            Grid.RightWidths[Y] = Mix(FaceGrid::Width, 202 + 22 * RockNoise(Center / 249, Z / 303), UpperRib);
            const double Base = Dot(Spine, Into);
            const double Nose = Ease((Z - 3170) / 355) * (1.0 - Ease((Z - 3710) / 355));
            const double Corner = CornerU + .029 * (Z - 3560);
            const double Diedro = Ease((Z - 3780) / 365) * (1.0 - Ease((Z - 5640) / 510));
            for (int X = 0; X < FaceGrid::Columns; ++X)
            {
                const double U = Grid.U(Y, X), Away = U - Center;
                const double Edge = std::hypot(U - Corner, 57.0) - std::hypot(Center - Corner, 57.0);
                const double Fold = Nose * (0.395 * Edge - 0.37 * (U - Center));
                const double Groove = Diedro * -173 * std::clamp(std::abs(Away - 35) / 357, 0.0, 1.0);
                const double Shoulder = 275 * std::pow(std::abs(Away) / FaceGrid::Width, 2.4);
                const double Flank = Ease((std::abs(Away) - 1050.0) / (FaceGrid::Width - 1050.0));
                const double Spur = Flank * (457 + 241 * RockNoise(U / 816, Z / 1870)
                    + 166 * RockNoise(U / 259, Z / 622));
                const double Layer = Z + .27 * U + 61 * RockNoise(U / 221, Z / 371);
                const double FracturedLime = 39 * RockNoise(U / 149, Z / 338)
                    + 15 * RockNoise((U - .14 * Z) / 69, Layer / 114)
                    + 3.3 * RockNoise(U / 29, Layer / 48)
                    + 13 * std::pow(std::max(0.0, RockNoise(U / 88, Layer / 55)), 3.2);
                Grid.Depth[Y * FaceGrid::Columns + X] = Base + Shoulder + Fold + Groove + FracturedLime + Spur
                    + ToeRelief(U, Z, Away);
            }
        }
        return Grid;
    }();
    return Surface;
}

inline double DepthAt(double U, double Z)
{
    double D = Dot(SpineAt(Z), Into);
    Face().Sample(U, Z, D);
    return D;
}

inline Vec3 SurfaceAt(double U, double Z, double Outward = 0.0)
{
    Vec3 P = Add(Scale(Right, U), Scale(Into, DepthAt(U, Z) - Outward));
    P.z = Z;
    return P;
}

inline Vec3 FaceDirection(double U, double Z)
{
    const double Slope = (DepthAt(U + 58, Z) - DepthAt(U - 58, Z)) / 116.0;
    return HorizontalUnit(Subtract(Into, Scale(Right, std::clamp(Slope, -.82, .82))));
}

inline bool SampleFace(Vec3 P, Vec3 F, double& Distance)
{
    if (P.z < FaceGrid::FirstZ || P.z > FaceGrid::LastZ) return false;
    F = HorizontalUnit(F);
    const double Advance = Dot(F, Into), AcrossRate = Dot(F, Right), U = Dot(P, Right), D = Dot(P, Into);
    if (Advance < .58) return false;
    double Low = -180, High = 260;
    const auto Clearance = [&](double X, double& Result)
    {
        double Surface = 0;
        if (!Face().Sample(U + AcrossRate * X, P.z, Surface)) return false;
        Result = Surface - (D + X * Advance);
        return true;
    };
    double A = 0, B = 0;
    if (!Clearance(Low, A) || !Clearance(High, B) || A < 0 || B > 0) return false;
    for (int I = 0; I < 21; ++I)
    {
        const double Mid = (Low + High) * .5;
        double Value = 0;
        if (!Clearance(Mid, Value)) return false;
        if (Value > 0) Low = Mid;
        else High = Mid;
    }
    Distance = (Low + High) * .5;
    return true;
}

struct Staple
{
    Vec3 grip;
    double yaw = 0, width = 0, leftDepth = 0, rightDepth = 0;
};

inline Staple FitStaple(double U, double Z, double Width)
{
    const Vec3 In = FaceDirection(U, Z), Side = Across(In);
    const double Half = Width / 2 + 7.0;
    Vec3 Grip = Subtract(SurfaceAt(U, Z), Scale(In, 18.0));
    double Retreat = 0;
    for (int I = -8; I <= 8; ++I)
    {
        const Vec3 Front = Add(Grip, Scale(Side, I * Half / 8.0));
        double Distance = 0;
        if (SampleFace(Front, In, Distance)) Retreat = std::max(Retreat, 14.5 - Distance);
    }
    Grip = Subtract(Grip, Scale(In, Retreat));
    const auto Shank = [&](double SideSign)
    {
        double Seat = 0;
        SampleFace(Add(Grip, Scale(Side, SideSign * Half)), In, Seat);
        return Seat + 9.0;
    };
    return {Grip, std::atan2(In.y, In.x) * 57.29577951308232, Width, Shank(-1), Shank(1)};
}

struct Placement
{
    Phase phase = Phase::Approach;
    Vec3 grip, stance, forward;
    std::array<Vec3, 2> hands;
    MoveDirection incoming;
    Staple staple;
    HoldKind kind = HoldKind::Rock;
    double gripLoad = 1.0;
    bool walking = false;
    bool rockFloor = false;
    bool recoveryShelf = false;
};

struct Anchor
{
    int row;
    Vec3 cable, mount;
};

struct Layout
{
    std::vector<Placement> rows;
    std::vector<Anchor> anchors;
    int toe = 0, overhang = 0, upperOverhang = 0, recovery = 0, traverseStart = 0, corner = 0;
    int traverseEnd = 0, dihedral = 0, saddle = 0;
};

inline Vec3 FootOf(const Placement& P)
{
    return Subtract(P.stance, Add(Scale(P.forward, 70), {0, 0, 150}));
}

inline Placement FitContact(int Index, Phase Stage, Vec3 Guide, MoveDirection Command, bool Rest, bool Steel)
{
    const double U = Dot(Guide, Right), Z = Guide.z;
    const int Pattern = Index % 21;
    const bool CarryOnRock = Stage == Phase::Espatarrado || Stage == Phase::Recovery || Rest
        || Pattern % 4 == 0 || (Pattern >= 7 && Pattern <= 11);
    Placement P;
    P.phase = Stage;
    P.forward = FaceDirection(U, Z);
    P.incoming = Command;
    P.recoveryShelf = Rest;
    P.kind = Steel || !CarryOnRock ? HoldKind::Safe : HoldKind::Rock;
    if (P.kind == HoldKind::Safe)
    {
        constexpr double Widths[] = {24, 28, 29, 26, 27, 25};
        P.staple = FitStaple(U, Z, Widths[Pattern % 6]);
        P.grip = P.staple.grip;
    }
    else
    {
        const bool Split = Stage == Phase::Espatarrado && std::abs(U - CornerU) < 144;
        P.hands = {SurfaceAt(U - (Split ? 26 : 12), Z + (Split ? 17 : 5), 2.4),
            SurfaceAt(U + (Split ? 23 : 11), Z - (Split ? 14 : 4), 2.4)};
        P.grip = Blend(P.hands[0], P.hands[1], .5);
    }
    P.stance = Subtract(P.grip, Scale(P.forward, P.kind == HoldKind::Rock ? 19.0 : 0.0));
    const Vec3 Hip = Add(Subtract(P.stance, Scale(P.forward, 30)), {0, 0, -50});
    double Clearance = 0;
    if (SampleFace(Hip, P.forward, Clearance) && Clearance < 19)
        P.stance = Subtract(P.stance, Scale(P.forward, 19 - Clearance));

    if (!Rest && (Stage == Phase::LowerOverhang || Stage == Phase::UpperOverhang))
    {
        const double Angle = Dot(Subtract(SpineAt(Z + 23), SpineAt(Z - 23)), Into) / 46.0;
        P.gripLoad += std::clamp((-Angle - .03) * 1.86, 0.0, 1.04);
    }
    if (!Rest && Stage == Phase::Espatarrado)
    {
        const double SideLoad = Ease((150.0 - std::abs(U - CornerU)) / 122.0);
        P.gripLoad = 1.18 + 0.46 * SideLoad;
    }
    return P;
}

inline void AddContact(Layout& Route, Phase Stage, Vec3 Guide, MoveDirection Command, bool Rest = false,
    bool Steel = false, int Subdivision = 0)
{
    const Placement P = FitContact(static_cast<int>(Route.rows.size()), Stage, Guide, Command, Rest, Steel);
    const Placement& Previous = Route.rows.back();
    const double Reach = Length(Subtract(Previous.grip, P.grip));
    const double Shift = Length(Subtract(FootOf(Previous), FootOf(P)));
    if (!Previous.walking && Subdivision < 3 && (Reach > 119.0 || Shift > 125.0))
    {
        const double U = (Dot(Previous.grip, Right) + Dot(Guide, Right)) * 0.5;
        const Vec3 Middle = SurfaceAt(U, (Previous.grip.z + Guide.z) * 0.5);
        AddContact(Route, Stage, Middle, Command, false, false, Subdivision + 1);
        AddContact(Route, Stage, Guide, Command, Rest, Steel, Subdivision + 1);
        return;
    }
    Route.rows.push_back(P);
}

inline void Ascend(Layout& Route, Phase Stage, MoveDirection Command, Vec3 To, double Pitch,
    bool Rest = false, bool Steel = false)
{
    const Vec3 From = Route.rows.back().grip;
    const Vec3 ProjectedFrom = SurfaceAt(Dot(From, Right), From.z);
    const int Count = std::max(1, static_cast<int>(std::round(Length(Subtract(To, ProjectedFrom)) / Pitch)));
    for (int I = 1; I <= Count; ++I)
    {
        const int Step = static_cast<int>(Route.rows.size());
        const bool Last = I == Count;
        const double Uneven = Last ? 0.0 : .14 * std::sin(Step * 1.91);
        Vec3 Guide = Blend(ProjectedFrom, To, (I + Uneven) / Count);
        if (!Last) Guide = Add(Guide, Scale(Right, 13.0 * std::sin(Step * .79)));
        AddContact(Route, Stage, Guide, Command, Last && Rest, Last && Steel);
    }
}

inline void AddPath(Layout& Route, Phase Stage, bool Rock, std::initializer_list<Vec3> Trail)
{
    const auto AddStep = [&](Vec3 Floor, Vec3 Forward)
    {
        Placement P;
        P.phase = Stage;
        P.walking = true;
        P.rockFloor = Rock;
        P.forward = Forward;
        P.incoming = {1, 0};
        P.grip = P.stance = Add(Add(Floor, Scale(Forward, 70)), {0, 0, 150});
        for (int Side = 0; Side < 2; ++Side)
            P.hands[Side] = Add(Add(Floor, Scale(Across(Forward), Side == 0 ? -25 : 25)), {0, 0, 99});
        Route.rows.push_back(P);
    };
    if (Trail.size() < 2) return;
    auto A = Trail.begin();
    AddStep(*A, HorizontalUnit(Subtract(*(A + 1), *A)));
    for (auto B = A + 1; B != Trail.end(); ++A, ++B)
    {
        const Vec3 D = Subtract(*B, *A);
        const auto F = HorizontalUnit(D);
        const int Steps = std::max(1, static_cast<int>(std::ceil(Length(D) / 89.0)));
        for (int I = 1; I <= Steps; ++I)
        {
            const Vec3 Heading = I == Steps && B + 1 != Trail.end() ?
                HorizontalUnit(Add(F, HorizontalUnit(Subtract(*(B + 1), *B)))) : F;
            AddStep(Blend(*A, *B, static_cast<double>(I) / Steps), Heading);
        }
    }
}

inline Anchor AnchorAt(const Placement& P, int Row)
{
    if (P.walking)
    {
        const Vec3 Post = Add(FootOf(P), Scale(Across(P.forward), 55));
        return {Row, Add(Post, {0, 0, 112}), Add(Post, {0, 0, P.rockFloor ? -33.0 : -67.0})};
    }
    const double U = Dot(P.grip, Right) + 34.0, Z = P.grip.z - 4.0;
    return {Row, SurfaceAt(U, Z, 34), SurfaceAt(U, Z, -9)};
}

inline double SpanSag(const Anchor& A, const Anchor& B)
{
    const auto D = Subtract(B.cable, A.cable);
    return std::clamp(std::hypot(D.x, D.y) * .014, 1.0, 11.0);
}

inline Vec3 CablePoint(const Anchor& A, const Anchor& B, double T)
{
    Vec3 P = Blend(A.cable, B.cable, T);
    P.z -= SpanSag(A, B) * 4 * T * (1 - T);
    return P;
}

inline void ClearSpan(const Layout& Route, Anchor& A, Anchor& B)
{
    if (Route.rows[A.row].walking || Route.rows[B.row].walking) return;
    double Retreat = 0.0;
    for (int I = 0; I <= 72; ++I)
    {
        const Vec3 P = CablePoint(A, B, I / 72.0);
        for (double U : {-9.0, 0.0, 9.0})
        {
            for (double Z : {-8.0, 0.0, 8.0})
            {
                Retreat = std::max(Retreat, Dot(P, Into) + 21.0 - DepthAt(Dot(P, Right) + U, P.z + Z));
            }
        }
    }
    A.cable = Subtract(A.cable, Scale(Into, Retreat));
    B.cable = Subtract(B.cable, Scale(Into, Retreat));
}

inline void InstallAnchors(Layout& Route)
{
    const int Last = static_cast<int>(Route.rows.size()) - 1;
    double Run = 0;
    for (int I = 0; I <= Last; ++I)
    {
        const Placement& P = Route.rows[I];
        if (I) Run += Length(Subtract(FootOf(P), FootOf(Route.rows[I - 1])));
        const bool End = I == 0 || I == Last;
        const bool TerrainChange = !End && P.walking != Route.rows[I + 1].walking;
        const bool EdgeOfCorner = I == Route.traverseStart - 1 || I == Route.corner || I == Route.traverseEnd;
        const double LengthLimit = P.walking ? 710 : (P.phase == Phase::Espatarrado ? 289 : 486);
        if (End || TerrainChange || EdgeOfCorner || P.recoveryShelf || (Run > LengthLimit && P.gripLoad <= 1.36))
        {
            Route.anchors.push_back(AnchorAt(P, I));
            Run = 0;
        }
    }
    for (std::size_t I = 1; I < Route.anchors.size(); ++I) ClearSpan(Route, Route.anchors[I - 1], Route.anchors[I]);
    for (std::size_t I = 1; I < Route.anchors.size();)
    {
        const Anchor A = Route.anchors[I - 1], B = Route.anchors[I];
        int AddAt = -1;
        double Worst = 98.0;
        for (int Row = A.row + 1; Row < B.row; ++Row)
        {
            const Placement& P = Route.rows[Row];
            if (P.gripLoad > 1.38) continue;
            const Vec3 Harness = Add(Add(FootOf(P), Scale(P.forward, 40)), {0, 0, 100});
            const Vec3 D = Subtract(B.cable, A.cable);
            const double T = std::clamp(Dot(Subtract(Harness, A.cable), D) / Dot(D, D), 0.0, 1.0);
            const double Gap = Length(Subtract(Harness, CablePoint(A, B, T)));
            if (Gap <= Worst) continue;
            Worst = Gap;
            AddAt = Row;
        }
        if (AddAt < 0)
        {
            ++I;
            continue;
        }
        Route.anchors.insert(Route.anchors.begin() + I, AnchorAt(Route.rows[AddAt], AddAt));
        ClearSpan(Route, Route.anchors[I - 1], Route.anchors[I]);
        ClearSpan(Route, Route.anchors[I], Route.anchors[I + 1]);
    }
}

inline const Layout& RouteLayout()
{
    static const Layout Value = []
    {
        const MoveDirection Up{1, 0}, Left{0, -1}, ReturnAcross{0, 1};
        Layout R;
        R.rows.reserve(228);
        AddPath(R, Phase::Approach, false, {
            {640, 310, -173}, {570, 290, -158}, {460, 260, -139}, {390, 210, -117},
            {320, 160, -93}, {250, 120, -70}, {180, 80, -43}, {106, 48, -22},
            {30, 24, -4}, {0, 0, 6}
        });
        R.toe = static_cast<int>(R.rows.size());
        AddContact(R, Phase::VerticalToe, WallSpine[0], Up, false, true);
        Ascend(R, Phase::VerticalToe, Up, WallSpine[1], 78, true);
        Ascend(R, Phase::VerticalToe, Up, WallSpine[2], 86, true);
        const int LowerStart = static_cast<int>(R.rows.size());
        Ascend(R, Phase::LowerOverhang, Up, WallSpine[3], 72, true);
        Ascend(R, Phase::LowerOverhang, Up, WallSpine[4], 82, true);
        Ascend(R, Phase::LowerOverhang, Up, WallSpine[5], 88);
        Ascend(R, Phase::LowerOverhang, Up, WallSpine[6], 78);
        Ascend(R, Phase::LowerOverhang, Up, WallSpine[7], 75, true);
        R.overhang = LowerStart;
        for (int I = LowerStart; I < static_cast<int>(R.rows.size()); ++I)
            if (R.rows[I].gripLoad >= R.rows[R.overhang].gripLoad) R.overhang = I;
        Ascend(R, Phase::LowerOverhang, Up, WallSpine[8], 76, true);
        const int UpperStart = static_cast<int>(R.rows.size());
        Ascend(R, Phase::UpperOverhang, Up, WallSpine[9], 74);
        Ascend(R, Phase::UpperOverhang, Up, WallSpine[10], 81, true);
        R.upperOverhang = UpperStart;
        for (int I = UpperStart; I < static_cast<int>(R.rows.size()); ++I)
            if (R.rows[I].gripLoad >= R.rows[R.upperOverhang].gripLoad) R.upperOverhang = I;
        Ascend(R, Phase::UpperOverhang, Up, WallSpine[11], 80);
        Ascend(R, Phase::UpperOverhang, Up, WallSpine[12], 83, true);
        Ascend(R, Phase::Recovery, Up, WallSpine[13], 81, false, true);
        Ascend(R, Phase::Recovery, Left, WallSpine[14], 85, true);
        R.recovery = static_cast<int>(R.rows.size()) - 1;
        R.traverseStart = static_cast<int>(R.rows.size());
        Ascend(R, Phase::Espatarrado, Left, {-1245, -1438, 3531}, 91);
        Ascend(R, Phase::Espatarrado, Left, {-1415, -1238, 3562}, 84);
        Ascend(R, Phase::Espatarrado, Left, {-1545, -1148, 3594}, 93);
        Ascend(R, Phase::Espatarrado, Left, {-1675, -1070, 3600}, 89);
        R.traverseEnd = static_cast<int>(R.rows.size()) - 1;
        R.corner = R.traverseStart;
        for (int I = R.traverseStart; I <= R.traverseEnd; ++I)
            if (std::abs(Dot(R.rows[I].grip, Right) - CornerU) <
                std::abs(Dot(R.rows[R.corner].grip, Right) - CornerU)) R.corner = I;
        Ascend(R, Phase::Dihedral, Up, {-1730, -1127, 3680}, 83, false, true);
        Ascend(R, Phase::Dihedral, Up, WallSpine[16], 77);
        Ascend(R, Phase::Dihedral, ReturnAcross, {-2035, -1520, 4130}, 78, true);
        R.dihedral = static_cast<int>(R.rows.size()) - 1;
        Ascend(R, Phase::Dihedral, Up, WallSpine[17], 82);
        Ascend(R, Phase::Dihedral, Up, WallSpine[18], 82);
        Ascend(R, Phase::Dihedral, Up, WallSpine[19], 90, true);
        Ascend(R, Phase::UpperRib, Up, WallSpine[20], 85);
        Ascend(R, Phase::UpperRib, Up, WallSpine[21], 83, true);
        Ascend(R, Phase::UpperRib, Up, WallSpine[22], 84);
        Ascend(R, Phase::UpperRib, Up, WallSpine[23], 84, true);
        R.saddle = static_cast<int>(R.rows.size());
        const Vec3 Rim = FootOf(R.rows.back()), In = R.rows.back().forward;
        const Vec3 Around = Scale(Across(In), -1);
        const auto Ledge = [&](double Lateral, double IntoRock, double Rise)
        {
            return Add(Add(Add(Rim, Scale(Around, Lateral)), Scale(In, IntoRock)), {0, 0, Rise});
        };
        AddPath(R, Phase::Saddle, true, {
            Ledge(23, 0, 75), Ledge(108, -18, 86), Ledge(242, -25, 115), Ledge(370, 37, 175),
            {-7170, -3890, 7558}, {-7440, -4260, 7539}, {-7750, -4480, 7524},
            {-7990, -4610, 7515}, {-8260, -4750, 7518}, {-8470, -4960, 7534},
            {-8560, -5070, 7514}
        });
        AddPath(R, Phase::Saddle, false, {
            {-8620, -5110, 7533}, {-8720, -5200, 7553}, {-8800, -5300, 7569}, {-8900, -5350, 7615},
            {-9050, -5410, 7668}, {-9130, -5450, 7702}, {-9200, -5500, 7727},
            {-9300, -5600, 7746}, {-9400, -5700, 7765}, {-9480, -5730, 7790},
            {LookoutXY.x, LookoutXY.y, 7810}
        });
        InstallAnchors(R);
        return R;
    }();
    return Value;
}

inline const Placement& Row(int I) { return RouteLayout().rows[I]; }
inline bool IsWalking(int I) { return Row(I).walking; }
inline bool HasRockFloor(int I) { return Row(I).rockFloor; }
inline Vec3 Forward(int I) { return Row(I).forward; }
inline Vec3 FootPoint(int I) { return FootOf(Row(I)); }
inline Vec3 WalkingFloor(int I) { return FootPoint(I); }
inline Vec3 StandingPosition(const Hold& H) { return Row(H.row).stance; }
inline int ToeRow() { return RouteLayout().toe; }
inline int OverhangRow() { return RouteLayout().overhang; }
inline int UpperOverhangRow() { return RouteLayout().upperOverhang; }
inline int RecoveryRow() { return RouteLayout().recovery; }
inline int EspatarradoRow() { return RouteLayout().corner; }
inline int DihedralRow() { return RouteLayout().dihedral; }
// Reach across the exposed dihedral between its two cable supports.
inline int WetReachTestRow() { return 111; }
inline int SaddleRow() { return RouteLayout().saddle; }
inline int FinishRow() { return static_cast<int>(RouteLayout().rows.size()) - 1; }
inline int RimEndRow()
{
    int I = SaddleRow();
    while (I + 1 <= FinishRow() && HasRockFloor(I + 1)) ++I;
    return I;
}

inline bool HasSplitFooting(int I)
{
    const Placement& P = Row(I);
    return P.phase == Phase::Espatarrado && std::abs(Dot(P.grip, Right) - CornerU) < 138;
}

// Each rock shoe bed has a top lip in front of the face and a heel embedded in it.
struct RockFooting
{
    Vec3 contact;
    double across, width, projection;
};

inline std::array<RockFooting, 2> Footings(int I)
{
    const auto& Grip = Row(I).grip;
    const Vec3 Foot = FootPoint(I);
    const bool Split = HasSplitFooting(I);
    const double Middle = Dot(Foot, Right);
    std::array<RockFooting, 2> Beds;
    for (int Side = 0; Side < 2; ++Side)
    {
        const double Sign = Side == 0 ? -1.0 : 1.0;
        double Offset = Split ? 42.0 : 23.0;
        double Rise = 0.0;
        // Keep the separate shoe beds out of the lower hand and cable reaches.
        if (std::abs(Grip.z - 480) < 2 && Side == 1) Offset += 38;
        if (std::abs(Grip.z - 1840) < 2) Offset += 35;
        if (std::abs(Grip.z - 2060) < 2 && Side == 1) Offset += 31;
        if (std::abs(Grip.z - 2550) < 2 && Side == 0) Offset += 32;
        if (std::abs(Grip.z - 5470) < 2 && Side == 0) Offset += 58;
        if (std::abs(Grip.z - 6420) < 2) { Offset += 29; Rise += 17; }
        const double U = Middle + Sign * Offset + (Side == 0 ? 0 : 5.0);
        const double Z = Foot.z - 4 + Sign * (Split ? 20.0 : 6.0) + Rise;
        const double Width = Split ? 14.0 : 18.0;
        const double Clearance = DepthAt(U, Z) - Dot(Foot, Into);
        const double Lip = std::clamp(Clearance + 10, 22.0, Split ? 38.0 : 64.0);
        Beds[Side] = {SurfaceAt(U, Z, Lip - 8.0), U, Width, Lip};
    }
    return Beds;
}

inline MoveDirection Direction(int From, int To)
{
    if (To == From + 1) return Row(To).incoming;
    if (To == From - 1)
    {
        const auto D = Row(From).incoming;
        return {-D.vertical, -D.lateral};
    }
    return {};
}

inline CourseProfile MakeProfile()
{
    const auto& Route = RouteLayout();
    CourseProfile C;
    for (int I = 0; I <= FinishRow(); ++I)
    {
        const Placement& P = Row(I);
        C.holds.push_back({I, P.grip, P.kind, P.gripLoad, false});
        C.walking.push_back(P.walking);
        if (I > 0) C.forwardDirections.push_back(P.incoming);
    }
    for (std::size_t I = 0; I < Route.anchors.size(); ++I)
    {
        const Anchor& A = Route.anchors[I];
        C.anchors.push_back(A.row);
        C.anchorHeights.push_back(A.cable.z);
        if (I > 0) C.anchorSagCm.push_back(SpanSag(Route.anchors[I - 1], A));
    }
    C.windPoint = RecoveryRow();
    C.rockfallPoint = ToeRow() + 3;
    C.insectPoint = SaddleRow();
    C.tremorPoint = DihedralRow();
    C.startMessage = "PENARRUSCOS / Follow the limestone spur to the Espatarrado.";
    C.finishMessage = "SECTION COMPLETE / You reached the saddle above the Deva gorge.";
    return C;
}

} // namespace vf::penarruscos
