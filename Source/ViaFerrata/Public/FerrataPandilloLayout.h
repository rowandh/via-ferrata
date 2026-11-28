#pragma once

#include "ClimbSimulation.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace vf::pandillo {

// Section-local centimetres. +X points into the wall.
inline constexpr int LedgeStart = 12;
inline constexpr int SecondWallStart = 21;
inline constexpr int Crest = 33;
inline constexpr int DescentStart = 35;
inline constexpr double MinY = -1450.0;
inline constexpr double MaxY = 500.0;
inline constexpr double MinZ = -240.0;
inline constexpr double MaxZ = 2200.0;
inline constexpr double GridStep = 10.0;
inline constexpr int Across = static_cast<int>((MaxY - MinY) / GridStep) + 1;
inline constexpr int Up = static_cast<int>((MaxZ - MinZ) / GridStep) + 1;

struct HoldPoint {
    double y, z;
    HoldKind kind = HoldKind::Safe;
};

inline constexpr std::array<HoldPoint, 42> Holds{{
    // First wall. The bends in the line follow the larger ribs of the face.
    {0, 0}, {-9, 68}, {7, 133}, {18, 204}, {26, 271}, {30, 342}, {45, 410},
    {31, 480}, {26, 555}, {39, 625}, {55, 701}, {49, 771}, {40, 844},
    // The equipped shelf crosses west on mostly natural holds.
    {-26, 842, HoldKind::Rock}, {-88, 853, HoldKind::Rock}, {-150, 852, HoldKind::Rock},
    {-218, 865}, {-291, 861, HoldKind::Rock}, {-365, 851, HoldKind::Rock},
    {-436, 844, HoldKind::Rock}, {-505, 846, HoldKind::Rock}, {-575, 853},
    // Steeper second wall, with longer reaches between the bars.
    {-589, 930}, {-605, 1008}, {-624, 1084, HoldKind::Rock}, {-648, 1165},
    {-658, 1252, HoldKind::Loose}, {-670, 1332, HoldKind::Rock}, {-691, 1410},
    {-706, 1499}, {-726, 1577}, {-734, 1657, HoldKind::Rock}, {-750, 1735}, {-757, 1813},
    // Turn across the crest before descending the cable-protected shoulder.
    {-821, 1819, HoldKind::Rock}, {-884, 1811, HoldKind::Rock}, {-913, 1743, HoldKind::Rock},
    {-944, 1677, HoldKind::Rock}, {-971, 1603, HoldKind::Rock}, {-1001, 1535, HoldKind::Rock},
    {-1025, 1470, HoldKind::Rock}, {-1060, 1395, HoldKind::Rock}
}};

inline constexpr std::array<int, 12> AnchorRows{0, 4, 8, 12, 16, 21, 25, 29, 33, 35, 38, 41};

inline double Mix(double a, double b, double amount) {
    return a + (b - a) * amount;
}

