#include "FerrataPenarruscosRiverGeometry.h"

#include <cassert>
#include <iomanip>
#include <iostream>

namespace River = vf::penarruscos::river;

int main() {
    std::size_t count = 0;
    std::cin >> count;
    assert(count >= 2 && count <= River::MaxRows);
    std::vector<River::Row> rows(count);
    for (auto& row : rows) {
        std::cin >> row.center.x >> row.center.y >> row.center.z >> row.edge[0].x >> row.edge[0].y
                 >> row.edge[1].x >> row.edge[1].y >> row.upstream_cm;
        assert(std::cin.good());
        row.edge[0].z = row.edge[1].z = row.center.z;
    }
    River::Mesh mesh;
    assert(River::build_mesh(rows, mesh));

    auto broken = rows;
    std::swap(broken[broken.size() / 2].edge[0], broken[broken.size() / 2].edge[1]);
    River::Mesh rejected;
    assert(!River::build_mesh(broken, rejected) && rejected.vertices.empty());
    broken = rows;
    broken[1].upstream_cm = broken[0].upstream_cm;
    assert(!River::build_mesh(broken, rejected) && rejected.vertices.empty());

    constexpr auto columns = River::CrossSections.size();
    assert(mesh.vertices.size() == count * columns);
    assert(mesh.triangles.size() == (count - 1) * (columns - 1) * 6);
    std::cout << mesh.vertices.size() << ' ' << mesh.triangles.size() / 3 << '\n' << std::setprecision(18);
    for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
        const auto& vertex = mesh.vertices[i];
        const auto& point = vertex.position;
        const auto& normal = vertex.normal;
        const auto& cross = vertex.across;
        assert(std::abs(std::hypot(normal.x, normal.y, normal.z) - 1) < 1.e-11);
        assert(std::abs(normal.x * cross.x + normal.y * cross.y) < 1.e-11);
        assert(normal.z > 0 && vertex.bank_mask >= 0 && vertex.bank_mask <= 1);
        const auto column = i % columns;
        if (column == 0 || column == columns - 1) {
            const auto& edge = rows[i / columns].edge[column > 0];
            assert(point.x == edge.x && point.y == edge.y && point.z == edge.z);
        }
        std::cout << point.x << ' ' << point.y << ' ' << point.z << ' '
                  << vertex.transverse_uv << ' ' << vertex.downstream_uv << ' ' << vertex.bank_mask << '\n';
    }
    for (std::size_t i = 0; i < mesh.triangles.size(); i += 3) {
        const auto a = mesh.triangles[i], b = mesh.triangles[i + 1], c = mesh.triangles[i + 2];
        assert(River::area_xy(mesh.vertices[a].position, mesh.vertices[b].position, mesh.vertices[c].position) < 0);
        std::cout << a << ' ' << b << ' ' << c << '\n';
    }
}
