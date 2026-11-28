#include "ClimbSimulation.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace vf {
namespace {

template <typename AnchorList>
int FindSegment(const AnchorList& anchors, int point) {
    const auto after = std::upper_bound(anchors.begin(), anchors.end(), point);
    const int index = static_cast<int>(after - anchors.begin()) - 1;
    return std::clamp(index, 0, static_cast<int>(anchors.size()) - 2);
}

MoveDirection DirectionBetween(const Vec3& from, const Vec3& to) {
    const double dy = to.y - from.y, dz = to.z - from.z;
    if (std::abs(dy) > std::abs(dz)) return {0, dy > 0 ? 1 : -1};
    if (dz != 0) return {dz > 0 ? 1 : -1, 0};
    return {};
}

MoveDirection RouteDirection(const CourseProfile& course, int row, int delta) {
    const int next = row + delta;
    if (next < 0 || next >= static_cast<int>(course.holds.size())) return {};
    if (course.forwardDirections.empty())
        return DirectionBetween(course.holds[row].position, course.holds[next].position);
    const auto command = course.forwardDirections[std::min(row, next)];
    return {delta * command.vertical, delta * command.lateral};
}

bool IsStepCommand(MoveDirection command) {
    return (command.vertical == 0 && (command.lateral == -1 || command.lateral == 1))
        || (command.lateral == 0 && (command.vertical == -1 || command.vertical == 1));
}

bool IsSound(const Hold& hold) {
    return hold.kind == HoldKind::Safe || hold.kind == HoldKind::Rock;
}

bool IsValidCourse(const CourseProfile& course) {
    const auto& holds = course.holds;
    const auto& anchors = course.anchors;
    if (holds.size() < 2 || holds.size() > static_cast<std::size_t>(std::numeric_limits<int>::max() - 1)
        || anchors.size() < 2)
        return false;
    const int last = static_cast<int>(holds.size()) - 1;
    if (anchors.front() != 0 || anchors.back() != last)
        return false;
    if (!course.anchorHeights.empty() && (course.anchorHeights.size() != anchors.size() ||
        std::any_of(course.anchorHeights.begin(), course.anchorHeights.end(), [](double height) { return !std::isfinite(height); })))
        return false;
    if (!course.anchorSagCm.empty() && (course.anchorSagCm.size() != anchors.size() - 1 ||
        std::any_of(course.anchorSagCm.begin(), course.anchorSagCm.end(), [](double sag) { return !std::isfinite(sag) || sag < 0; })))
        return false;
    if ((!course.walking.empty() && course.walking.size() != holds.size()) ||
        (!course.forwardDirections.empty() && (course.forwardDirections.size() != holds.size() - 1 ||
            !std::all_of(course.forwardDirections.begin(), course.forwardDirections.end(), IsStepCommand))))
        return false;
    int previousAnchor = -1;
    for (int point : anchors) {
        if (point <= previousAnchor || point > last || !IsSound(holds[point])) return false;
        previousAnchor = point;
    }
    for (int point : {course.windPoint, course.rockfallPoint, course.insectPoint, course.tremorPoint}) {
        if (point != -1 && (point <= 0 || point >= last || !IsSound(holds[point]))) return false;
    }
    for (int point = 0; point <= last; ++point) {
        const Hold& hold = holds[point];
        const Vec3& c = hold.position;
        if (!std::isfinite(c.x) || !std::isfinite(c.y) || !std::isfinite(c.z)
            || hold.kind < HoldKind::Safe || hold.kind > HoldKind::Rock
            || !std::isfinite(hold.gripLoad) || hold.gripLoad < 1.0 || hold.gripLoad > 2.5
            || (hold.narrowFooting && (course.walking.empty() || !course.walking[point] || !IsSound(hold))))
            return false;
        if (point > 0) {
            const Vec3& p = holds[point - 1].position;
            const auto back = RouteDirection(course, point, -1);
            const double distance = std::hypot(c.x - p.x, c.y - p.y, c.z - p.z);
            if (!IsStepCommand(back) || !std::isfinite(distance) || distance <= 0) return false;
            if (point < last) {
                const auto next = RouteDirection(course, point, 1);
                if (next.vertical == back.vertical && next.lateral == back.lateral) return false;
            }
        }
        if (hold.kind == HoldKind::Missing) {
            // Gap prep needs a vertical reach and an available lateral lean in either direction.
            if (point == 0 || point == last || !IsSound(holds[point - 1]) || !IsSound(holds[point + 1]))
                return false;
            const Vec3& before = holds[point - 1].position;
            const Vec3& after = holds[point + 1].position;
            if (RouteDirection(course, point - 1, 1).vertical == 0 || RouteDirection(course, point + 1, -1).vertical == 0)
                return false;
            const int forwardLean = after.y < before.y ? -1 : 1;
            const int reverseLean = before.y < after.y ? -1 : 1;
            if (RouteDirection(course, point - 1, -1).lateral == forwardLean
                || RouteDirection(course, point + 1, 1).lateral == reverseLean)
                return false;
        }
    }
    return true;
}

CourseProfile CamalenoProfile() {
    using Camaleno = ClimbSimulation;
    // Authored lower-pitch adaptation in section centimetres. Clusters of steel
    // steps give way to natural holds on the approach to the left traverse and
    // on its exit. The documented turn starts about six metres up.
    constexpr std::array<std::array<int, 2>, Camaleno::LastRow + 1> path{{
        {0, 0}, {7, 57}, {13, 122}, {18, 181}, {15, 245}, {20, 310},
        {29, 360}, {57, 415}, {47, 491}, {43, 551}, {36, 613},
        {-18, 616}, {-71, 609}, {-126, 590}, {-181, 588},
        {-187, 663}, {-184, 733}, {-177, 798}, {-168, 869}, {-159, 940},
        {-147, 1007}, {-134, 1078}, {-121, 1183}, {-108, 1245}, {-102, 1309},
        {-90, 1388}, {-77, 1438}, {-65, 1507}, {-62, 1560}
    }};
    CourseProfile course;
    course.holds.reserve(path.size());
    for (int row = 0; row <= Camaleno::LastRow; ++row) {
        const auto index = static_cast<std::size_t>(row);
        Hold hold{row, {0, static_cast<double>(path[index][0]), static_cast<double>(path[index][1])}, HoldKind::Safe};
        if (row == Camaleno::FirstMissingRow)
            hold.kind = HoldKind::Missing;
        else if (row == Camaleno::LooseRow)
            hold.kind = HoldKind::Loose;
        else if (row == 8 || (row >= 11 && row <= 13) || row == 16 || row == 22)
            hold.kind = HoldKind::Rock;
        course.holds.push_back(hold);
    }
    course.anchors.assign(Camaleno::AnchorPoints.begin(), Camaleno::AnchorPoints.end());
    course.windPoint = Camaleno::WindRow;
    course.rockfallPoint = Camaleno::RockfallRow;
    course.insectPoint = Camaleno::InsectRow;
    course.tremorPoint = Camaleno::TremorRow;
    course.startMessage = "CAMALENO / Keep one clip attached while transferring the other.";
    course.finishMessage = "SECTION COMPLETE / The Picos open before you.";
    return course;
}

} // namespace

