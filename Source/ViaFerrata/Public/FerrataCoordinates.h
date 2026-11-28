#pragma once

#include "ClimbSimulation.h"
#include "Math/Vector.h"

inline FVector ToUnrealVector(const vf::Vec3& Point)
{
    return FVector(Point.x, Point.y, Point.z);
}
