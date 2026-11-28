#include "TerrainCut.h"
#include <cassert>
#include <iostream>

int main()
{
    // Independent area/plane checks across rectangles crossing a triangulated grid,
    // including cuts exactly on vertices and cuts that fully remove a triangle.
    for (int winding : {-1,1}) for (int n=0; n<80; ++n)
    {
        const double inset=(n%10)*0.13;
        const vf::CutRectangle rect{-3+inset,-2+(n%8)*0.17,3-inset,2-(n%8)*0.11};
        double keptArea=0;
        for (int x=-5; x<5; ++x) for (int y=-5; y<5; ++y)
        {
            const std::array<std::array<double,2>,4> corners{{{{double(x),double(y)}},{{double(x+1),double(y)}},{{double(x+1),double(y+1)}},{{double(x),double(y+1)}}}};
            for (const auto& ids : {std::array<int,3>{0,1,2},std::array<int,3>{0,2,3}})
            {
                vf::CutTriangle input;
                for (int i=0; i<3; ++i)
                {
                    const int corner=ids[winding<0 ? 2-i : i];
                    input[i].x=corners[corner][0]; input[i].y=corners[corner][1]; input[i].bary[i]=1;
                }
                for (const auto& t : vf::SubtractRectangle(input,rect))
                {
                    assert(vf::CutAreaTwice(t)*winding>0);
                    keptArea+=std::abs(vf::CutAreaTwice(t))*0.5;
                    bool left=true,right=true,below=true,above=true;
                    for (const auto& p:t)
                    {
                        left &= p.x<=rect.minX+1.e-9; right &= p.x>=rect.maxX-1.e-9;
                        below &= p.y<=rect.minY+1.e-9; above &= p.y>=rect.maxY-1.e-9;
                        double sum=0,z=0,u=0,v=0;
                        for (int i=0; i<3; ++i)
                        {
                            assert(std::isfinite(p.bary[i]) && p.bary[i]>=-1.e-9 && p.bary[i]<=1+1.e-9);
                            sum+=p.bary[i];
                            z+=p.bary[i]*(2*input[i].x-3*input[i].y+7);
                            u+=p.bary[i]*input[i].x/20; v+=p.bary[i]*input[i].y/40;
                        }
                        assert(std::abs(sum-1)<1.e-9);
                        assert(std::abs(z-(2*p.x-3*p.y+7))<1.e-9);
                        assert(std::abs(u-p.x/20)<1.e-9 && std::abs(v-p.y/40)<1.e-9);
                    }
                    assert(left || right || below || above); // Entire triangle outside at least one cut half-plane.
                }
            }
        }
        assert(std::abs(keptArea-(100-(rect.maxX-rect.minX)*(rect.maxY-rect.minY)))<1.e-8);
    }
    std::cout << "Terrain rectangle subtraction: area, winding, exclusion, plane and UV preservation passed.\n";
}