ClimbSimulation::ClimbSimulation() : course_(CamalenoProfile()) {
    Restart();
}

bool ClimbSimulation::SetCourse(CourseProfile course) {
    if (!IsValidCourse(course))
        return false;
    for (std::size_t i = 0; i < course.holds.size(); ++i)
        course.holds[i].row = static_cast<int>(i);
    course_ = std::move(course);
    Restart();
    return true;
}

const Hold* ClimbSimulation::GetHold(int row) const {
    if (row < 0 || row > FinishPoint())
        return nullptr;
    return &Route()[static_cast<std::size_t>(row)];
}

bool ClimbSimulation::SetHoldDepth(int row, double depth) {
    if (!GetHold(row) || !std::isfinite(depth) || std::abs(depth) > 10000)
        return false;
    course_.holds[static_cast<std::size_t>(row)].position.x = depth;
    return true;
}

bool ClimbSimulation::SetFittedPositions(const std::vector<Vec3>& positions, const std::vector<double>& anchorHeights) {
    if (positions.size() != course_.holds.size()) return false;
    CourseProfile fitted = course_;
    for (std::size_t i = 0; i < positions.size(); ++i) fitted.holds[i].position = positions[i];
    fitted.anchorHeights = anchorHeights;
    return SetCourse(std::move(fitted));
}

