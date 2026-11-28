#pragma once

#include "ClimbSimulation.h"
#include "FerrataValdeonBridgeLayout.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <vector>

namespace vf::valdeon {

// Local centimetres, aligned to the IGN terrain. +X east, +Y south, +Z up.
inline constexpr double RockGridStep = 19.0;
inline constexpr std::array<double, 2> OverhangFootShelves{{21914.0, 21974.0}};

inline bool IsRestShelf(double gripZ) {
    return gripZ >= OverhangFootShelves.front() + 121.0 && gripZ <= OverhangFootShelves.back() + 188.0;
}

inline Vec3 Add(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 Subtract(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 Scale(Vec3 p, double s) { return {p.x * s, p.y * s, p.z * s}; }
inline Vec3 Between(Vec3 a, Vec3 b, double t) { return Add(a, Scale(Subtract(b, a), t)); }
inline double DotXY(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y; }
inline double PathLength(Vec3 p) { return std::hypot(p.x, p.y, p.z); }
inline Vec3 SideOf(Vec3 p) { return {-p.y, p.x, 0}; }
inline Vec3 UnitXY(Vec3 p) {
    const double n = std::hypot(p.x, p.y);
    return n > 0.001 ? Vec3{p.x / n, p.y / n, 0} : Vec3{1, 0, 0};
}

inline double Smooth(double t) {
    t = std::clamp(t, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

inline double LimestoneNoise(double x, double y) {
    const auto lattice = [](int i, int j) {
        std::uint32_t h = static_cast<std::uint32_t>(i) * 374761393u
            + static_cast<std::uint32_t>(j) * 668265263u + 972886903u;
        h = (h ^ (h >> 13)) * 1274126177u;
        return static_cast<double>((h ^ (h >> 16)) & 65535u) / 32767.5 - 1.0;
    };
    const int i = static_cast<int>(std::floor(x)), j = static_cast<int>(std::floor(y));
    const double u = Smooth(x - i), v = Smooth(y - j);
    const double near = lattice(i, j) * (1.0 - u) + lattice(i + 1, j) * u;
    const double far = lattice(i, j + 1) * (1.0 - u) + lattice(i + 1, j + 1) * u;
    return near * (1.0 - v) + far * v;
}

inline double BeddingPhase(double side, double z) {
    return (z - 0.26 * side + 45.0 * std::sin(side / 530.0)
        + 21.0 * LimestoneNoise(side / 340.0, z / 315.0)) / 34.0;
}

enum WallIndex { LowerWall, BridgeWall, LongWall, OverhangWall, DescentWall, NeedleWall };

struct Wall {
    Vec3 intoRock;
    double halfWidth;
    std::vector<Vec3> spine;
};

inline const std::array<Wall, 6>& Walls() {
    static const std::array<Wall, 6> walls{{
        {UnitXY({0.92, 0.39, 0}), 900, {
            {3690, 1370, 942}, {4070, 1290, 1560}, {4620, 1260, 2320}, {5050, 1945, 3270},
            {5060, 2290, 3410}, {5420, 2540, 3800}, {5800, 2505, 4340}, {6260, 2720, 4990},
            {6720, 2820, 5620}, {7140, 2910, 6260}, {7350, 2920, 6850}, {7450, 3280, 7050}
        }},
        {UnitXY({0.22, 0.97, 0}), 570, {
            {8310, 6730, 7450}, {8340, 6980, 7940}, {8390, 7250, 8380},
            {8450, 7560, 8810}, {8500, 7880, 9170}
        }},
        {UnitXY({0.95, 0.30, 0}), 1240, {
            {9060, 10590, 9390}, {9250, 10775, 9940}, {9760, 10970, 11080},
            {10460, 11185, 12320}, {10930, 11395, 13460}, {11710, 11555, 14530},
            {12465, 11810, 15410}, {13310, 12225, 16240}, {13650, 12410, 16640}
        }},
        {UnitXY({0.89, 0.45, 0}), 820, {
            {22620, 18630, 20875}, {22820, 18710, 21265}, {23055, 18810, 21670},
            {23035, 18800, 21740}, {22860, 18710, 22130}, {22795, 18680, 22390},
            {22865, 18760, 22780}, {23620, 19045, 23590}, {24525, 19380, 24485},
            {24980, 19650, 25010}, {25178, 19950, 25345}
        }},
        {UnitXY({-0.81, -0.59, 0}), 480, {
            {26430, 20980, 24772}, {26250, 20795, 25010}, {25920, 20365, 25400}
        }},
        {UnitXY({0.34, 0.94, 0}), 920, {
            {29720, 21665, 24315}, {29855, 22215, 25095}, {30110, 22985, 26130},
            {29880, 23700, 26630}, {30135, 24400, 27415}, {30670, 25055, 28175}
        }}
    }};
    return walls;
}

inline Vec3 SpinePoint(const Wall& wall, double z) {
    const auto& spine = wall.spine;
    const auto after = std::upper_bound(spine.begin(), spine.end(), z,
        [](double height, const Vec3& p) { return height < p.z; });
    const auto i = std::clamp<std::ptrdiff_t>(after - spine.begin() - 1, 0, spine.size() - 2);
    const Vec3 a = spine[i], b = spine[i + 1];
    return Between(a, b, (z - a.z) / (b.z - a.z));
}

struct FaceGrid {
    Vec3 intoRock, right;
    double base, dz, du;
    int rows, cols;
    std::vector<double> centers;
    std::vector<double> depth;

    double U(int y, int x) const { return centers[y] + (x - (cols - 1) * 0.5) * du; }
    double Z(int y) const { return base + y * dz; }

    Vec3 Position(int y, int x) const {
        Vec3 p = Add(Scale(intoRock, depth[y * cols + x]), Scale(right, U(y, x)));
        p.z = Z(y);
        return p;
    }

    bool Sample(double u, double z, double& out) const {
        if (z < base || z > Z(rows - 1)) return false;
        const double row = (z - base) / dz;
        const int r = std::min(static_cast<int>(row), rows - 2);
        const double fy = row - r;
        const double center = centers[r] + (centers[r + 1] - centers[r]) * fy;
        const double col = (u - center) / du + (cols - 1) * 0.5;
        if (col < 0.0 || col > cols - 1) return false;
        const int c = std::min(static_cast<int>(col), cols - 2);
        const double fx = col - c;
        const int i = r * cols + c;
        // Native geometry shares this diagonal and the same vertices.
        out = depth[i] * (1.0 - std::max(fx, fy))
            + depth[i + (fx >= fy ? 1 : cols)] * std::abs(fx - fy)
            + depth[i + cols + 1] * std::min(fx, fy);
        return true;
    }
};

inline const std::array<FaceGrid, 6>& Faces() {
    static const auto faces = [] {
        std::array<FaceGrid, 6> result;
        for (std::size_t index = 0; index < result.size(); ++index) {
            const Wall& wall = Walls()[index];
            FaceGrid& grid = result[index];
            grid.intoRock = wall.intoRock;
            grid.right = SideOf(grid.intoRock);
            const double footMargin = index == BridgeWall ? 200.0 : 315.0;
            const double topMargin = index == NeedleWall ? 47.0 : 85.0;
            grid.base = wall.spine.front().z - footMargin;
            const double height = wall.spine.back().z + topMargin - grid.base;
            grid.rows = 1 + static_cast<int>(std::ceil(height / RockGridStep));
            grid.cols = 1 + 2 * static_cast<int>(std::ceil(wall.halfWidth / RockGridStep));
            grid.dz = height / (grid.rows - 1);
            grid.du = 2.0 * wall.halfWidth / (grid.cols - 1);
            grid.centers.resize(grid.rows);
            grid.depth.resize(grid.rows * grid.cols);
            for (int row = 0; row < grid.rows; ++row) {
                const double z = grid.Z(row);
                const Vec3 spine = SpinePoint(wall, z);
                grid.centers[row] = DotXY(spine, grid.right);
                const double centerDepth = DotXY(spine, grid.intoRock);
                for (int col = 0; col < grid.cols; ++col) {
                    const double u = grid.U(row, col), across = u - grid.centers[row];
                    const double beds = BeddingPhase(u, z);
                    const double shoulder = 0.30 * wall.halfWidth * std::pow(std::abs(across) / wall.halfWidth, 2.35);
                    const double bigBlocks = 23.0 * LimestoneNoise((u + 0.30 * z) / 225, z / 282)
                        + 13.0 * LimestoneNoise(u / 81, (z - u * 0.24) / 112);
                    const double strata = 8.8 * std::sin(beds) + 4.0 * std::sin(beds * 2.88)
                        + 2.25 * LimestoneNoise(u / 24, z / 29);
                    const double edge = Smooth((z - wall.spine.back().z) / topMargin);
                    grid.depth[row * grid.cols + col] = centerDepth + shoulder + bigBlocks + strata + edge * 55.0;
                }
            }
        }
        return result;
    }();
    return faces;
}

inline Vec3 SurfaceAt(int wall, double u, double z, double clearance = 0.0) {
    const FaceGrid& grid = Faces()[wall];
    double depth = DotXY(SpinePoint(Walls()[wall], z), grid.intoRock);
    grid.Sample(u, z, depth);
    Vec3 result = Add(Scale(grid.right, u), Scale(grid.intoRock, depth - clearance));
    result.z = z;
    return result;
}

inline bool SampleFace(Vec3 p, Vec3 forward, double& distance) {
    const Vec3 walk = UnitXY(forward);
    bool hit = false;
    for (const FaceGrid& face : Faces()) {
        const double alignment = DotXY(walk, face.intoRock);
        if (alignment < 0.97) continue;
        const double u = DotXY(p, face.right);
        double depth = 0.0;
        if (!face.Sample(u, p.z, depth)) continue;
        const double start = DotXY(p, face.intoRock);
        double t = (depth - start) / alignment;
        if (std::abs(t) > 250) continue;
        const double lateral = DotXY(walk, face.right);
        for (int attempt = 0; attempt < 5 && std::abs(lateral) > 0.000001; ++attempt) {
            if (!face.Sample(u + t * lateral, p.z, depth)) break;
            t = (depth - start) / alignment;
        }
        if (!hit || std::abs(t) < std::abs(distance)) {
            distance = t;
            hit = true;
        }
    }
    return hit;
}

struct Staple {
    Vec3 grip;
    double yaw = 0.0, width = 0.0, leftDepth = 0.0, rightDepth = 0.0;
};

struct Placement {
    Vec3 center, stance, forward;
    std::array<Vec3, 2> contacts{};
    MoveDirection incoming;
    HoldKind kind = HoldKind::Rock;
    Staple staple;
    double gripLoad = 1.0, floorWidth = 0.0, t = 0.0;
    int wall = -1, bridge = -1, ledge = -1;
};

struct Anchor {
    int row;
    Vec3 cable, mount;
};

struct Layout {
    std::vector<Placement> rows;
    std::vector<Anchor> anchors;
    std::array<int, 2> bridgeFirst{}, bridgeLast{};
    int wallRow = 0, crestRow = 0, overhangRow = 0, ridgeRow = 0;
};

inline Staple FitStaple(int wall, double u, double z, double width) {
    const FaceGrid& grid = Faces()[wall];
    const auto depthAt = [&](double side) { return DotXY(SurfaceAt(wall, side, z), grid.intoRock); };
    const double slope = (depthAt(u + 21) - depthAt(u - 21)) / 42.0;
    const double yaw = -std::atan(std::clamp(slope, -0.65, 0.65));
    const double cosine = std::cos(yaw), sine = std::sin(yaw);
    const double bend = width * 0.5 + 7.0;
    double depth = depthAt(u);
    for (int i = -5; i <= 5; ++i) {
        const double offset = i * bend / 5.0;
        depth = std::min(depth, depthAt(u + offset * cosine) + offset * sine);
    }
    const Vec3 grip = SurfaceAt(wall, u, z, depthAt(u) - depth + 15.5);
    const auto fitLeg = [&](double side) {
        const double startU = u + side * bend * cosine, startD = depth - 15.5 - side * bend * sine;
        double lo = 0.0, hi = 100.0;
        for (int pass = 0; pass < 15; ++pass) {
            const double d = (lo + hi) * 0.5;
            if (startD + d * cosine < depthAt(startU + d * sine)) lo = d;
            else hi = d;
        }
        return hi + 8.0;
    };
    const Vec3 inside = Add(Scale(grid.intoRock, cosine), Scale(grid.right, sine));
    return {grip, std::atan2(inside.y, inside.x) * 57.29577951308232, width, fitLeg(-1), fitLeg(1)};
}

inline void AppendWallPoint(Layout& layout, int wall, Vec3 guide, MoveDirection direction, int count) {
    const FaceGrid& face = Faces()[wall];
    const double z = guide.z;
    const double u = DotXY(guide, face.right);
    const int cluster = (count + wall * 7) % 34;
    const bool rock = cluster == 0 || (cluster >= 7 && cluster <= 9) || cluster == 16
        || (cluster >= 24 && cluster <= 26) || (direction.vertical == 0 && cluster % 2 == 0);
    Placement row;
    row.wall = wall;
    row.forward = face.intoRock;
    row.incoming = direction;
    row.kind = rock ? HoldKind::Rock : HoldKind::Safe;
    if (rock) {
        row.contacts = {SurfaceAt(wall, u - 10.5, z + 2.8, 2.8),
                        SurfaceAt(wall, u + 11.5, z - 3.4, 2.8)};
        row.center = Between(row.contacts[0], row.contacts[1], 0.5);
    } else {
        const double widths[] = {29.0, 31.0, 30.0, 33.0, 32.0};
        row.staple = FitStaple(wall, u, z, widths[(count + wall) % 5]);
        row.center = row.staple.grip;
    }

    row.stance = Add(row.center, Scale(face.intoRock, rock ? -17.0 : 0.0));
    double stanceDepth = DotXY(row.stance, face.intoRock);
    for (const double side : {-36.0, 0.0, 36.0}) {
        for (const double high : {-50.0, 25.0}) {
            double surface = 0.0;
            if (face.Sample(u + side, z + high, surface))
                stanceDepth = std::min(stanceDepth, surface + (high < 0 ? 19.5 : 42.0));
        }
    }
    row.stance = Add(row.stance, Scale(face.intoRock, stanceDepth - DotXY(row.stance, face.intoRock)));
    if (wall == OverhangWall) {
        // The climber carries their weight on the outward slab until the rock turns back upright.
        const double slope = (DotXY(SpinePoint(Walls()[wall], z + 45), face.intoRock)
            - DotXY(SpinePoint(Walls()[wall], z - 45), face.intoRock)) / 90.0;
        if (IsRestShelf(z))
            row.stance = Add(row.stance, Scale(face.right, -13.0));
        else
            row.gripLoad += std::clamp(-slope * 1.65, 0.0, 0.81);
    }
    layout.rows.push_back(row);
}

struct WallLeg {
    Vec3 to;
    MoveDirection direction;
};

inline void AppendWall(Layout& layout, int wall, Vec3 start, MoveDirection entry, std::initializer_list<WallLeg> path) {
    int count = 0;
    AppendWallPoint(layout, wall, start, entry, count++);
    for (const WallLeg& leg : path) {
        const Vec3 delta = Subtract(leg.to, start);
        const double target = leg.direction.vertical == 0 ? 72.0 : wall == OverhangWall ? 63.0 : 73.0;
        const int steps = std::max(1, static_cast<int>(std::round(PathLength(delta) / target)));
        for (int step = 1; step <= steps; ++step) {
            const double variation = step < steps ? 0.15 * std::sin((count + wall * 6) * 2.29) : 0.0;
            const double t = (step + variation) / steps;
            Vec3 guide = Between(start, leg.to, t);
            if (step < steps)
                guide = Add(guide, Scale(Faces()[wall].right, std::sin(count * 0.54) * 15.0));
            AppendWallPoint(layout, wall, guide, leg.direction, count++);
        }
        start = leg.to;
    }
}

inline void AppendLedgePoint(Layout& layout, Vec3 floor, Vec3 direction, int ledge, double halfWidth) {
    Placement row;
    row.forward = direction;
    row.ledge = ledge;
    row.floorWidth = halfWidth;
    row.incoming = {1, 0};
    row.center = row.stance = Add(Add(floor, Scale(direction, 70.0)), {0, 0, 150});
    const Vec3 side = SideOf(direction);
    for (int i = 0; i < 2; ++i)
        row.contacts[i] = Add(Add(floor, Scale(side, i == 0 ? -24.0 : 24.0)), {0, 0, 99.0});
    layout.rows.push_back(row);
}

inline void AppendLedge(Layout& layout, int ledge, double halfWidth, std::initializer_list<Vec3> knots) {
    auto p = knots.begin();
    AppendLedgePoint(layout, *p, UnitXY(Subtract(*(p + 1), *p)), ledge, halfWidth);
    for (auto q = p + 1; q != knots.end(); ++p, ++q) {
        const Vec3 delta = Subtract(*q, *p);
        const Vec3 direction = UnitXY(delta);
        const int count = std::max(1, static_cast<int>(std::ceil(PathLength(delta) / 89.0)));
        for (int i = 1; i <= count; ++i) {
            const Vec3 facing = i == count && q + 1 != knots.end() ? UnitXY(Subtract(*(q + 1), *p)) : direction;
            AppendLedgePoint(layout, Between(*p, *q, static_cast<double>(i) / count), facing, ledge, halfWidth);
        }
    }
}

inline void AppendBridge(Layout& layout, int bridge) {
    layout.bridgeFirst[bridge] = static_cast<int>(layout.rows.size());
    const auto addTread = [&](double t) {
        Placement row;
        row.bridge = bridge;
        row.t = t;
        row.forward = BridgeForward(bridge);
        row.floorWidth = Bridge(bridge).half_width;
        row.incoming = {1, 0};
        const Vec3 floor = BridgeDeck(bridge, t);
        row.center = row.stance = Add(Add(floor, Scale(row.forward, 70.0)), {0, 0, 150});
        row.contacts = {BridgeRail(bridge, t, -1), BridgeRail(bridge, t, 1)};
        layout.rows.push_back(row);
    };
    addTread(0.0);
    const int stride = bridge == 0 ? 3 : 2;
    for (int tread = 1; tread < Bridge(bridge).tread_count; tread += stride)
        addTread(BridgeTreadT(bridge, tread));
    addTread(1.0);
    layout.bridgeLast[bridge] = static_cast<int>(layout.rows.size()) - 1;
}

inline Vec3 FloorOf(const Placement& row) {
    return Subtract(Subtract(row.stance, Scale(row.forward, 70.0)), {0, 0, 150});
}

inline std::array<std::array<Vec3, 4>, 3> RestShelf(const Placement& row) {
    const FaceGrid& face = Faces()[OverhangWall];
    const Vec3 foot = Add(FloorOf(row), Scale(face.right, -24.0));
    const double sides[] = {-40.0, 0.0, 12.0};
    const double drops[] = {8.0, 2.0, 6.0};
    const double lips[] = {19.0, 27.0, 22.0};
    std::array<std::array<Vec3, 4>, 3> shelf;
    for (std::size_t i = 0; i < shelf.size(); ++i) {
        const Vec3 top = Add(Add(foot, Scale(face.right, sides[i])), Add(Scale(face.intoRock, -lips[i]), {0, 0, -drops[i]}));
        const double u = DotXY(top, face.right);
        const Vec3 backing = SurfaceAt(OverhangWall, u, top.z - 4.0, -23.0);
        const Vec3 skirt = Add(Between(top, backing, 0.64), {0, 0, -41.0 - 8.0 * static_cast<double>(i)});
        shelf[i] = {top, backing, skirt, SurfaceAt(OverhangWall, u, skirt.z, -21.0)};
    }
    return shelf;
}

inline Anchor MakeAnchor(const Placement& row, int index) {
    if (row.bridge >= 0) {
        const Vec3 wire = BridgeSafety(row.bridge, row.t);
        return {index, wire, wire};
    }
    if (row.wall < 0) {
        const Vec3 floor = FloorOf(row), side = SideOf(row.forward);
        return {index, Add(Add(floor, Scale(side, 44.0)), {0, 0, 113.0}),
            Add(Add(floor, Scale(side, 62.0)), {0, 0, 4.0})};
    }
    const FaceGrid& face = Faces()[row.wall];
    const double u = DotXY(row.center, face.right) + 39.0;
    const double z = row.center.z - 3.0;
    return {index, SurfaceAt(row.wall, u, z, 36.0), SurfaceAt(row.wall, u, z, -7.5)};
}

inline void ClearWallSpan(const Layout& layout, Anchor& a, Anchor& b) {
    const int wall = layout.rows[a.row].wall;
    if (wall < 0 || wall != layout.rows[b.row].wall) return;
    const FaceGrid& face = Faces()[wall];
    double retreat = 0.0;
    for (int sample = 0; sample <= 32; ++sample) {
        const Vec3 p = Between(a.cable, b.cable, sample / 32.0);
        for (const double side : {-10.0, 0.0, 10.0})
            for (const double up : {-12.0, 0.0, 12.0}) {
                double depth = 0.0;
                if (face.Sample(DotXY(p, face.right) + side, p.z + up, depth))
                    retreat = std::max(retreat, DotXY(p, face.intoRock) - depth + 23.0);
            }
    }
    a.cable = Add(a.cable, Scale(face.intoRock, -retreat));
    b.cable = Add(b.cable, Scale(face.intoRock, -retreat));
}

inline void FitAnchorsAtCorners(Layout& layout) {
    // A straight cable between existing fittings can cut a corner out of the climber's reach.
    for (std::size_t i = 1; i < layout.anchors.size();) {
        const Anchor a = layout.anchors[i - 1], b = layout.anchors[i];
        if (b.row <= a.row + 1) {
            ++i;
            continue;
        }
        const Vec3 chord = Subtract(b.cable, a.cable);
        const double lengthSquared = DotXY(chord, chord) + chord.z * chord.z;
        int fitAt = -1;
        double excess = 0.0;
        for (int p = a.row + 1; p < b.row; ++p) {
            const Placement& point = layout.rows[p];
            if (point.bridge >= 0 || point.gripLoad > 1.38) continue;
            const Vec3 harness = Add(Add(FloorOf(point), Scale(point.forward, 40.0)), {0, 0, 100});
            const Vec3 delta = Subtract(harness, a.cable);
            const double t = std::clamp((DotXY(delta, chord) + delta.z * chord.z) / lengthSquared, 0.0, 1.0);
            const double reach = point.ledge >= 0 ? 90.0 : 104.0;
            const double gap = PathLength(Subtract(harness, Between(a.cable, b.cable, t))) - reach;
            if (gap > excess) {
                fitAt = p;
                excess = gap;
            }
        }
        if (fitAt < 0) {
            ++i;
            continue;
        }
        layout.anchors.insert(layout.anchors.begin() + i, MakeAnchor(layout.rows[fitAt], fitAt));
        ClearWallSpan(layout, layout.anchors[i - 1], layout.anchors[i]);
        ClearWallSpan(layout, layout.anchors[i], layout.anchors[i + 1]);
    }
}

inline void BuildAnchors(Layout& layout) {
    double run = 0.0;
    for (int i = 0; i < static_cast<int>(layout.rows.size()); ++i) {
        const Placement& next = layout.rows[i];
        if (i > 0) run += PathLength(Subtract(next.stance, layout.rows[i - 1].stance));
        const bool portal = next.bridge >= 0 && (next.t == 0.0 || next.t == 1.0);
        if (next.bridge >= 0 && !portal) continue;
        const bool end = i == 0 || i == static_cast<int>(layout.rows.size()) - 1;
        const bool sectionChange = !end && (next.wall != layout.rows[i + 1].wall || next.ledge != layout.rows[i + 1].ledge);
        const double interval = next.wall == OverhangWall ? 355.0 : next.wall >= 0 ? 448.0 : 945.0;
        const bool beforeOverhang = next.wall == OverhangWall && next.gripLoad <= 1.1
            && !end && layout.rows[i + 1].gripLoad > 1.38;
        const bool atRestPlate = next.wall == OverhangWall && next.gripLoad <= 1.1
            && i > 0 && layout.rows[i - 1].gripLoad > 1.38;
        const bool spacingAnchor = run >= interval && next.gripLoad <= 1.38;
        if (end || portal || sectionChange || beforeOverhang || atRestPlate || spacingAnchor) {
            layout.anchors.push_back(MakeAnchor(next, i));
            run = 0.0;
        }
    }
    for (std::size_t i = 1; i < layout.anchors.size(); ++i)
        ClearWallSpan(layout, layout.anchors[i - 1], layout.anchors[i]);
    FitAnchorsAtCorners(layout);
}

inline const Layout& RouteLayout() {
    static const Layout layout = [] {
        const MoveDirection up{1, 0}, down{-1, 0}, right{0, 1}, left{0, -1};
        Layout result;
        AppendLedge(result, 0, 104, {{-272, -125, 224}, {-133, -61, 154}, {-14, -6.4, 100}});
        AppendBridge(result, 0);
        AppendLedge(result, 1, 112, {{3235, 1455, 461}, {3470, 1415, 626}, {3620, 1385, 749}});

        result.wallRow = static_cast<int>(result.rows.size()) + 13;
        AppendWall(result, LowerWall, {3690, 1370, 942}, up, {
            {{4070, 1290, 1560}, up}, {{4620, 1260, 2320}, up}, {{5050, 1945, 3270}, up},
            {{5060, 2290, 3410}, right}, {{5420, 2540, 3800}, up}, {{5800, 2505, 4340}, up},
            {{6260, 2720, 4990}, up}, {{6720, 2820, 5620}, up}, {{7140, 2910, 6260}, up},
            {{7350, 2920, 6850}, up}, {{7450, 3280, 7050}, right},
            {{7475, 3500, 6850}, down}, {{7510, 3590, 6790}, down}, {{7590, 3680, 6800}, right}
        });
        AppendLedge(result, 7, 92, {{7138, 3489, 6650}, {7320, 3570, 6695}, {7588, 3692, 6650}});
        AppendBridge(result, 1);
        AppendWall(result, BridgeWall, {8310, 6730, 7450}, up, {
            {{8340, 6980, 7940}, up}, {{8390, 7250, 8380}, up}, {{8450, 7560, 8810}, up},
            {{8500, 7880, 9170}, up}
        });
        AppendLedge(result, 2, 101, {{8483, 7780, 9019}, {8507, 7935, 9045}, {8610, 8400, 9100}, {8450, 8960, 8930},
            {8370, 9260, 8820}, {8620, 10040, 8840}, {8970, 10510, 9180}});
        AppendWall(result, LongWall, {9060, 10590, 9390}, up, {
            {{9250, 10775, 9940}, up}, {{9760, 10970, 11080}, up}, {{10460, 11185, 12320}, up},
            {{10930, 11395, 13460}, up}, {{11710, 11555, 14530}, up}, {{12465, 11810, 15410}, up},
            {{13310, 12225, 16240}, up}, {{13650, 12410, 16640}, up}
        });

        result.crestRow = static_cast<int>(result.rows.size()) + 10;
        AppendLedge(result, 3, 124, {{13572, 12380, 16490}, {13818, 12518, 16312}, {14162, 12795, 16275},
            {14530, 13300, 16550}, {15525, 13565, 16855},
            {16000, 13900, 17055}, {17020, 14470, 17815}, {18005, 15100, 18140},
            {18650, 15480, 18415}, {19770, 16530, 19425}, {20550, 17255, 19820},
            {21490, 17910, 20122}, {22010, 18310, 20542}, {22520, 18515, 20735}});
        const int firstOverhang = static_cast<int>(result.rows.size());
        AppendWall(result, OverhangWall, {22620, 18630, 20875}, up, {
            {{22820, 18710, 21265}, up}, {{23055, 18810, 21670}, up}, {{23035, 18800, 21740}, up},
            {{22860, 18710, 22130}, up}, {{22795, 18680, 22390}, up}, {{22865, 18760, 22780}, up},
            {{23620, 19045, 23590}, up}, {{24525, 19380, 24485}, up}, {{24980, 19650, 25010}, up},
            {{25178, 19950, 25345}, right}
        });
        result.overhangRow = firstOverhang;
        for (int row = firstOverhang; row < static_cast<int>(result.rows.size()); ++row)
            if (std::abs(result.rows[row].center.z - 21980.0) < std::abs(result.rows[result.overhangRow].center.z - 21980.0))
                result.overhangRow = row;

        AppendLedge(result, 4, 118, {{25131, 19955, 25195}, {25370, 20080, 25283}, {25595, 20270, 25294},
            {25800, 20380, 25262}, {25972, 20420, 25250}});
        AppendWall(result, DescentWall, {25920, 20365, 25400}, up, {
            {{25960, 20453, 25385}, left}, {{26250, 20795, 25010}, down},
            {{26430, 20980, 24772}, down}, {{26465, 21084, 24766}, left}
        });
        AppendLedge(result, 5, 105, {{26563, 21115, 24622}, {26720, 21180, 24609}, {27490, 21354, 24425},
            {27890, 21580, 24290}, {28660, 22070, 24515}, {29280, 21715, 24437}, {29625, 21605, 24180}});
        AppendWall(result, NeedleWall, {29720, 21665, 24315}, up, {
            {{29855, 22215, 25095}, up}, {{30110, 22985, 26130}, up}, {{29880, 23700, 26630}, right},
            {{30135, 24400, 27415}, up}, {{30670, 25055, 28175}, up}
        });
        const int ridgeStart = static_cast<int>(result.rows.size());
        AppendLedge(result, 6, 96, {{30655, 25014, 28025}, {31025, 25475, 27630}, {31285, 25710, 27255},
            {31580, 26105, 27123}, {32400, 27880, 28025}, {32992, 29527, 28691},
            {33956, 31108, 29625}, {34420, 32070, 30805}, {34858, 32998, 31360},
            {34990, 33665, 31513}, {35216, 34484, 31235}});
        result.ridgeRow = ridgeStart + (static_cast<int>(result.rows.size()) - ridgeStart) * 3 / 4;
        BuildAnchors(result);
        return result;
    }();
    return layout;
}

inline const Placement& PlacementAt(int row) { return RouteLayout().rows[row]; }
inline bool IsWalking(int row) { return PlacementAt(row).wall < 0; }
inline int BridgeIndex(int row) { return PlacementAt(row).bridge; }
inline double BridgeT(int row) { return PlacementAt(row).t; }
inline int BridgeFirst(int bridge) { return RouteLayout().bridgeFirst[bridge]; }
inline int BridgeLast(int bridge) { return RouteLayout().bridgeLast[bridge]; }
inline int BridgeMiddle(int bridge) { return (BridgeFirst(bridge) + BridgeLast(bridge)) / 2; }
inline double FloorHalfWidth(int row) { return PlacementAt(row).floorWidth; }
inline Vec3 WalkingFloor(int row) { return FloorOf(PlacementAt(row)); }
inline Vec3 Forward(int row) { return PlacementAt(row).forward; }
inline Vec3 GripCenter(int row) { return PlacementAt(row).center; }
inline Vec3 StandingPosition(const Hold& hold) { return PlacementAt(hold.row).stance; }
inline int WallRow() { return RouteLayout().wallRow; }
inline int OverhangRow() { return RouteLayout().overhangRow; }
inline int CrestRow() { return RouteLayout().crestRow; }
inline int RidgeRow() { return RouteLayout().ridgeRow; }
inline int FinishRow() { return static_cast<int>(RouteLayout().rows.size()) - 1; }

inline MoveDirection Direction(int fromRow, int toRow) {
    if (toRow == fromRow + 1) return PlacementAt(toRow).incoming;
    if (toRow == fromRow - 1) {
        const MoveDirection step = PlacementAt(fromRow).incoming;
        return {-step.vertical, -step.lateral};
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
        const Placement& row = PlacementAt(i);
        const bool narrow = row.bridge >= 0 && row.t > 0.0 && row.t < 1.0;
        course.holds.push_back({i, row.center, row.kind, row.gripLoad, narrow});
        course.walking.push_back(IsWalking(i));
        if (i > 0) course.forwardDirections.push_back(row.incoming);
    }
    for (std::size_t i = 0; i < layout.anchors.size(); ++i) {
        const Anchor& anchor = layout.anchors[i];
        course.anchors.push_back(anchor.row);
        course.anchorHeights.push_back(anchor.cable.z);
        if (i > 0) {
            const int bridge = BridgeIndex(anchor.row);
            const bool bridgeSpan = bridge >= 0 && BridgeIndex(layout.anchors[i - 1].row) == bridge;
            course.anchorSagCm.push_back(bridgeSpan ? Bridge(bridge).safety_sag : 0.0);
        }
    }
    course.windPoint = BridgeMiddle(0);
    course.rockfallPoint = WallRow();
    course.insectPoint = CrestRow();
    course.tremorPoint = BridgeLast(1) + 9;
    course.startMessage = "VALDEON / Cross the Cares and climb the limestone spur.";
    course.finishMessage = "SECTION COMPLETE / Rienda de Asotin opens above the valley.";
    return course;
}

} // namespace vf::valdeon
