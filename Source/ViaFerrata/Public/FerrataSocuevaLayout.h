#pragma once

#include "ClimbSimulation.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <vector>

namespace vf::socueva {

inline constexpr Vec3 MeadowCrest{-7723, 1910, 11460};

// Section centimetres in the IGN east, south and up frame.
enum WallId { FirstWall, SecondWall, LastWall };
enum class Phase { Approach, SharedClimb, Fork, K5, Traverse, Meadow, SecondClimb, RightExit, UpperGrass, LastClimb, FinishTrail };

inline Vec3 Add(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 Difference(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 Scale(Vec3 p, double k) { return {p.x * k, p.y * k, p.z * k}; }
inline Vec3 Between(Vec3 a, Vec3 b, double t) { return Add(a, Scale(Difference(b, a), t)); }
inline double DotXY(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y; }
inline double Length(Vec3 p) { return std::hypot(p.x, p.y, p.z); }
inline Vec3 RightOf(Vec3 p) { return {-p.y, p.x, 0.0}; }
inline Vec3 HorizontalUnit(Vec3 p) {
    const double n = std::hypot(p.x, p.y);
    return n > 1.e-6 ? Vec3{p.x / n, p.y / n, 0} : Vec3{1, 0, 0};
}

inline double Ease(double x) {
    const double t = std::clamp(x, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

inline double Mix(double a, double b, double t) { return a + (b - a) * t; }

inline double RockNoise(double x, double y) {
    const auto lattice = [](int a, int b) {
        std::uint32_t h = static_cast<std::uint32_t>(a) * 374761393u
            + static_cast<std::uint32_t>(b) * 668265263u + 37725671u;
        h = (h ^ (h >> 13)) * 1274126177u;
        return static_cast<double>((h ^ (h >> 16)) & 65535u) / 32767.5 - 1.0;
    };
    const int a = static_cast<int>(std::floor(x)), b = static_cast<int>(std::floor(y));
    const double u = Ease(x - a), v = Ease(y - b);
    const double low = Mix(lattice(a, b), lattice(a + 1, b), u);
    const double high = Mix(lattice(a, b + 1), lattice(a + 1, b + 1), u);
    return Mix(low, high, v);
}

inline double FractureCourse(double u, double z) {
    return z + 0.31 * u + 47 * RockNoise(u / 428.0, z / 490.0);
}

struct Wall {
    Vec3 into;
    double width;
    double thickness;
    std::vector<Vec3> spine;
};

inline const std::array<Wall, 3>& Walls() {
    static const std::array<Wall, 3> data{{
        {HorizontalUnit({-0.73, -0.68, 0}), 1190, 925, {
            {219, 167, -429}, {127, 91, -107}, {-8, -11, 154}, {-98, -105, 637},
            {-183, -198, 1129}, {-291, -306, 1735}, {-432, -348, 2330},
            {-511, -421, 3018}, {-570, -476, 3623}, {-652, -624, 4262},
            {-712, -691, 4890}, {-785, -787, 5410}, {-844, -836, 5680},
            {-903, -904, 5944}, {-992, -954, 6280},
            {-1140, -1026, 6645}, {-1046, -965, 6890}, {-997, -940, 7000},
            {-1142, -1048, 7360}, {-1380, -1195, 7815}, {-1560, -1315, 8185},
            {-1444, -1244, 8425}, {-1745, -1395, 8830}, {-2050, -1550, 9180},
            {-2315, -1625, 9380}, {-2468, -1670, 9555}, {-2820, -1765, 10010},
            {-3198, -1875, 10467}
        }},
        {HorizontalUnit({-0.94, -0.34, 0}), 925, 725, {
            {-8235, 2840, 11625}, {-8625, 2710, 12374}, {-9185, 2540, 13087},
            {-9805, 2420, 13762}, {-10555, 2210, 14940}, {-11145, 2010, 15820},
            {-11065, 2085, 16002}, {-11500, 1885, 16630}, {-11780, 1640, 17060},
            {-12295, 1340, 17655}, {-12677, 1150, 18006}, {-12835, 995, 18250}
        }},
        {HorizontalUnit({-0.94, 0.35, 0}), 610, 510, {
            {-23655, 9390, 20723}, {-23820, 9520, 21015}, {-24110, 9580, 21316},
            {-24300, 9600, 21570}
        }}
    }};
    return data;
}

inline Vec3 Spine(const Wall& wall, double z) {
    const auto& p = wall.spine;
    const auto after = std::upper_bound(p.begin(), p.end(), z,
        [](double height, const Vec3& point) { return height < point.z; });
    const auto index = std::clamp<std::ptrdiff_t>(after - p.begin() - 1, 0, p.size() - 2);
    const Vec3 a = p[index], b = p[index + 1];
    return Between(a, b, (z - a.z) / (b.z - a.z));
}

struct FaceGrid {
    Vec3 into, right;
    double firstZ, du, dz;
    int rows, columns;
    std::vector<double> center;
    std::vector<double> depth;

    double U(int row, int column) const { return center[row] + (column - (columns - 1) * 0.5) * du; }
    double Z(int row) const { return firstZ + row * dz; }

    Vec3 Point(int row, int column) const {
        Vec3 p = Add(Scale(into, depth[row * columns + column]), Scale(right, U(row, column)));
        p.z = Z(row);
        return p;
    }

    bool Sample(double u, double z, double& value) const {
        if (z < firstZ || z > Z(rows - 1)) return false;
        const double r = (z - firstZ) / dz;
        const int row = std::min(static_cast<int>(r), rows - 2);
        const double v = r - row;
        const double c = (u - Mix(center[row], center[row + 1], v)) / du + (columns - 1) * 0.5;
        if (c < 0 || c > columns - 1) return false;
        const int column = std::min(static_cast<int>(c), columns - 2);
        const double s = c - column;
        const int i = row * columns + column;
        value = depth[i] * (1.0 - std::max(s, v))
            + depth[i + (s >= v ? 1 : columns)] * std::abs(s - v)
            + depth[i + columns + 1] * std::min(s, v);
        return true;
    }
};

inline const std::array<FaceGrid, 3>& Faces() {
    static const auto surfaces = [] {
        constexpr double vertexSpacing = 23.0;
        std::array<FaceGrid, 3> result;
        for (std::size_t index = 0; index < result.size(); ++index) {
            FaceGrid& grid = result[index];
            const Wall& wall = Walls()[index];
            grid.into = wall.into;
            grid.right = RightOf(grid.into);
            grid.firstZ = wall.spine.front().z - (index == FirstWall ? 295.0 : 225.0);
            const double height = wall.spine.back().z + 11.0 - grid.firstZ;
            grid.rows = 1 + static_cast<int>(std::ceil(height / vertexSpacing));
            grid.columns = 1 + 2 * static_cast<int>(std::ceil(wall.width / vertexSpacing));
            grid.du = 2.0 * wall.width / (grid.columns - 1);
            grid.dz = height / (grid.rows - 1);
            grid.center.resize(grid.rows);
            grid.depth.resize(grid.rows * grid.columns);
            for (int row = 0; row < grid.rows; ++row) {
                const double z = grid.Z(row);
                const Vec3 p = Spine(wall, z);
                grid.center[row] = DotXY(p, grid.right);
                double centerDepth = DotXY(p, grid.into);
                if (index == SecondWall) {
                    // The low toe rises from the meadow instead of overlying the last grass step.
                    const double apron = 210 * (1.0 - Ease((z - grid.firstZ) / 139.0));
                    const double lowerRib = 45 * Ease((z - 11694.0) / 240.0) * (1.0 - Ease((z - 12008.0) / 232.0));
                    const double upperRib = 29 * Ease((z - 15280.0) / 290.0) * (1.0 - Ease((z - 15635.0) / 165.0));
                    centerDepth += apron - lowerRib - upperRib;
                }
                if (index == LastWall)
                    centerDepth -= 49 * Ease((z - grid.firstZ) / 250.0) * (1.0 - Ease((z - 20845.0) / 131.0));
                for (int col = 0; col < grid.columns; ++col) {
                    const double u = grid.U(row, col), offset = u - grid.center[row];
                    const double seam = FractureCourse(u, z);
                    const double shoulder = wall.width * 0.34 * std::pow(std::abs(offset) / wall.width, 2.15);
                    const double ribs = 29 * RockNoise((u + 0.17 * z) / 152.0, z / 403.0)
                        + 17 * RockNoise((u - 0.22 * z) / 338.0, z / 532.0);
                    const double chips = 8.3 * RockNoise(u / 62.0, seam / 103.0)
                        + 3.1 * RockNoise(u / 31.0, seam / 39.0);
                    const double fissure = std::pow(std::max(0.0, RockNoise(u / 189, seam / 87)), 2.4);
                    const double rough = 1.0 + 0.6 * Ease(std::abs(offset) / 766.0);
                    grid.depth[row * grid.columns + col] = centerDepth + shoulder + rough * (ribs + chips + 24 * fissure);
                }
            }
        }
        return result;
    }();
    return surfaces;
}

inline Vec3 SurfaceAt(int wall, double u, double z, double clearance = 0.0) {
    const FaceGrid& face = Faces()[wall];
    double d = DotXY(Spine(Walls()[wall], z), face.into);
    face.Sample(u, z, d);
    Vec3 p = Add(Scale(face.into, d - clearance), Scale(face.right, u));
    p.z = z;
    return p;
}

inline bool SampleFace(Vec3 point, Vec3 forward, double& distance) {
    const Vec3 f = HorizontalUnit(forward);
    bool sampled = false;
    for (const FaceGrid& face : Faces()) {
        const double advance = DotXY(f, face.into);
        if (advance < 0.95) continue;
        const double start = DotXY(point, face.into), u = DotXY(point, face.right);
        const double slide = DotXY(f, face.right);
        double hitDepth = 0;
        if (!face.Sample(u, point.z, hitDepth)) continue;
        double reach = (hitDepth - start) / advance;
        if (std::abs(reach) > 230.0) continue;
        for (int i = 0; i < 5 && std::abs(slide) > 1.e-8; ++i) {
            if (!face.Sample(u + slide * reach, point.z, hitDepth)) break;
            reach = (hitDepth - start) / advance;
        }
        if (!sampled || std::abs(reach) < std::abs(distance)) {
            distance = reach;
            sampled = true;
        }
    }
    return sampled;
}

struct Staple {
    Vec3 grip;
    double yaw = 0, width = 0, leftDepth = 0, rightDepth = 0;
};

struct Placement {
    Phase phase = Phase::Approach;
    int wall = -1, trail = -1;
    Vec3 grip, stance, forward;
    std::array<Vec3, 2> hands{};
    MoveDirection incoming;
    HoldKind kind = HoldKind::Rock;
    Staple staple;
    double gripLoad = 1.0, halfWidth = 0;
    bool restShelf = false, rockFloor = false;
};

struct Anchor {
    int row;
    Vec3 cable, mount;
};

struct Layout {
    std::vector<Placement> rows;
    std::vector<Anchor> anchors;
    int fork = 0, overhang = 0, traverse = 0, meadow = 0, second = 0, rightExit = 0;
    int upperSlope = 0, lastWall = 0, wetReach = 0;
};

inline Staple FitStaple(int wall, double u, double z, double width) {
    const FaceGrid& face = Faces()[wall];
    const auto sample = [&](double side) { return DotXY(SurfaceAt(wall, side, z), face.into); };
    const double angle = -std::atan(std::clamp((sample(u + 19) - sample(u - 19)) / 38.0, -0.69, 0.69));
    const double sine = std::sin(angle), cosine = std::cos(angle);
    const double bend = width * 0.5 + 7.0;
    double d = sample(u);
    for (int i = -7; i <= 7; ++i) {
        const double side = bend * i / 7.0;
        d = std::min(d, sample(u + side * cosine) + side * sine);
    }
    const double standOff = width < 29 ? 14.2 : 16.3;
    const Vec3 grip = SurfaceAt(wall, u, z, sample(u) - d + standOff);
    const auto shank = [&](double side) {
        const double startU = u + side * bend * cosine;
        const double startD = d - standOff - side * bend * sine;
        double low = 0, high = 110;
        for (int k = 0; k < 15; ++k) {
            const double length = (low + high) * 0.5;
            if (startD + length * cosine < sample(startU + length * sine)) low = length;
            else high = length;
        }
        return high + 8.6;
    };
    const Vec3 normal = Add(Scale(face.into, cosine), Scale(face.right, sine));
    return {grip, std::atan2(normal.y, normal.x) * 57.29577951308232, width, shank(-1), shank(1)};
}

inline Vec3 FootOf(const Placement& p) {
    return Difference(Difference(p.stance, Scale(p.forward, 70.0)), {0, 0, 150});
}

inline bool BraceContact(Phase phase, double z) {
    if (phase != Phase::K5 && phase != Phase::SecondClimb) return false;
    constexpr double ledges[] = {6581, 6817, 7000, 7310, 8090, 8290, 8450, 14755, 15992};
    for (const double level : ledges)
        if (std::abs(z - level) <= 30.0) return true;
    return false;
}

inline void AddGrip(Layout& layout, int wall, Phase phase, Vec3 guide, MoveDirection direction) {
    const FaceGrid& face = Faces()[wall];
    const double u = DotXY(guide, face.right), z = guide.z;
    const int pattern = (static_cast<int>(layout.rows.size()) + wall * 5) % 33;
    const bool rest = BraceContact(phase, z);
    const bool sparse = phase == Phase::K5 || phase == Phase::Traverse;
    const bool rock = rest || pattern == 0 || (pattern >= 7 && pattern <= 11)
        || (pattern >= 19 && pattern <= 22) || (sparse && pattern % 3 == 0);
    Placement p;
    p.phase = phase;
    p.wall = wall;
    p.forward = face.into;
    p.incoming = direction;
    p.kind = rock ? HoldKind::Rock : HoldKind::Safe;
    p.restShelf = rest;
    if (rock) {
        p.hands = {SurfaceAt(wall, u - 12.0, z + 4.0, 2.7),
                   SurfaceAt(wall, u + 11.0, z - 6.0, 2.5)};
        p.grip = Between(p.hands[0], p.hands[1], 0.5);
    } else {
        constexpr double lengths[] = {28, 31, 30, 32, 29};
        const double width = phase == Phase::Traverse ? 25.0 + pattern % 3 : lengths[pattern % 5];
        p.staple = FitStaple(wall, u, z, width);
        p.grip = p.staple.grip;
    }
    p.stance = Add(p.grip, Scale(face.into, rock ? -19.0 : 0.0));
    double d = DotXY(p.stance, face.into);
    for (double across : {-36., 0., 36.}) {
        for (double level : {-50., 24.}) {
            double contact = 0.0;
            if (face.Sample(u + across, z + level, contact))
                d = std::min(d, contact + (level < 0 ? 19.0 : 43.0));
        }
    }
    p.stance = Add(p.stance, Scale(face.into, d - DotXY(p.stance, face.into)));
    if (rest) p.stance = Add(p.stance, Scale(face.right, -11.0));
    if (!rest && (phase == Phase::K5 || phase == Phase::SecondClimb)) {
        const double slope = DotXY(Difference(Spine(Walls()[wall], z + 31), Spine(Walls()[wall], z - 31)),
            face.into) / 62.0;
        const double slopeLoad = phase == Phase::K5 ? 1.55 : 1.26;
        p.gripLoad += std::clamp((-slope - 0.05) * slopeLoad, 0.0, phase == Phase::K5 ? 0.82 : 0.41);
    }
    layout.rows.push_back(p);
}

inline void ClimbTo(Layout& layout, int wall, Phase phase, Vec3 from, Vec3 to,
        MoveDirection direction, double pitch = 73.0) {
    const int moves = std::max(1, static_cast<int>(std::round(Length(Difference(to, from)) / pitch)));
    for (int step = 1; step <= moves; ++step) {
        const double position = static_cast<double>(step);
        const double shift = step == moves ? 0 : std::sin(layout.rows.size() * 2.17) * 0.13;
        Vec3 p = Between(from, to, (position + shift) / moves);
        if (step < moves)
            p = Add(p, Scale(Faces()[wall].right, 13 * std::sin(layout.rows.size() * 0.58)));
        AddGrip(layout, wall, phase, p, direction);
    }
}

inline void ClimbLine(Layout& layout, int wall, Phase phase, MoveDirection direction,
        std::initializer_list<Vec3> knots, double pitch = 73.0) {
    if (knots.size() < 2) return;
    auto a = knots.begin();
    for (auto b = a + 1; b != knots.end(); ++a, ++b)
        ClimbTo(layout, wall, phase, *a, *b, direction, pitch);
}

inline void AddTrail(Layout& layout, Phase phase, int trail, bool rockFloor, double width,
        std::initializer_list<Vec3> knots) {
    if (knots.size() < 2) return;
    const auto add = [&](Vec3 foot, Vec3 facing) {
        Placement p;
        p.phase = phase;
        p.trail = trail;
        p.rockFloor = rockFloor;
        p.halfWidth = width;
        p.incoming = {1, 0};
        p.forward = facing;
        p.grip = p.stance = Add(Add(foot, Scale(facing, 70.0)), {0, 0, 150});
        for (int side = 0; side < 2; ++side)
            p.hands[side] = Add(Add(foot, Scale(RightOf(facing), side ? 25.0 : -25.0)), {0, 0, 98});
        layout.rows.push_back(p);
    };
    auto a = knots.begin();
    add(*a, HorizontalUnit(Difference(*(a + 1), *a)));
    for (auto b = a + 1; b != knots.end(); ++a, ++b) {
        const Vec3 delta = Difference(*b, *a);
        const Vec3 forward = HorizontalUnit(delta);
        const int count = std::max(1, static_cast<int>(std::ceil(Length(delta) / 94.0)));
        for (int step = 1; step <= count; ++step) {
            const Vec3 f = step == count && b + 1 != knots.end() ?
                HorizontalUnit(Add(forward, HorizontalUnit(Difference(*(b + 1), *b)))) : forward;
            add(Between(*a, *b, static_cast<double>(step) / count), f);
        }
    }
}

inline std::array<std::array<Vec3, 4>, 3> FootShelf(const Placement& p) {
    const FaceGrid& face = Faces()[p.wall];
    const Vec3 boot = Add(FootOf(p), Scale(face.right, -23.5));
    const double offsets[] = {-40, 0, 15.0}, lips[] = {16, 26, 18}, bevels[] = {8, 2, 7};
    std::array<std::array<Vec3, 4>, 3> bed;
    for (int i = 0; i < 3; ++i) {
        const Vec3 outer = Add(Add(boot, Scale(face.right, offsets[i])), Add(Scale(face.into, -lips[i]), {0, 0, -bevels[i]}));
        const double u = DotXY(outer, face.right);
        const Vec3 inner = SurfaceAt(p.wall, u, outer.z - 4, -22);
        const Vec3 skirt = Add(Between(outer, inner, 0.62), {0, 0, -46.0 - 8.0 * i});
        bed[i] = {outer, inner, skirt, SurfaceAt(p.wall, u, skirt.z, -20)};
    }
    return bed;
}

inline Anchor AnchorAt(const Placement& p, int row) {
    if (p.wall < 0) {
        const Vec3 floor = FootOf(p), right = RightOf(p.forward);
        return {row, Add(Add(floor, Scale(right, 39)), {0, 0, 108}),
            Add(Add(floor, Scale(right, p.rockFloor ? 61 : 55)), {0, 0, -27})};
    }
    const FaceGrid& face = Faces()[p.wall];
    const double u = DotXY(p.grip, face.right) + 39.0;
    const double z = p.grip.z - 4.0;
    return {row, SurfaceAt(p.wall, u, z, 36.0), SurfaceAt(p.wall, u, z, -8.0)};
}

inline void ClearCliffSpan(const Layout& layout, Anchor& a, Anchor& b) {
    const int wall = layout.rows[a.row].wall;
    if (wall < 0 || wall != layout.rows[b.row].wall) return;
    const FaceGrid& face = Faces()[wall];
    double retreat = 0;
    for (int sample = 0; sample <= 36; ++sample) {
        const Vec3 p = Between(a.cable, b.cable, static_cast<double>(sample) / 36.0);
        for (double side : {-10., 0., 10.})
            for (double up : {-10., 0., 10.}) {
                double d = 0;
                if (face.Sample(DotXY(p, face.right) + side, p.z + up, d))
                    retreat = std::max(retreat, DotXY(p, face.into) - d + 22.0);
            }
    }
    a.cable = Add(a.cable, Scale(face.into, -retreat));
    b.cable = Add(b.cable, Scale(face.into, -retreat));
}

inline bool IsWetReachSpan(const Layout& layout, int i) {
    return i >= layout.wetReach - 1 && i <= layout.wetReach + 1;
}

inline void FitAnchors(Layout& layout) {
    double run = 0;
    const int last = static_cast<int>(layout.rows.size()) - 1;
    for (int i = 0; i <= last; ++i) {
        const auto& p = layout.rows[i];
        if (i > 0) run += Length(Difference(FootOf(p), FootOf(layout.rows[i - 1])));
        const bool end = i == 0 || i == last;
        const bool transition = !end && (p.wall != layout.rows[i + 1].wall || p.trail != layout.rows[i + 1].trail);
        const bool belowWetLip = i == layout.wetReach - 2;
        const bool beforeOverhang = !end && p.gripLoad <= 1.10 && layout.rows[i + 1].gripLoad > 1.45;
        const bool recovery = p.restShelf && i > 0 && layout.rows[i - 1].gripLoad > 1.32;
        const double spacing = p.wall < 0 ? 1050.0 : p.phase == Phase::K5 ? 407.0 : 478.0;
        if (end || transition || belowWetLip || beforeOverhang || recovery
            || (run >= spacing && p.gripLoad < 1.4 && !IsWetReachSpan(layout, i))) {
            layout.anchors.push_back(AnchorAt(p, i));
            run = 0;
        } else if (p.phase == Phase::Meadow && Length(Difference(FootOf(p), MeadowCrest)) < 0.01) {
            // A short crest needs its own support to keep the wire above the grass.
            layout.anchors.push_back(AnchorAt(p, i));
        }
    }
    for (std::size_t i = 1; i < layout.anchors.size(); ++i)
        ClearCliffSpan(layout, layout.anchors[i - 1], layout.anchors[i]);

    // Keep the actual wire in reach where the route bends around a nose or a grass ledge.
    for (std::size_t i = 1; i < layout.anchors.size();) {
        const Anchor a = layout.anchors[i - 1], b = layout.anchors[i];
        const Vec3 delta = Difference(b.cable, a.cable);
        const double lengthSquared = DotXY(delta, delta) + delta.z * delta.z;
        double excess = 0;
        int add = -1;
        for (int row = a.row + 1; row < b.row; ++row) {
            const Placement& p = layout.rows[row];
            if (p.gripLoad > 1.40 || IsWetReachSpan(layout, row)) continue;
            const Vec3 harness = Add(Add(FootOf(p), Scale(p.forward, 40)), {0, 0, 100});
            const Vec3 offset = Difference(harness, a.cable);
            const double t = std::clamp((DotXY(delta, offset) + delta.z * offset.z) / lengthSquared, 0.0, 1.0);
            const double over = Length(Difference(harness, Between(a.cable, b.cable, t))) - (p.wall < 0 ? 92.0 : 101.0);
            if (over > excess) {
                excess = over;
                add = row;
            }
        }
        if (add < 0) {
            ++i;
            continue;
        }
        layout.anchors.insert(layout.anchors.begin() + i, AnchorAt(layout.rows[add], add));
        ClearCliffSpan(layout, layout.anchors[i - 1], layout.anchors[i]);
        ClearCliffSpan(layout, layout.anchors[i], layout.anchors[i + 1]);
    }
}

inline const Layout& RouteLayout() {
    static const Layout layout = [] {
        const MoveDirection up{1, 0}, left{0, -1}, right{0, 1};
        Layout r;
        r.rows.reserve(630);
        AddTrail(r, Phase::Approach, 0, true, 98, {{505, 352, -738}, {399, 268, -677}, {277, 190, -595}});

        constexpr Vec3 start{219, 167, -429}, beforeWet{-416, -345, 2267};
        constexpr Vec3 wet{-432, -348, 2330}, wetTarget{-449, -365, 2427};
        AddGrip(r, FirstWall, Phase::SharedClimb, start, up);
        ClimbLine(r, FirstWall, Phase::SharedClimb, up, {start, {127, 91, -107}, {-8, -11, 154},
            {-98, -105, 637}, {-183, -198, 1129}, {-291, -306, 1735}, beforeWet});
        AddGrip(r, FirstWall, Phase::SharedClimb, wet, up);
        r.wetReach = static_cast<int>(r.rows.size()) - 1;
        AddGrip(r, FirstWall, Phase::SharedClimb, wetTarget, up);
        constexpr Vec3 forkShelfStart{-657, -1008, 5650}, forkEnd{-947, -855, 5954};
        ClimbLine(r, FirstWall, Phase::SharedClimb, up, {wetTarget, {-511, -421, 3018}, {-570, -476, 3623},
            {-652, -624, 4262}, {-712, -691, 4890}, {-698, -873, 5410}, forkShelfStart});
        const int shelfFirst = static_cast<int>(r.rows.size());
        ClimbLine(r, FirstWall, Phase::Fork, left, {forkShelfStart, {-804, -947, 5798}, forkEnd}, 76.0);
        r.fork = static_cast<int>(r.rows.size()) - 1;
        // A stone contact in the shared shelf settles the position before the harder line.
        r.rows[shelfFirst + 2].restShelf = true;
        r.rows.back().restShelf = true;

        const int directFirst = static_cast<int>(r.rows.size());
        constexpr Vec3 traverseStart{-2160, -1775, 9290}, traverseEnd{-2660, -1520, 9470};
        ClimbLine(r, FirstWall, Phase::K5, up, {forkEnd, {-992, -954, 6280}, {-1140, -1026, 6645},
            {-1046, -965, 6890}, {-997, -940, 7000}, {-1142, -1048, 7360}, {-1380, -1195, 7815},
            {-1560, -1315, 8185}, {-1444, -1244, 8425}, {-1745, -1395, 8830}, {-2050, -1550, 9180}, traverseStart}, 68.0);
        r.overhang = directFirst;
        for (int i = directFirst; i < static_cast<int>(r.rows.size()); ++i)
            if (r.rows[i].gripLoad + 1.e-6 >= r.rows[r.overhang].gripLoad) r.overhang = i;
        const int traverseFirst = static_cast<int>(r.rows.size());
        ClimbLine(r, FirstWall, Phase::Traverse, left, {traverseStart, {-2395, -1635, 9365}, traverseEnd}, 79.0);
        r.traverse = (traverseFirst + static_cast<int>(r.rows.size()) - 1) / 2;
        ClimbLine(r, FirstWall, Phase::K5, up, {traverseEnd, {-2710, -1740, 9832}, {-2820, -1765, 10010},
            {-3033, -1828, 10253}, {-3198, -1875, 10467}}, 69.0);

        const Vec3 rim1 = FootOf(r.rows.back());
        const Vec3 awayLeft = Scale(Faces()[FirstWall].right, -1.0);
        const Vec3 f1 = Faces()[FirstWall].into;
        AddTrail(r, Phase::Meadow, 1, true, 109, {
            Add(Add(rim1, Scale(awayLeft, 25)), {0, 0, 13}),
            Add(Add(Add(rim1, Scale(awayLeft, 158)), Scale(f1, -25)), {0, 0, 76}),
            Add(Add(Add(rim1, Scale(awayLeft, 312)), Scale(f1, -20)), {0, 0, 170}),
            Add(Add(Add(rim1, Scale(awayLeft, 445)), Scale(f1, 46)), {0, 0, 204}),
            {-3705, -1248, 10312}, {-3990, -958, 10037}, {-4290, -710, 9789},
            {-4530, -542, 9567}, {-4695, -482, 9416}
        });
        r.meadow = static_cast<int>(r.rows.size()) + 8;
        // These trail heights follow the triangulated IGN surface between the authored walls.
        AddTrail(r, Phase::Meadow, 2, false, 86, {
            {-4750, -450, 9362}, {-4933, -340, 9406}, {-5117, -230, 9439}, {-5300, -120, 9447},
            {-5355, -107, 9497}, {-5550, -63, 9741}, {-5800, -7, 10057}, {-6050, 50, 10341},
            {-6267, 167, 10521}, {-6483, 283, 10657}, {-6700, 400, 10835}, {-6883, 613, 10964},
            {-7067, 827, 11098}, {-7250, 1040, 11242}, {-7380, 1260, 11313}, {-7510, 1480, 11385},
            {-7640, 1700, 11445}, MeadowCrest, {-7754, 1988, 11448}, {-7807, 2120, 11367},
            {-7890, 2330, 11271}, {-8018, 2598, 11260}, {-8061, 2749, 11210}, {-8145, 2865, 11327}
        });

        constexpr Vec3 secondToe{-8195, 2855, 11515}, rightStart{-12330, 1440, 17668};
        constexpr Vec3 rightEnd{-12692, 850, 18036};
        r.second = static_cast<int>(r.rows.size()) + 14;
        AddGrip(r, SecondWall, Phase::SecondClimb, secondToe, up);
        ClimbLine(r, SecondWall, Phase::SecondClimb, up, {secondToe, {-8235, 2840, 11625},
            {-8625, 2710, 12374}, {-9185, 2540, 13087}, {-9805, 2420, 13762}, {-10555, 2210, 14940},
            {-11145, 2010, 15820}, {-11065, 2085, 16002}, {-11500, 1885, 16630},
            {-11780, 1640, 17060}, rightStart});
        const int rightFirst = static_cast<int>(r.rows.size());
        ClimbLine(r, SecondWall, Phase::RightExit, right, {rightStart, {-12492, 1190, 17785}, rightEnd}, 78.0);
        r.rightExit = (rightFirst + static_cast<int>(r.rows.size()) - 1) / 2;
        ClimbLine(r, SecondWall, Phase::SecondClimb, up, {rightEnd, {-12835, 995, 18250}}, 70.0);

        const Vec3 rim2 = FootOf(r.rows.back());
        const Vec3 towardRight = Faces()[SecondWall].right, f2 = Faces()[SecondWall].into;
        AddTrail(r, Phase::UpperGrass, 3, true, 104, {
            Add(Add(rim2, Scale(towardRight, 23)), {0, 0, 8}),
            Add(Add(Add(rim2, Scale(towardRight, 112)), Scale(f2, -15)), {0, 0, 60}),
            Add(Add(Add(rim2, Scale(towardRight, 230)), Scale(f2, -12)), {0, 0, 123}),
            Add(Add(Add(rim2, Scale(towardRight, 316)), Scale(f2, 61)), {0, 0, 168}),
            {-12929, 700, 18244}, {-13112, 818, 18227}
        });
        r.upperSlope = static_cast<int>(r.rows.size()) + 22;
        AddTrail(r, Phase::UpperGrass, 4, false, 94, {
            {-13160, 840, 18192}, {-13317, 990, 18253}, {-13473, 1140, 18326}, {-13630, 1290, 18420},
            {-13805, 1455, 18541}, {-13980, 1620, 18636}, {-14155, 1785, 18740}, {-14330, 1950, 18860},
            {-14534, 2100, 18968}, {-14738, 2250, 19061}, {-14942, 2400, 19132}, {-15146, 2550, 19171},
            {-15350, 2700, 19208}, {-15576, 2896, 19264}, {-15802, 3092, 19300}, {-16028, 3288, 19280},
            {-16254, 3484, 19255}, {-16480, 3680, 19260}, {-16672, 3875, 19259}, {-16863, 4070, 19259},
            {-17055, 4265, 19259}, {-17247, 4460, 19263}, {-17438, 4655, 19260}, {-17630, 4850, 19222},
            {-17768, 5094, 19106}, {-17906, 5338, 19016}, {-18044, 5582, 18926}, {-18182, 5826, 18836},
            {-18320, 6070, 18747}, {-18540, 6292, 18703}, {-18760, 6515, 18666}, {-18980, 6738, 18680},
            {-19200, 6960, 18670}, {-19464, 7068, 18720}, {-19728, 7176, 18784}, {-19992, 7284, 18870},
            {-20256, 7392, 18946}, {-20520, 7500, 19037}, {-20676, 7572, 19091}, {-20768, 7615, 19136},
            {-21015, 7730, 19266}, {-21262, 7845, 19376}, {-21510, 7960, 19460}, {-21664, 8062, 19493},
            {-21758, 8125, 19539}, {-22005, 8290, 19685}, {-22252, 8455, 19818}, {-22364, 8529, 19878},
            {-22500, 8620, 19974}, {-22702, 8768, 20114}, {-22905, 8915, 20232}, {-23108, 9062, 20338},
            {-23310, 9210, 20467}, {-23455, 9290, 20568}, {-23600, 9370, 20668}
        });

        constexpr Vec3 lastToe{-23670, 9402, 20847};
        r.lastWall = static_cast<int>(r.rows.size()) + 6;
        AddGrip(r, LastWall, Phase::LastClimb, lastToe, up);
        ClimbLine(r, LastWall, Phase::LastClimb, up,
            {lastToe, {-23820, 9520, 21015}, {-24110, 9580, 21316}, {-24300, 9600, 21570}}, 74.0);
        const Vec3 rim3 = FootOf(r.rows.back());
        const Vec3 left3 = Scale(Faces()[LastWall].right, -1), f3 = Faces()[LastWall].into;
        AddTrail(r, Phase::FinishTrail, 5, true, 96, {
            Add(Add(rim3, Scale(left3, 28)), {0, 0, 9}),
            Add(Add(Add(rim3, Scale(left3, 107)), Scale(f3, -17)), {0, 0, 60}),
            Add(Add(Add(rim3, Scale(left3, 214)), Scale(f3, -4)), {0, 0, 126}),
            Add(Add(Add(rim3, Scale(left3, 301)), Scale(f3, 65)), {0, 0, 188}),
            {-24511, 9898, 21532}, {-24727, 10008, 21339}
        });
        AddTrail(r, Phase::FinishTrail, 6, false, 86, {
            {-24790, 10050, 21269}, {-24978, 10205, 21293}, {-25165, 10360, 21307}, {-25352, 10515, 21320},
            {-25540, 10670, 21342}, {-25768, 10868, 21349}, {-25995, 11065, 21359}, {-26223, 11262, 21342},
            {-26450, 11460, 21304}, {-26660, 11622, 21298}, {-26870, 11784, 21293}, {-27080, 11946, 21281},
            {-27290, 12108, 21276}, {-27500, 12270, 21274}, {-27705, 12409, 21264}, {-27911, 12549, 21259},
            {-28116, 12688, 21261}
        });
        FitAnchors(r);
        return r;
    }();
    return layout;
}

inline const Placement& Row(int row) { return RouteLayout().rows[row]; }
inline Phase PhaseAt(int row) { return Row(row).phase; }
inline bool IsWalking(int row) { return Row(row).wall < 0; }
inline bool HasRockFloor(int row) { return Row(row).rockFloor; }
inline double FloorHalfWidth(int row) { return Row(row).halfWidth; }
inline Vec3 Forward(int row) { return Row(row).forward; }
inline Vec3 FootPoint(int row) { return FootOf(Row(row)); }
inline Vec3 WalkingFloor(int row) { return FootPoint(row); }
inline Vec3 GripCenter(int row) { return Row(row).grip; }
inline Vec3 StandingPosition(const Hold& hold) { return Row(hold.row).stance; }
inline int ForkRow() { return RouteLayout().fork; }
inline int OverhangRow() { return RouteLayout().overhang; }
inline int TraverseRow() { return RouteLayout().traverse; }
inline int MeadowRow() { return RouteLayout().meadow; }
inline int SecondWallRow() { return RouteLayout().second; }
inline int RightExitRow() { return RouteLayout().rightExit; }
inline int UpperSlopeRow() { return RouteLayout().upperSlope; }
inline int FinalWallRow() { return RouteLayout().lastWall; }
inline int WetReachTestRow() { return RouteLayout().wetReach; }
inline int FinishRow() { return static_cast<int>(RouteLayout().rows.size()) - 1; }

// Only the documented left departure is shown here. The playable route takes the direct K5 wall.
inline const std::array<Anchor, 3>& AlternateAnchors() {
    static const auto alternate = [] {
        const Layout& layout = RouteLayout();
        const int fork = ForkRow();
        const Vec3 grip = GripCenter(fork);
        const double u = DotXY(grip, Faces()[FirstWall].right);
        std::array<Anchor, 3> anchors;
        constexpr double distances[] = {25, 93, 130};
        constexpr double rise[] = {-17, 21, 158};
        for (std::size_t i = 0; i < anchors.size(); ++i) {
            const double across = u - distances[i], z = grip.z + rise[i];
            anchors[i] = {fork, SurfaceAt(FirstWall, across, z, 32.0), SurfaceAt(FirstWall, across, z, -8.0)};
        }
        for (std::size_t i = 1; i < anchors.size(); ++i) ClearCliffSpan(layout, anchors[i - 1], anchors[i]);
        return anchors;
    }();
    return alternate;
}

inline const std::array<Staple, 2>& AlternateStaples() {
    static const auto alternate = [] {
        const Vec3 grip = GripCenter(ForkRow());
        const double u = DotXY(grip, Faces()[FirstWall].right);
        return std::array<Staple, 2>{
            FitStaple(FirstWall, u - 78, grip.z - 24, 29),
            FitStaple(FirstWall, u - 113, grip.z + 110, 31)
        };
    }();
    return alternate;
}

inline MoveDirection Direction(int fromRow, int toRow) {
    if (toRow == fromRow + 1) return Row(toRow).incoming;
    if (toRow == fromRow - 1) {
        const MoveDirection p = Row(fromRow).incoming;
        return {-p.vertical, -p.lateral};
    }
    return {};
}

inline CourseProfile MakeProfile() {
    const Layout& layout = RouteLayout();
    CourseProfile course;
    course.holds.reserve(layout.rows.size());
    course.walking.reserve(layout.rows.size());
    course.forwardDirections.reserve(layout.rows.size() - 1);
    for (int i = 0; i <= FinishRow(); ++i) {
        const Placement& p = Row(i);
        course.holds.push_back({i, p.grip, p.kind, p.gripLoad, false});
        course.walking.push_back(IsWalking(i));
        if (i > 0) course.forwardDirections.push_back(p.incoming);
    }
    for (const auto& anchor : layout.anchors) {
        course.anchors.push_back(anchor.row);
        course.anchorHeights.push_back(anchor.cable.z);
    }
    course.windPoint = TraverseRow();
    course.rockfallPoint = WetReachTestRow() + 9;
    course.insectPoint = MeadowRow();
    course.tremorPoint = SecondWallRow();
    course.startMessage = "SOCUEVA / Follow the shared wall to the K5 fork.";
    course.finishMessage = "SECTION COMPLETE / The Buzulucueva path opens above the Ason valley.";
    return course;
}

} // namespace vf::socueva