AttemptCondition ClimbSimulation::SelectCondition(std::uint32_t seed) {
    const auto roll = seed % 200;
    if (roll < 140) return AttemptCondition::Calm;
    if (roll < 155) return AttemptCondition::Wind;
    if (roll < 168) return AttemptCondition::Rockfall;
    if (roll < 183) return AttemptCondition::Insects;
    if (roll < 198) return AttemptCondition::Wet;
    return AttemptCondition::Tremor;
}

void ClimbSimulation::Restart(AttemptCondition condition) {
    state_ = ClimbState{};
    state_.condition = condition;
    state_.message = condition == AttemptCondition::Wet
        ? "WET ROCK / Rest to at least 45% grip before long reaches."
        : course_.startMessage;
    moveCooldown_ = fallVelocity_ = arrestDistance_ = 0;
    fallProtected_ = encounterTriggered_ = false;
    recoveryRow_ = 0;
}

int ClimbSimulation::AttachedCount() const {
    return (state_.clips[0] >= 0 ? 1 : 0) + (state_.clips[1] >= 0 ? 1 : 0);
}

bool ClimbSimulation::AtAnchor() const {
    return std::binary_search(Anchors().begin() + 1, Anchors().end() - 1, state_.row);
}

int ClimbSimulation::SegmentForPoint(int point) {
    return FindSegment(AnchorPoints, point);
}

int ClimbSimulation::SegmentAt(int point) const {
    return FindSegment(Anchors(), point);
}

bool ClimbSimulation::IsWalking(int row) const {
    return !course_.walking.empty() && row >= 0 && row <= FinishPoint() && course_.walking[row];
}

MoveDirection ClimbSimulation::NextDirection(int routeDelta) const {
    if (routeDelta != -1 && routeDelta != 1)
        return {};
    return RouteDirection(course_, state_.row, routeDelta);
}

int ClimbSimulation::GapLeanDirection(int routeDelta) const {
    if (NextDirection(routeDelta).vertical == 0)
        return 0;
    const Hold* adjacent = GetHold(state_.row + routeDelta);
    const Hold* across = GetHold(state_.row + 2 * routeDelta);
    if (!adjacent || adjacent->kind != HoldKind::Missing || !across || across->kind == HoldKind::Missing)
        return 0;
    return across->position.y < GetHold(state_.row)->position.y ? -1 : 1;
}

bool ClimbSimulation::IsLongReachAhead(int routeDelta) const {
    if (routeDelta != -1 && routeDelta != 1)
        return false;
    if (GapLeanDirection(routeDelta) != 0)
        return true;
    const Hold* next = GetHold(state_.row + routeDelta);
    if (!next || (IsWalking(state_.row) && IsWalking(next->row)))
        return false;
    const Vec3& current = GetHold(state_.row)->position;
    return std::hypot(next->position.x - current.x, next->position.y - current.y,
                      next->position.z - current.z) > LongReachCm;
}

bool ClimbSimulation::IsInRockfallPath() const {
    const double y = GetHold(state_.row)->position.y + state_.lean * LeanOffset;
    return state_.hazard == HazardKind::Rockfall && std::abs(y - state_.rockfallCenterY) < 18;
}

