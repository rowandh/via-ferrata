#pragma once

#include "ClimbSimulation.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace vf::sorrosal {

// Section centimetres. +X is west/upstream and +Y is north.
inline constexpr double Pi = 3.14159265358979323846;
inline constexpr double MinY = -500, MaxY = 2050, MinZ = -2800, MaxZ = 2340, GridStep = 10;
inline constexpr int Across = static_cast<int>((MaxY - MinY) / GridStep) + 1;
inline constexpr int Up = static_cast<int>((MaxZ - MinZ) / GridStep) + 1;
inline constexpr double TunnelHalfWidth = 94;
inline constexpr double TunnelHeadroom = 222;
inline constexpr double BridgeFootRadius = 1.05;
inline constexpr double BridgeRailOffset = 30;
inline constexpr double BridgeRailHeight = 111;
inline constexpr double BridgeWireOffset = 50;
inline constexpr double BridgeWireHeight = 142;
inline constexpr int BridgeBankRows = 20, BridgeBankColumns = 26;
inline constexpr int BridgeLifelineRow = 4, BridgeLifelineColumn = 24;
inline constexpr double BridgeEyeHeight = 3.1;
inline constexpr Vec3 BridgeNear{5393, 4133, 2418};
inline constexpr Vec3 BridgeFar{5638, 4504, 2428};
inline constexpr double BridgeLength = 444.58;
inline constexpr Vec3 BridgeRight{(BridgeFar.y - BridgeNear.y) / BridgeLength,
    -(BridgeFar.x - BridgeNear.x) / BridgeLength, 0};
inline constexpr Vec3 GorgeFlow{-BridgeRight.x, -BridgeRight.y, 0};

inline double Mix(double a, double b, double t) { return a + (b - a) * t; }

inline Vec3 Mix(const Vec3& a, const Vec3& b, double t) {
    return {Mix(a.x, b.x, t), Mix(a.y, b.y, t), Mix(a.z, b.z, t)};
}

