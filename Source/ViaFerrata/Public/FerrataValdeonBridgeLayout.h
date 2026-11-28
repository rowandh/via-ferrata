#pragma once

#include "ClimbSimulation.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace vf::valdeon {

// Course-local centimetres. Each suspended tread stays rigid while its center moves.
struct BridgeProfile {
    Vec3 near, far;
    int tread_count;
    double tread_depth, half_width, tread_thickness, deck_sag;
    double rail_offset, rail_height, rail_sag;
    double safety_offset, safety_height, safety_sag;
    double max_deflection;
};

inline constexpr std::array<BridgeProfile, 2> Bridges{{
    {{0, 0, 100}, {3180, 1462, 430}, 133, 18.8, 38.0, 4.8, 154.0,
        62.0, 112.0, 140.0, 0.0, 198.0, 163.0, 14.0},
    {{7633, 3711, 6650}, {8247, 6637, 7250}, 82, 20.5, 26.5, 2.8, 136.0,
        50.5, 111.0, 128.0, 31.0, 149.0, 143.0, 11.0}
}};

inline constexpr const BridgeProfile& Bridge(int index) { return Bridges[index]; }

inline double BridgeLength(int index) {
    const auto& bridge = Bridge(index);
    return std::hypot(bridge.far.x - bridge.near.x, bridge.far.y - bridge.near.y);
}

inline Vec3 BridgeForward(int index) {
    const auto& bridge = Bridge(index);
    const double length = BridgeLength(index);
    return {(bridge.far.x - bridge.near.x) / length, (bridge.far.y - bridge.near.y) / length, 0};
}

// The handline on the traveler's right is +1.
inline Vec3 BridgeAcross(int index) {
    const Vec3 forward = BridgeForward(index);
    return {-forward.y, forward.x, 0};
}

inline double BridgeTreadT(int index, int tread) {
    const int count = Bridge(index).tread_count;
    return (std::clamp(tread, 0, count - 1) + 0.5) / count;
}

inline double BridgeSagWeight(double t) {
    const double fraction = std::clamp(t, 0.0, 1.0);
    return 4.0 * fraction * (1.0 - fraction);
}

inline double BridgeDeflection(int index, double displacement) {
    return std::clamp(displacement, -2.5, Bridge(index).max_deflection);
}

// A loaded deck pulls its tied handlines down with it. The separately anchored
// safety line has no deck load in its positional model.
inline constexpr double BridgeRailDeflectionRatio = 0.72;

inline Vec3 BridgePoint(int index, double t, double across, double height, double sag) {
    const auto& bridge = Bridge(index);
    const double fraction = std::clamp(t, 0.0, 1.0);
    const Vec3 right = BridgeAcross(index);
    return {
        bridge.near.x + (bridge.far.x - bridge.near.x) * fraction + right.x * across,
        bridge.near.y + (bridge.far.y - bridge.near.y) * fraction + right.y * across,
        bridge.near.z + (bridge.far.z - bridge.near.z) * fraction + height - sag * BridgeSagWeight(fraction)
    };
}

inline Vec3 BridgeDeck(int index, double t, double across = 0, double deflection = 0) {
    return BridgePoint(index, t, across, 0, Bridge(index).deck_sag + BridgeDeflection(index, deflection));
}

inline Vec3 BridgeRail(int index, double t, int side, double deflection = 0) {
    const auto& bridge = Bridge(index);
    return BridgePoint(index, t, bridge.rail_offset * side, bridge.rail_height,
        bridge.rail_sag + BridgeRailDeflectionRatio * BridgeDeflection(index, deflection));
}

inline Vec3 BridgeSafety(int index, double t) {
    const auto& bridge = Bridge(index);
    return BridgePoint(index, t, bridge.safety_offset, bridge.safety_height, bridge.safety_sag);
}

} // namespace vf::valdeon