double ClimbSimulation::TremorStrength() const {
    if (state_.hazard != HazardKind::Tremor) return 0;
    const double elapsed = TremorSeconds - state_.hazardSeconds;
    const auto pulse = [elapsed](double start, double duration) {
        const double t = std::clamp((elapsed - start) / duration, 0.0, 1.0);
        return 4 * t * (1 - t);
    };
    return 0.68 * pulse(1.0, 1.45) + pulse(2.95, 2.05);
}

double ClimbSimulation::GripRecoveryRate() const {
    const double load = GetHold(state_.row)->gripLoad;
    return load == 1.0 && AtAnchor() ? 16.0 : 8.0 - 15.0 * (load - 1.0);
}

bool ClimbSimulation::Step(int verticalDelta, int lateralDelta) {
    if (state_.phase != ClimbPhase::Climbing)
        return false;
    const bool lateral = verticalDelta == 0 && (lateralDelta == -1 || lateralDelta == 1);
    const bool vertical = lateralDelta == 0 && (verticalDelta == -1 || verticalDelta == 1);
    if (!lateral && !vertical)
        return false;

    int routeDelta = 0;
    if (!lateral || state_.hazard != HazardKind::Rockfall) {
        for (int delta : {1, -1}) {
            const MoveDirection direction = NextDirection(delta);
            if (direction.vertical == verticalDelta && direction.lateral == lateralDelta) {
                routeDelta = delta;
                break;
            }
        }
    }
    if (routeDelta == 0 && lateral) {
        state_.lean = state_.lean == lateralDelta ? 0 : lateralDelta;
        state_.braced = false;
        return true;
    }
    if (moveCooldown_ > 0)
        return false;
    if (routeDelta == 0) {
        state_.message = "FOLLOW THE LINE / Reach in the direction of the next hold.";
        return false;
    }

    const int gapDirection = GapLeanDirection(routeDelta);
    const bool spanGap = gapDirection != 0 && state_.lean == gapDirection;
    const int targetRow = state_.row + routeDelta * (spanGap ? 2 : 1);
    const Hold* target = GetHold(targetRow);
    if (!target)
        return false;
    for (const int clip : state_.clips) {
        if (clip >= 0 && (targetRow > Anchors()[clip + 1] || targetRow < Anchors()[clip])) {
            // The cable crossed by the move can end at the very next hold.
            state_.clipTargetSegment = SegmentAt(std::min(state_.row, targetRow));
            state_.message = "CABLE STOP / Transfer both clips past this anchor, one at a time.";
            return false;
        }
    }

    if (target->kind == HoldKind::Missing) {
        BeginFall("MISSING RUNG / Your hand found empty space.");
        return false;
    }
    const Hold& current = *GetHold(state_.row);
    if (current.narrowFooting && state_.condition == AttemptCondition::Wet && state_.lean != 0) {
        BeginFall("SLIPPERY TREAD / You stepped with your weight outside the bridge line.");
        return false;
    }
    const bool longReach = IsLongReachAhead(routeDelta);
    if (longReach && state_.condition == AttemptCondition::Wet && state_.stamina < WetReachMinGrip) {
        BeginFall("WET REACH / Your tired grip slipped on the wet rock.");
        return false;
    }
    const bool walking = IsWalking(current.row) && IsWalking(targetRow);
    const double reachCost = longReach ? 7 : verticalDelta > 0 ? 3.5 : verticalDelta < 0 ? 1.5 : 2.5;
    const double cost = walking ? 0.55 : reachCost * std::max(current.gripLoad, target->gripLoad);
    if (state_.stamina < cost) {
        BeginFall("EXHAUSTED / Your grip gave out. Rest between moves.");
        return false;
    }
    state_.stamina -= cost;
    state_.row = targetRow;
    state_.lean = 0;
    state_.braced = false;
    moveCooldown_ = 0.24;
    EnterHold();
    return true;
}