inline double Ease(double from, double to, double value) {
    const double t = std::clamp((value - from) / (to - from), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

inline double RockNoise(double y, double z) {
    const auto sample = [](int col, int row) {
        std::uint32_t hash = static_cast<std::uint32_t>(col) * 374761393u
            + static_cast<std::uint32_t>(row) * 668265263u + 14471u;
        hash = (hash ^ (hash >> 13)) * 1274126177u;
        return static_cast<double>((hash ^ (hash >> 16)) & 65535u) / 32767.5 - 1.0;
    };
    const int col = static_cast<int>(std::floor(y));
    const int row = static_cast<int>(std::floor(z));
    const double u = Ease(0.0, 1.0, y - col);
    const double v = Ease(0.0, 1.0, z - row);
    return Mix(Mix(sample(col, row), sample(col + 1, row), u),
               Mix(sample(col, row + 1), sample(col + 1, row + 1), u), v);
}

inline double Shelf(double y, double z) {
    const double extent = Ease(-12, 65, -y) * (1.0 - Ease(590, 705, -y));
    return extent * Ease(626, 690, z) * (1.0 - Ease(690, 738, z));
}

inline double Shoulder(double y, double z) {
    return Ease(790, 960, -y) * Ease(1150, 1320, z);
}

inline double AuthoredFaceX(double y, double z) {
    const double west = Ease(115, 570, -y);
    // The first face leans inward and the upper line passes a shallow overhang.
    const double wall = 0.15 * z + 82.0 * west
        + west * Ease(845, 1030, z) * (37.0 - 0.22 * (z - 1000));
    const double downclimb = 305.0 + 0.65 * (z - 1810) + 0.16 * (-y - 920);
    const double layers = z + 0.18 * y + 32.0 * RockNoise(y / 245, z / 310);
    const double brokenBeds = 16.0 * RockNoise(y / 160, layers / 83)
        + 9.0 * RockNoise(y / 68, layers / 41)
        + 3.0 * RockNoise(y / 23, layers / 21);
    const double rockRibs = 18.0 * RockNoise(y / 215, z / 255);
    // The face curves back into the georeferenced hillside beyond the route.
    const double wings = 1040.0 * Ease(260, MaxY, y)
        + 1050.0 * Ease(1170, -MinY, -y) + 1290.0 * Ease(1870, MaxZ, z);
    return Mix(wall, downclimb, Shoulder(y, z)) + rockRibs + brokenBeds + wings
        - Shelf(y, z) * (147.0 + 20.0 * RockNoise(y / 174, 1.7));
}

inline const std::vector<double>& FaceGrid() {
    static const std::vector<double> grid = [] {
        std::vector<double> vertices;
        vertices.reserve(Across * Up);
        for (int row = 0; row < Up; ++row)
            for (int column = 0; column < Across; ++column)
                vertices.push_back(AuthoredFaceX(MinY + column * GridStep, MinZ + row * GridStep));
        return vertices;
    }();
    return grid;
}

inline bool SampleFaceX(double y, double z, double& x) {
    if (!std::isfinite(y) || !std::isfinite(z) || y < MinY || y > MaxY || z < MinZ || z > MaxZ)
        return false;
    const double column = (y - MinY) / GridStep;
    const double row = (z - MinZ) / GridStep;
    const int cellColumn = std::min(static_cast<int>(column), Across - 2);
    const int cellRow = std::min(static_cast<int>(row), Up - 2);
    const double u = column - cellColumn;
    const double v = row - cellRow;
    const int a = cellRow * Across + cellColumn;
    const int c = a + Across + 1;
    const int middle = a + (u >= v ? 1 : Across);
    const auto& grid = FaceGrid();
    // Use the same two triangles and the same diagonal as the rendered wall.
    x = grid[a] * (1.0 - std::max(u, v)) + grid[middle] * std::abs(u - v) + grid[c] * std::min(u, v);
    return true;
}

inline double FaceX(double y, double z) {
    double depth = 0;
    SampleFaceX(y, z, depth);
    return depth;
}

struct Staple {
    Vec3 grip;
    double yaw, width, leftDepth, rightDepth;
};

inline Staple FitStaple(const HoldPoint& hold) {
    constexpr double pi = 3.14159265358979323846;
    constexpr double embed = 7.5;
    const double width = hold.y < -560 ? 32.0 : 30.0;
    const double reach = width * 0.5 + 7.0;
    const double tangent = (FaceX(hold.y + 20.0, hold.z) - FaceX(hold.y - 20.0, hold.z)) / 40.0;
    const double yaw = std::clamp(-std::atan(tangent), -pi / 10.0, pi / 10.0);
    const double sine = std::sin(yaw), cosine = std::cos(yaw);
    double x = FaceX(hold.y, hold.z);
    for (int sample = -5; sample <= 5; ++sample) {
        const double offset = reach * sample / 5;
        x = std::min(x, FaceX(hold.y + offset * cosine, hold.z) + offset * sine);
    }
    const Vec3 grip{x - 17.5, hold.y, hold.z};
    const auto depth = [&](double side) {
        const double legX = grip.x - side * reach * sine;
        const double legY = grip.y + side * reach * cosine;
        double lower = 0, upper = 60.0;
        for (int step = 0; step < 16; ++step) {
            const double t = (lower + upper) * 0.5;
            if (legX + t * cosine < FaceX(legY + t * sine, grip.z)) lower = t;
            else upper = t;
        }
        return upper + embed;
    };
    return {grip, yaw * 180.0 / pi, width, depth(-1.0), depth(1.0)};
}

inline Vec3 RockGrip(const HoldPoint& hold, int side) {
    const double y = hold.y + (side == 0 ? -11.0 : 11.0);
    return {FaceX(y, hold.z) - 2.5, y, hold.z};
}

struct Anchor {
    Vec3 cable;
    Vec3 rockMount;
};

inline std::array<Anchor, AnchorRows.size()> FitAnchors() {
    std::array<Anchor, AnchorRows.size()> anchors{};
    for (std::size_t index = 0; index < AnchorRows.size(); ++index) {
        const int row = AnchorRows[index];
        const auto& hold = Holds[row];
        const bool isLedge = row > LedgeStart && row < SecondWallStart;
        const bool isDescent = row >= DescentStart;
        const double y = hold.y + (isDescent ? 30.0 : isLedge ? 51.0 : 42.0);
        const double z = hold.z - (isDescent ? 39.0 : isLedge ? 34.0 : 8.0);
        const double face = FaceX(y, z);
        anchors[index] = {{face - 30.0, y, z}, {face + 7.0, y, z}};
    }

    for (std::size_t index = 1; index < anchors.size(); ++index) {
        auto& start = anchors[index - 1].cable;
        auto& end = anchors[index].cable;
        double move = 0;
        for (int sample = 0; sample <= 48; ++sample) {
            const double t = sample / 48.0;
            const double y = Mix(start.y, end.y, t), z = Mix(start.z, end.z, t);
            // Check around the path as well as at its centre to leave room for a rotated gate.
            for (const double dy : {-12.0, 0.0, 12.0})
                for (const double dz : {-12.0, 0.0, 12.0})
                    move = std::max(move, Mix(start.x, end.x, t) - FaceX(y + dy, z + dz) + 23.0);
        }
        start.x -= move;
        end.x -= move;
    }
    return anchors;
}

inline Vec3 StandingPosition(const Hold& hold) {
    Vec3 stance = hold.position;
    if (hold.kind == HoldKind::Rock) stance.x -= 19.0;
    for (const double lean : {-ClimbSimulation::LeanOffset, 0.0, ClimbSimulation::LeanOffset})
        for (const double pin : {-9.0, 9.0})
            stance.x = std::min(stance.x, FaceX(stance.y + lean + pin, stance.z - 50.0) + 20.0);
    return stance;
}

inline CourseProfile MakeProfile() {
    CourseProfile course;
    course.holds.reserve(Holds.size());
    for (std::size_t row = 0; row < Holds.size(); ++row) {
        const auto& point = Holds[row];
        Vec3 position = point.kind == HoldKind::Rock ? RockGrip(point, 0) : FitStaple(point).grip;
        if (point.kind == HoldKind::Rock) {
            position.x = (position.x + RockGrip(point, 1).x) * 0.5;
            position.y = point.y;
        }
        course.holds.push_back({static_cast<int>(row), position, point.kind});
    }
    course.anchors.assign(AnchorRows.begin(), AnchorRows.end());
    for (const auto& anchor : FitAnchors()) course.anchorHeights.push_back(anchor.cable.z);
    course.windPoint = 14;
    course.rockfallPoint = 28;
    course.insectPoint = 18;
    course.tremorPoint = 32;
    course.startMessage = "PANDILLO / Climb the first wall to the equipped shelf.";
    course.finishMessage = "SECTION COMPLETE / The descent opens onto the Pas valley.";
    return course;
}

} // namespace vf::pandillo
