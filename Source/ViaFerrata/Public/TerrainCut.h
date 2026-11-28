#pragma once

#include <array>
#include <cmath>
#include <vector>
#include <utility>

namespace vf
{
struct CutPoint
{
    double x = 0, y = 0;
    std::array<double, 3> bary{0, 0, 0};
};

struct CutRectangle
{
    double minX, minY, maxX, maxY;
};

using CutTriangle = std::array<CutPoint, 3>;

inline double CutAreaTwice(const CutTriangle& t)
{
    return (t[1].x-t[0].x)*(t[2].y-t[0].y) - (t[1].y-t[0].y)*(t[2].x-t[0].x);
}

// Subtract a convex rectangle by emitting the outside half at each edge.
// Barycentric coordinates retain the original terrain plane and every UV set.
inline std::vector<CutTriangle> SubtractRectangle(const CutTriangle& triangle, const CutRectangle& rect)
{
    std::vector<CutPoint> remaining(triangle.begin(), triangle.end());
    std::vector<CutTriangle> result;
    const auto distance = [&rect](const CutPoint& p, int edge) {
        switch (edge)
        {
        case 0: return p.x-rect.minX;
        case 1: return rect.maxX-p.x;
        case 2: return p.y-rect.minY;
        default: return rect.maxY-p.y;
        }
    };
    const auto append = [&result](const std::vector<CutPoint>& polygon) {
        for (std::size_t i=1; i+1<polygon.size(); ++i)
        {
            CutTriangle t{polygon[0],polygon[i],polygon[i+1]};
            if (std::abs(CutAreaTwice(t)) > 1.e-10) result.push_back(t);
        }
    };
    for (int edge=0; edge<4 && !remaining.empty(); ++edge)
    {
        std::vector<CutPoint> inside, outside;
        for (std::size_t i=0; i<remaining.size(); ++i)
        {
            const CutPoint& a=remaining[i];
            const CutPoint& b=remaining[(i+1)%remaining.size()];
            const double da=distance(a,edge), db=distance(b,edge);
            (da>=0 ? inside : outside).push_back(a);
            if ((da>=0) != (db>=0))
            {
                const double alpha=da/(da-db);
                CutPoint p;
                p.x=a.x+(b.x-a.x)*alpha;
                p.y=a.y+(b.y-a.y)*alpha;
                for (int j=0; j<3; ++j) p.bary[j]=a.bary[j]+(b.bary[j]-a.bary[j])*alpha;
                inside.push_back(p);
                outside.push_back(p);
            }
        }
        append(outside);
        remaining=std::move(inside);
    }
    return result;
}
}