void ClimbSimulation::EnterHold() {
    const Hold* hold = GetHold(state_.row);
    state_.clipTargetSegment = SegmentAt(state_.row);
    state_.looseSeconds = hold->kind == HoldKind::Loose ? 1.8 : 0;
    if (state_.looseSeconds > 0) {
        state_.message = "LOOSE RUNG / It is pulling out. Move to another hold!";
    } else {
        recoveryRow_ = state_.row;
        state_.message = AtAnchor() ? "ANCHOR / Transfer each clip separately. Keep the other attached." : "Find your next hold. Rest to recover grip.";
    }

    if (!encounterTriggered_ && state_.condition == AttemptCondition::Wind
        && course_.windPoint >= 0 && state_.row >= course_.windPoint) {
        state_.hazard = HazardKind::Wind;
        state_.hazardSeconds = 3.2;
        state_.message = "GUST APPROACHING / Brace and hold still until it passes.";
    } else if (!encounterTriggered_ && state_.condition == AttemptCondition::Rockfall
               && course_.rockfallPoint >= 0 && state_.row >= course_.rockfallPoint) {
        state_.hazard = HazardKind::Rockfall;
        state_.hazardSeconds = 3.0;
        state_.rockfallOriginRow = state_.row;
        state_.rockfallCenterY = hold->position.y;
        state_.message = "ROCKFALL / Lean left or right and stay out of its path.";
    } else if (!encounterTriggered_ && state_.condition == AttemptCondition::Insects
               && course_.insectPoint >= 0 && state_.row >= course_.insectPoint) {
        state_.hazard = HazardKind::Insects;
        state_.hazardSeconds = 4.0;
        state_.message = "INSECTS APPROACHING / Tuck your face and hold still until they pass.";
    } else if (!encounterTriggered_ && state_.condition == AttemptCondition::Tremor
               && course_.tremorPoint >= 0 && state_.row >= course_.tremorPoint) {
        state_.hazard = HazardKind::Tremor;
        state_.hazardSeconds = TremorSeconds;
        state_.message = "TREMOR / Brace and wait for the aftershock.";
    }
    encounterTriggered_ |= state_.hazard != HazardKind::None;

    if (state_.row == FinishPoint()) {
        state_.phase = ClimbPhase::Complete;
        state_.hazard = HazardKind::None;
        state_.hazardSeconds = 0;
        state_.message = course_.finishMessage;
    }
}

bool ClimbSimulation::CanCommitClip(int index, int segment) const {
    if (index < 0 || static_cast<std::size_t>(index) >= state_.clips.size()
        || state_.phase != ClimbPhase::Climbing)
        return false;
    const bool attached = state_.clips[static_cast<std::size_t>(index)] >= 0;
    if (segment == -1)
        return attached;
    const auto& anchors = Anchors();
    if (attached || segment < 0 || static_cast<std::size_t>(segment) >= anchors.size() - 1)
        return false;
    return state_.row >= anchors[segment] && state_.row <= anchors[segment + 1];
}

bool ClimbSimulation::CommitClip(int index, int segment) {
    if (!CanCommitClip(index, segment))
        return false;
    state_.clips[static_cast<std::size_t>(index)] = segment;
    if (segment == -1) {
        state_.message = AttachedCount() == 0 ? "UNPROTECTED / Both clips are detached. A fall is fatal." : "ONE CLIP HOLDS / Reattach the detached clip before releasing the other.";
    } else {
        state_.message = AttachedCount() == 2 ? "BOTH CLIPS ATTACHED / Check your next hold." : "CLIP ATTACHED / One attachment is protecting you.";
    }
    return true;
}

bool ClimbSimulation::ToggleClip(int index) {
    if (index < 0 || static_cast<std::size_t>(index) >= state_.clips.size())
        return false;
    const int clip = state_.clips[static_cast<std::size_t>(index)];
    return CommitClip(index, clip >= 0 ? -1 : state_.clipTargetSegment);
}

