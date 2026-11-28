#pragma once

#include "ClimbSimulation.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

namespace vf::penarruscos::river {

// Cross sections are in local centimetres, ordered downstream to upstream.
struct Row {
    Vec3 center;
    std::array<Vec3, 2> edge;
    double upstream_cm;
};

struct Vertex {
    Vec3 position;
    Vec3 normal;
    Vec3 across;
    double transverse_uv;
    double downstream_uv;
    double bank_mask;
};

struct Mesh {
    std::vector<Vertex> vertices;
    std::vector<std::int32_t> triangles;
};

inline constexpr std::size_t MaxRows = 4096;
inline constexpr std::array<double, 9> CrossSections{{0.0, .065, .17, .31, .5, .69, .83, .935, 1.0}};

inline double area_xy(const Vec3& a, const Vec3& b, const Vec3& c) {
    return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

inline double smooth(double a, double b, double value) {
    const double t = std::clamp((value - a) / (b - a), 0.0, 1.0);
    return t * t * (3 - 2 * t);
}

inline bool valid_row(const Row& row) {
    const auto finite = [](const Vec3& point) {
        return std::isfinite(point.x) && std::isfinite(point.y) && std::isfinite(point.z);
    };
    if (!finite(row.center) || !finite(row.edge[0]) || !finite(row.edge[1]) || !std::isfinite(row.upstream_cm))
        return false;
    const Vec3& a = row.edge[0];
    const Vec3& b = row.edge[1];
    return row.center.z == a.z && a.z == b.z && std::hypot(a.x - b.x, a.y - b.y) > 10;
}

inline bool build_mesh(const std::vector<Row>& rows, Mesh& output) {
    if (rows.size() < 2 || rows.size() > MaxRows || std::abs(rows.front().upstream_cm) > .05
        || !std::all_of(rows.begin(), rows.end(), valid_row))
        return false;
    for (std::size_t i = 1; i < rows.size(); ++i) {
        const Row& a = rows[i - 1];
        const Row& b = rows[i];
        if (b.upstream_cm <= a.upstream_cm || b.center.z + .02 < a.center.z)
            return false;
    }

    Mesh result;
    const auto columns = static_cast<std::int32_t>(CrossSections.size());
    result.vertices.reserve(rows.size() * columns);
    result.triangles.reserve((rows.size() - 1) * (columns - 1) * 6);
    double flow_coordinate = 0;
    double previous_speed = 0;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const Row& row = rows[i];
        const Row& a = rows[i == 0 ? 0 : i - 1];
        const Row& b = rows[std::min(i + 1, rows.size() - 1)];
        const double width = std::hypot(row.edge[1].x - row.edge[0].x, row.edge[1].y - row.edge[0].y);
        const Vec3 across{(row.edge[1].x - row.edge[0].x) / width,
                          (row.edge[1].y - row.edge[0].y) / width, 0};
        const double rise = b.center.z - a.center.z;
        const Vec3 plane_normal{across.y * rise, -across.x * rise,
            across.x * (b.center.y - a.center.y) - across.y * (b.center.x - a.center.x)};
        if (plane_normal.z <= .0001)
            return false;
        const double size = std::hypot(plane_normal.x, plane_normal.y, plane_normal.z);
        const Vec3 normal{plane_normal.x / size, plane_normal.y / size, plane_normal.z / size};

        // Keep the velocity field continuous across a row and broad enough to
        // follow changes of grade without creating stripes at a bank station.
        const Row& below = rows[i > 17 ? i - 17 : 0];
        const Row& above = rows[std::min(i + 17, rows.size() - 1)];
        const double grade = std::max(0.0, above.center.z - below.center.z) / (above.upstream_cm - below.upstream_cm);
        const double speed = std::clamp(.61 + 2.6 * std::sqrt(grade) + .27 * std::sqrt(1000 / width), .66, 1.65);
        if (i != 0) {
            // Sorrosal's channel noise scrolls downstream at 1.48/1.5 UV units
            // each second. Integrate its coordinate against the local speed.
            const double distance_m = (row.upstream_cm - rows[i - 1].upstream_cm) * .01;
            flow_coordinate -= (1.48 / 1.5) * distance_m / ((speed + previous_speed) * .5);
        }
        previous_speed = speed;
        for (const double t : CrossSections) {
            const Vec3 position{std::lerp(row.edge[0].x, row.edge[1].x, t),
                                std::lerp(row.edge[0].y, row.edge[1].y, t), row.center.z};
            const double side = std::abs(t * 2 - 1);
            const double inshore = smooth(.45, .83, side) * (1 - smooth(.83, 1, side));
            const double bank = .69 + .30 * smooth(.69, 1, side) - .23 * smooth(.003, .018, grade) * inshore;
            const double cross_m = ((position.x - row.center.x) * across.x + (position.y - row.center.y) * across.y) * .01;
            result.vertices.push_back({position, normal, across, cross_m, flow_coordinate, bank});
        }
        if (i == 0)
            continue;
        const auto start = static_cast<std::int32_t>(i - 1) * columns;
        for (std::int32_t side = 0; side < columns - 1; ++side) {
            const auto p = start + side;
            const auto q = p + 1;
            const auto r = p + columns + 1;
            const auto s = p + columns;
            const auto& vertices = result.vertices;
            if (area_xy(vertices[p].position, vertices[q].position, vertices[r].position) <= .0001
                || area_xy(vertices[p].position, vertices[r].position, vertices[s].position) <= .0001)
                return false;
            result.triangles.insert(result.triangles.end(), {p, r, q, p, s, r});
        }
    }
    output = std::move(result);
    return true;
}

} // namespace vf::penarruscos::river