inline double Ease(double a, double b, double value) {
    const double t = std::clamp((value - a) / (b - a), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

inline double Noise(double x, double y) {
    const auto value = [](int col, int row) {
        std::uint32_t hash = static_cast<std::uint32_t>(col) * 374761393u
            + static_cast<std::uint32_t>(row) * 668265263u + 371391u;
        hash = (hash ^ (hash >> 13)) * 1274126177u;
        return static_cast<double>((hash ^ (hash >> 16)) & 65535u) / 32767.5 - 1.0;
    };
    const int col = static_cast<int>(std::floor(x)), row = static_cast<int>(std::floor(y));
    const double u = Ease(0, 1, x - col), v = Ease(0, 1, y - row);
    return Mix(Mix(value(col, row), value(col + 1, row), u),
        Mix(value(col, row + 1), value(col + 1, row + 1), u), v);
}

inline double Bedding(double y, double z) {
    // Intensely folded sandstone and shale. A softer outer limb grades into inclined plates.
    const double fold = (y - 440.0) / 670.0;
    return z + 370.0 * fold * fold / (1.0 + 0.65 * fold * fold) - 0.21 * y
        + 21.0 * Noise(y / 390.0, z / 350.0);
}

inline double Sandstone(double y, double z) {
    const double bed = Bedding(y, z);
    const double cycle = std::sin(bed * 0.104 + 0.35 * std::sin(bed * 0.016));
    return Ease(-0.28, 0.75, cycle) * (0.82 + 0.18 * std::cos(bed * 0.037));
}

inline double AuthoredFaceX(double y, double z) {
    const double along = 1.10 * y - 0.28 * std::max(0.0, y - 740.0);
    const double up = 0.60 * std::min(680.0, z) + 0.34 * std::max(0.0, z - 680.0);
    const double ladder = Ease(1360, 1480, y) * (1.0 - Ease(1730, 1980, y))
        * Ease(500, 635, z) * (1.0 - Ease(1920, 2080, z));
    const double ladderLine = 1.10 * 1570.0 - 0.28 * (1570.0 - 740.0) + 0.12 * (y - 1570.0);
    const double bed = Bedding(y, z);
    const double laminations = -14.0 * Sandstone(y, z) + 4.2 * std::sin(bed * 0.206)
        + 1.8 * std::sin(bed * 0.397);
    const double broken = 24.0 * Noise(y / 203, z / 278) + 6.0 * Noise(y / 71, bed / 52)
        + 1.6 * Noise(y / 19, bed / 17);
    const double seams = 325.0 * (1.0 - Ease(MinY, -210, y)) + 240.0 * Ease(2070, MaxZ, z);
    return 77.0 + Mix(along, ladderLine, ladder) + up + laminations + broken + seams;
}

inline const std::vector<double>& FaceGrid() {
    static const std::vector<double> grid = [] {
        std::vector<double> values;
        values.reserve(Across * Up);
        for (int row = 0; row < Up; ++row)
            for (int col = 0; col < Across; ++col)
                values.push_back(AuthoredFaceX(MinY + GridStep * col, MinZ + GridStep * row));
        return values;
    }();
    return grid;
}

inline bool SampleFaceX(double y, double z, double& x) {
    if (!std::isfinite(y) || !std::isfinite(z) || y < MinY || y > MaxY || z < MinZ || z > MaxZ)
        return false;
    const double col = (y - MinY) / GridStep, row = (z - MinZ) / GridStep;
    const int c = std::min(static_cast<int>(col), Across - 2), r = std::min(static_cast<int>(row), Up - 2);
    const double u = col - c, v = row - r;
    const int a = r * Across + c;
    const auto& grid = FaceGrid();
    x = grid[a] * (1.0 - std::max(u, v)) + grid[a + (u >= v ? 1 : Across)] * std::abs(u - v)
        + grid[a + Across + 1] * std::min(u, v);
    return true;
}

inline double FaceX(double y, double z) {
    double x = 0;
    SampleFaceX(y, z, x);
    return x;
}

struct WallPoint {
    double y, z;
    HoldKind kind = HoldKind::Safe;
};

inline constexpr std::array<WallPoint, 36> WallHolds{{
    {0, 0, HoldKind::Rock}, {19, 63}, {48, 124}, {69, 155, HoldKind::Rock}, {89, 190, HoldKind::Rock},
    {143, 250}, {164, 285, HoldKind::Rock}, {192, 313, HoldKind::Rock}, {224, 345, HoldKind::Rock},
    {249, 378}, {273, 414, HoldKind::Rock}, {298, 442}, {332, 461, HoldKind::Rock}, {365, 489, HoldKind::Rock},
    {428, 534, HoldKind::Loose}, {457, 554, HoldKind::Rock}, {489, 568, HoldKind::Rock}, {527, 600, HoldKind::Rock},
    {550, 623}, {581, 642, HoldKind::Rock}, {612, 670}, {641, 687, HoldKind::Rock}, {674, 702, HoldKind::Rock},
    {740, 713}, {778, 726, HoldKind::Rock}, {817, 718, HoldKind::Rock}, {895, 707, HoldKind::Rock}, {973, 685},
    {1054, 673, HoldKind::Rock}, {1135, 676, HoldKind::Rock}, {1212, 660}, {1286, 654, HoldKind::Rock},
    {1359, 646}, {1390, 645, HoldKind::Rock}, {1430, 642, HoldKind::Rock}, {1493, 647, HoldKind::Rock}
}};

struct LadderBank {
    double y, firstZ;
};

inline constexpr std::array<LadderBank, 3> LadderBanks{{{1529, 666}, {1590, 1092}, {1654, 1519}}};
inline constexpr double LadderRungPitch = 32;
inline constexpr double LadderRungWidth = 44;
inline constexpr int RungsPerBank = 13;
inline constexpr int LadderFirst = static_cast<int>(WallHolds.size());
inline constexpr int LadderLast = LadderFirst + RungsPerBank * static_cast<int>(LadderBanks.size()) - 1;
inline constexpr int LadderMiddle = LadderFirst + RungsPerBank + RungsPerBank / 2;
inline constexpr int LandingSegments = 11;
inline constexpr int LandingFirst = LadderLast + 1;
inline constexpr int TunnelFirst = LandingFirst + LandingSegments - 1;
inline constexpr int TunnelSegments = 29;
inline constexpr int TunnelMiddle = TunnelFirst + TunnelSegments / 2;
inline constexpr int TunnelLast = TunnelFirst + TunnelSegments;
inline constexpr int WindowSegments = 15;
inline constexpr int BridgeFirst = TunnelLast + WindowSegments;
inline constexpr int BridgeSegments = 7;
inline constexpr int BridgeMiddle = BridgeFirst + BridgeSegments / 2;
inline constexpr int BridgeLast = BridgeFirst + BridgeSegments;
inline constexpr int ExitSegments = 13;
inline constexpr int FinishRow = BridgeLast + ExitSegments;

inline bool IsLadder(int row) { return row >= LadderFirst && row <= LadderLast; }
inline bool IsTunnel(int row) { return row >= TunnelFirst && row <= TunnelLast; }
inline bool IsBridge(int row) { return row >= BridgeFirst && row <= BridgeLast; }
inline bool IsWalking(int row) { return row >= LandingFirst && row <= FinishRow; }

inline Vec3 LadderRung(int bank, double rung) {
    const auto& data = LadderBanks[bank];
    const double endZ = data.firstZ + LadderRungPitch * (RungsPerBank - 1);
    const double start = FaceX(data.y, data.firstZ), end = FaceX(data.y, endZ);
    double inset = 28.0;
    for (int i = 0; i <= 24; ++i) {
        const double t = i / 24.0;
        const double z = Mix(data.firstZ, endZ, t);
        for (double side : {-25.0, 0.0, 25.0})
            inset = std::max(inset, Mix(start, end, t) - FaceX(data.y + side, z) + 12.0);
    }
    return {Mix(start, end, rung / (RungsPerBank - 1)) - inset,
        data.y, data.firstZ + LadderRungPitch * rung};
}

inline Vec3 TunnelCenter(double t) {
    return {Mix(2890.0, 4341.0, t) + 115 * std::sin(Pi * t) - 96 * std::sin(2 * Pi * t),
        Mix(2255.0, 3784.0, t), Mix(1740.0, 2040.0, t) + 14 * std::sin(2 * Pi * t)};
}

inline Vec3 TunnelRight(double t) {
    const Vec3 a = TunnelCenter(t - 0.001), b = TunnelCenter(t + 0.001);
    const double length = std::hypot(b.x - a.x, b.y - a.y);
    return {(b.y - a.y) / length, -(b.x - a.x) / length, 0};
}

inline Vec3 TunnelSection(double t, double across, double aboveFloor) {
    Vec3 p = TunnelCenter(t);
    const Vec3 right = TunnelRight(t);
    p.x += right.x * across;
    p.y += right.y * across;
    p.z += aboveFloor;
    return p;
}

inline Vec3 BridgeDeck(double t, double across = 0) {
    Vec3 p = Mix(BridgeNear, BridgeFar, t);
    p.x += BridgeRight.x * across;
    p.y += BridgeRight.y * across;
    p.z -= 22.0 * std::sin(Pi * t);
    return p;
}

inline Vec3 LandingCenter(double t) {
    const auto last = LadderRung(static_cast<int>(LadderBanks.size()) - 1, RungsPerBank - 1.0);
    const Vec3 start{last.x - 67, last.y + 14, last.z - 148};
    Vec3 p = Mix(start, TunnelCenter(0), t);
    p.x += 41 * std::sin(Pi * t);
    return p;
}

inline Vec3 WindowCenter(double t) {
    Vec3 p = Mix(TunnelCenter(1), BridgeNear, t);
    p.y -= 59 * std::sin(Pi * t);
    p.z += 12.0 * std::sin(2 * Pi * t);
    return p;
}

inline Vec3 ExitCenter(double t) {
    Vec3 p = Mix(BridgeFar, Vec3{6330, 4880, 2980}, t);
    p.y += 51 * std::sin(Pi * t);
    p.z -= 94 * std::sin(Pi * t);
    return p;
}

inline Vec3 BridgeBankSurface(bool far, int row, int column) {
    const auto curve = far ? ExitCenter : WindowCenter;
    const double away = static_cast<double>(row) / BridgeBankRows;
    const double across = 2.0 * column / BridgeBankColumns - 1.0;
    const double t = far ? away * 0.29 : 1.0 - away * 0.22;
    const Vec3 center = curve(t), before = curve(t - 0.001), after = curve(t + 0.001);
    const double dx = after.x - before.x, dy = after.y - before.y;
    const double length = std::hypot(dx, dy);
    const double width = Mix(93.0, 149.0, Ease(0, 0.86, away)) + 14.0 * Noise(away * 4.7, across * 1.55);
    const double offset = across * width / length;
    const double height = -7.0 + 4.0 * Noise(away * 7.5, across * 4.25) + 11.0 * across * across;
    return {center.x + dy * offset, center.y - dx * offset, center.z + height};
}

inline Vec3 WalkingFloor(int row) {
    if (row < TunnelFirst) return LandingCenter((row - LadderLast) / static_cast<double>(LandingSegments));
    if (row < TunnelLast) return TunnelCenter((row - TunnelFirst) / static_cast<double>(TunnelSegments));
    if (row < BridgeFirst) return WindowCenter((row - TunnelLast) / static_cast<double>(WindowSegments));
    if (row <= BridgeLast) return BridgeDeck((row - BridgeFirst) / static_cast<double>(BridgeSegments));
    return ExitCenter((row - BridgeLast) / static_cast<double>(ExitSegments));
}

inline Vec3 WalkForward(int row) {
    const Vec3 a = WalkingFloor(std::max(LandingFirst, row - 1));
    const Vec3 b = WalkingFloor(std::min(FinishRow, row + 1));
    const double magnitude = std::hypot(b.x - a.x, b.y - a.y);
    return magnitude > 0 ? Vec3{(b.x - a.x) / magnitude, (b.y - a.y) / magnitude, 0} : Vec3{0, 1, 0};
}

inline Vec3 WalkRight(int row) {
    const auto forward = WalkForward(row);
    return {forward.y, -forward.x, 0};
}

inline Vec3 WalkingContact(int row, int side) {
    const double hand = side == 0 ? -8.0 : 8.0;
    const Vec3 forward = WalkForward(row);
    Vec3 p = WalkingFloor(row);
    if (IsBridge(row)) {
        const double t = (row - BridgeFirst) / static_cast<double>(BridgeSegments);
        // Both hands follow the upslope rail while the feet cross the narrow deck.
        p = BridgeDeck(std::clamp(t + hand / BridgeLength, 0.0, 1.0), BridgeRailOffset);
        p.z += BridgeRailHeight;
        return p;
    }
    if (IsTunnel(row)) {
        const double t = (row - TunnelFirst) / static_cast<double>(TunnelSegments);
        return TunnelSection(t, TunnelHalfWidth - 4.0, 143.0 + 5 * std::sin(t * Pi * 7.0 + hand * 0.09));
    }
    const Vec3 right = WalkRight(row);
    return {p.x + right.x * 58 + forward.x * hand, p.y + right.y * 58 + forward.y * hand, p.z + 130};
}

struct Staple {
    Vec3 grip;
    double yaw, width, leftDepth, rightDepth;
};

inline Staple FitStaple(const WallPoint& hold) {
    const double width = hold.y < 800 ? 28 : 31;
    const double reach = width * 0.5 + 7.0;
    const double tangent = (FaceX(hold.y + 15, hold.z) - FaceX(hold.y - 15, hold.z)) / 30;
    const double yaw = std::clamp(-std::atan(tangent), -0.70, 0.45);
    const double sine = std::sin(yaw), cosine = std::cos(yaw);
    double front = FaceX(hold.y, hold.z);
    for (int i = -5; i <= 5; ++i) {
        const double s = reach * i / 5;
        front = std::min(front, FaceX(hold.y + s * cosine, hold.z) + s * sine);
    }
    const Vec3 grip{front - 15.5, hold.y, hold.z};
    const auto depth = [&](double side) {
        const double x = grip.x - side * reach * sine, y = grip.y + side * reach * cosine;
        double a = 0, b = 110;
        for (int i = 0; i < 14; ++i) {
            const double d = (a + b) * 0.5;
            if (x + d * cosine < FaceX(y + d * sine, grip.z)) a = d;
            else b = d;
        }
        return b + 7.5;
    };
    return {grip, yaw * 180.0 / Pi, width, depth(-1.0), depth(1.0)};
}

inline Vec3 RockGrip(const WallPoint& hold, int side) {
    const double y = hold.y + (side == 0 ? -11.0 : 11.0);
    return {FaceX(y, hold.z) - 2.6, y, hold.z};
}

inline Vec3 GripCenter(int row) {
    if (row < LadderFirst) {
        const auto& wall = WallHolds[row];
        if (wall.kind != HoldKind::Rock) return FitStaple(wall).grip;
        return Mix(RockGrip(wall, 0), RockGrip(wall, 1), 0.5);
    }
    if (IsLadder(row)) return LadderRung((row - LadderFirst) / RungsPerBank, (row - LadderFirst) % RungsPerBank);
    const Vec3 floor = WalkingFloor(row);
    // A standing row is indexed by the climber's shoulder height along the course.
    return {floor.x + 70, floor.y, floor.z + 150};
}

inline Vec3 StandingPosition(const Hold& hold) {
    Vec3 p = hold.position;
    if (IsWalking(hold.row)) return p;
    if (hold.kind == HoldKind::Rock) p.x -= 19;
    for (double lean : {-ClimbSimulation::LeanOffset, 0., ClimbSimulation::LeanOffset})
        for (double pin : {-9., 9.})
            p.x = std::min(p.x, FaceX(p.y + lean + pin, p.z - 50.0) + 20.0);
    return p;
}

struct Anchor {
    Vec3 cable, mount;
};

inline constexpr std::array<int, 24> AnchorRows{0, 7, 13, 20, 27, LadderFirst,
    LadderFirst + RungsPerBank - 1, LadderFirst + 2 * RungsPerBank - 1, LadderLast,
    LandingFirst + 4, TunnelFirst, TunnelFirst + 5, TunnelFirst + 10, TunnelFirst + 15,
    TunnelFirst + 20, TunnelFirst + 25, TunnelLast, TunnelLast + 5, TunnelLast + 10,
    BridgeFirst, BridgeLast, BridgeLast + 4, BridgeLast + 8, FinishRow};

inline std::array<Anchor, AnchorRows.size()> FitAnchors() {
    std::array<Anchor, AnchorRows.size()> anchors{};
    for (std::size_t i = 0; i < anchors.size(); ++i) {
        const int row = AnchorRows[i];
        const Vec3 grip = GripCenter(row);
        if (!IsWalking(row)) {
            const bool ladder = IsLadder(row);
            const double y = grip.y + (ladder ? 47.0 : 42.0);
            const double z = grip.z - (ladder ? 9.0 : 13.0);
            const double face = FaceX(y, z);
            anchors[i] = {{std::min(face - 30, grip.x + 27), y, z}, {face + 7, y, z}};
        } else if (IsBridge(row)) {
            const double t = (row - BridgeFirst) / static_cast<double>(BridgeSegments);
            Vec3 cable = BridgeDeck(t, BridgeWireOffset);
            Vec3 mount = BridgeBankSurface(row == BridgeLast, BridgeLifelineRow, BridgeLifelineColumn);
            cable.z += BridgeWireHeight;
            mount.z += BridgeEyeHeight;
            anchors[i] = {cable, mount};
        } else if (IsTunnel(row)) {
            const double t = (row - TunnelFirst) / static_cast<double>(TunnelSegments);
            anchors[i] = {TunnelSection(t, 62.0, 109.0), TunnelSection(t, TunnelHalfWidth + 7.0, 109.0)};
        } else {
            const Vec3 floor = WalkingFloor(row), right = WalkRight(row);
            anchors[i] = {{floor.x + right.x * 38, floor.y + right.y * 38, floor.z + 124},
                {floor.x + right.x * 68, floor.y + right.y * 68, floor.z + 116}};
        }
    }
    // A sighted cable run can cross a protruding fold between bolts. Translate its ends
    // into free air before deriving the simulation's fall heights from these same anchors.
    for (std::size_t i = 1; i < anchors.size() && AnchorRows[i] <= LadderLast; ++i) {
        double retreat = 0;
        for (int step = 0; step <= 32; ++step) {
            const Vec3 p = Mix(anchors[i - 1].cable, anchors[i].cable, step / 32.0);
            for (double dy : {-10., 0., 10.})
                for (double dz : {-10., 0., 10.})
                    retreat = std::max(retreat, p.x - FaceX(p.y + dy, p.z + dz) + 23.0);
        }
        anchors[i - 1].cable.x -= retreat;
        anchors[i].cable.x -= retreat;
    }
    return anchors;
}

inline CourseProfile MakeProfile() {
    CourseProfile course;
    course.holds.reserve(FinishRow + 1);
    for (int row = 0; row <= FinishRow; ++row) {
        const HoldKind kind = row < LadderFirst ? WallHolds[row].kind : IsLadder(row) ? HoldKind::Safe : HoldKind::Rock;
        course.holds.push_back({row, GripCenter(row), kind});
    }
    course.anchors.assign(AnchorRows.begin(), AnchorRows.end());
    for (const auto& anchor : FitAnchors()) course.anchorHeights.push_back(anchor.cable.z);
    course.windPoint = BridgeMiddle;
    course.rockfallPoint = 11;
    course.insectPoint = BridgeLast + 6;
    course.tremorPoint = LandingFirst + 5;
    course.startMessage = "SORROSAL / Follow the folded rock to the waterfall ladders.";
    course.finishMessage = "SECTION COMPLETE / The gorge opens above Broto.";
    return course;
}

} // namespace vf::sorrosal