bool ClimbSimulation::Brace() {
    if (state_.phase != ClimbPhase::Climbing)
        return false;
    state_.braced = true;
    switch (state_.hazard) {
    case HazardKind::Insects: state_.message = "FACE TUCKED / Hold still until the insects pass."; break;
    case HazardKind::Rockfall: state_.message = "ROCKFALL / Lean to get clear of the rocks!"; break;
    case HazardKind::Tremor: state_.message = "BRACED / Hold firm through the aftershock."; break;
    default: state_.message = "BRACED / Hold position until the gust passes."; break;
    }
    return true;
}

void ClimbSimulation::ForceFall() {
    if (state_.phase == ClimbPhase::Climbing)
        BeginFall("GRIP RELEASED / Falling!");
}

void ClimbSimulation::ReportGroundImpact(double fallDistance) {
    if (state_.phase != ClimbPhase::Falling || !std::isfinite(fallDistance))
        return;
    state_.fallDistance = std::max(0.0, fallDistance);
    fallVelocity_ = 0;
    if (fallProtected_) {
        state_.phase = ClimbPhase::Arrested;
        state_.stamina = std::max(0.0, state_.stamina - 20);
        state_.message = "FALL STOPPED / You reached the terrain with a clip attached. Recover to the last sound hold.";
    } else {
        state_.phase = ClimbPhase::Dead;
        state_.message = "FATAL IMPACT / You hit the terrain without a clip attached. Restart the section.";
    }
}

void ClimbSimulation::BeginFall(const char* reason) {
    state_.phase = ClimbPhase::Falling;
    state_.fallDistance = 0;
    state_.looseSeconds = 0;
    state_.braced = false;
    state_.hazard = HazardKind::None;
    state_.hazardSeconds = 0;
    state_.message = reason;
    ++state_.falls;
    fallVelocity_ = 0;
    fallProtected_ = AttachedCount() > 0;
    arrestDistance_ = std::numeric_limits<double>::infinity();
    const auto cableHeight = [this](int anchor) {
        return course_.anchorHeights.empty() ? GetHold(Anchors()[anchor])->position.z : course_.anchorHeights[anchor];
    };
    for (int clip : state_.clips) {
        if (clip < 0) continue;
        const auto& hold = *GetHold(state_.row);
        const double startZ = cableHeight(clip), endZ = cableHeight(clip + 1);
        double drop = std::max(0.0, hold.position.z - std::min(startZ, endZ)) + ArrestBelowAnchor;
        if (hold.narrowFooting) {
            const double t = static_cast<double>(state_.row - Anchors()[clip]) / (Anchors()[clip + 1] - Anchors()[clip]);
            const double sag = course_.anchorSagCm.empty() ? 0.0 : course_.anchorSagCm[clip];
            const double cableZ = startZ + (endZ - startZ) * t - sag * (4 * t * (1 - t));
            // Use the nearby part of the bridge cable, above the harness. The
            // lanyard deploys locally rather than sliding a full span downhill.
            constexpr double HarnessBelowHoldCm = 50;
            constexpr double LoadedBridgeLanyardCm = 155;
            drop = std::max(18.0, hold.position.z - HarnessBelowHoldCm + LoadedBridgeLanyardCm - cableZ);
        }
        arrestDistance_ = std::min(arrestDistance_, drop);
    }
}

bool ClimbSimulation::Recover() {
    if (state_.phase != ClimbPhase::Arrested)
        return false;
    state_.row = recoveryRow_;
    state_.lean = 0;
    state_.phase = ClimbPhase::Climbing;
    state_.fallDistance = 0;
    state_.stamina = std::max(state_.stamina, 35.0);
    state_.message = "BACK ON THE WALL / Breathe. Check both clips and choose a sound hold.";
    moveCooldown_ = 0.35;
    return true;
}

void ClimbSimulation::Tick(double seconds, bool useTerrainImpact) {
    if (!std::isfinite(seconds) || seconds <= 0)
        return;
    // Bounded substeps keep hazard and fall timing consistent across frame rates.
    while (seconds > 0) {
        const double step = std::min(seconds, 1.0 / 60.0);
        TickSlice(step, useTerrainImpact);
        seconds -= step;
    }
}

void ClimbSimulation::TickSlice(double seconds, bool useTerrainImpact) {
    if (state_.phase == ClimbPhase::Dead || state_.phase == ClimbPhase::Complete)
        return;
    state_.elapsed += seconds;
    moveCooldown_ = std::max(0.0, moveCooldown_ - seconds);

    if (state_.phase == ClimbPhase::Falling) {
        state_.fallDistance += fallVelocity_ * seconds + 0.5 * 981 * seconds * seconds;
        fallVelocity_ += 981 * seconds;
        if (fallProtected_ && state_.fallDistance >= arrestDistance_) {
            state_.fallDistance = arrestDistance_;
            state_.phase = ClimbPhase::Arrested;
            state_.stamina = std::max(0.0, state_.stamina - 20);
            state_.message = "FALL ARRESTED / Your lanyard caught you. Recover to the last sound hold.";
        } else if (!fallProtected_ && state_.fallDistance >= (useTerrainImpact ? 100000.0
            : GetHold(state_.row)->narrowFooting ? 3800.0 : 1000.0)) {
            state_.phase = ClimbPhase::Dead;
            state_.message = "FATAL FALL / No clip was attached. Restart the section.";
        }
        return;
    }
    if (state_.phase == ClimbPhase::Arrested)
        return;

    if (moveCooldown_ == 0) {
        const double recovery = GripRecoveryRate();
        state_.stamina = std::clamp(state_.stamina + seconds * recovery, 0.0, 100.0);
        if (state_.stamina == 0 && recovery < 0) {
            BeginFall("EXHAUSTED / Find a stance before your grip gives out on the overhang.");
            return;
        }
    }
    if (state_.looseSeconds > 0) {
        state_.looseSeconds -= seconds;
        if (state_.looseSeconds <= 0) {
            BeginFall("RUNG FAILED / The loose rung pulled free.");
            return;
        }
    }
    if (state_.hazard != HazardKind::None) {
        state_.hazardSeconds = std::max(0.0, state_.hazardSeconds - seconds);
        if (state_.hazard == HazardKind::Tremor && !state_.braced) {
            state_.stamina = std::max(0.0, state_.stamina - 78 * TremorStrength() * seconds);
            if (state_.stamina == 0) {
                BeginFall("AFTERSHOCK / The shaking exhausted your grip.");
                return;
            }
        }
        if (state_.hazardSeconds <= 0) {
            const HazardKind hazard = state_.hazard;
            const bool defended = state_.braced;
            const bool inRockPath = IsInRockfallPath();
            state_.hazard = HazardKind::None;
            state_.braced = false;
            switch (hazard) {
            case HazardKind::Wind:
                if (!defended) BeginFall("GUST / The crosswind tore away your grip.");
                else state_.message = "GUST PASSED / You held firm. Continue when ready.";
                break;
            case HazardKind::Rockfall:
                if (inRockPath) BeginFall("ROCKFALL / A falling stone knocked you off the wall.");
                else state_.message = "ROCKFALL PASSED / The stones missed you. Continue when ready.";
                break;
            case HazardKind::Insects:
                if (!defended) state_.stamina = std::max(0.0, state_.stamina - 15);
                state_.message = defended ? "INSECTS PASSED / Your tucked face kept you steady."
                    : "INSECTS PASSED / The swarm distracted you. Rest to recover grip.";
                break;
            case HazardKind::Tremor:
                state_.message = "SHAKING PASSED / Check your grip before moving.";
                break;
            case HazardKind::None:
                break;
            }
        }
    }
}

} // namespace vf
