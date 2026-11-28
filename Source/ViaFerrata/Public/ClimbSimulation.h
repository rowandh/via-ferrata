#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace vf {

struct Vec3 { double x = 0, y = 0, z = 0; };
enum class HoldKind { Safe, Loose, Missing, Rock };
enum class ClimbPhase { Climbing, Falling, Arrested, Dead, Complete };
enum class HazardKind { None, Wind, Rockfall, Insects, Tremor };
enum class AttemptCondition { Calm, Wind, Rockfall, Insects, Wet, Tremor };

struct Hold {
    int row = 0;
    Vec3 position;
    HoldKind kind = HoldKind::Safe;
    double gripLoad = 1.0;
    bool narrowFooting = false;
};

struct MoveDirection {
    int vertical = 0;
    int lateral = 0;
};

struct CourseProfile {
    std::vector<Hold> holds;
    std::vector<int> anchors;
    // Optional measured cable heights in anchor order. By default use the hold heights.
    std::vector<double> anchorHeights;
    // One entry per cable span. Some independently anchored suspension crossings have vertical sag.
    std::vector<double> anchorSagCm;
    // Optional explicit commands for each forward edge and upright stance for each hold.
    std::vector<MoveDirection> forwardDirections;
    std::vector<bool> walking;
    // Omit an encounter with -1; otherwise use its hold index.
    int windPoint = -1;
    int rockfallPoint = -1;
    int insectPoint = -1;
    int tremorPoint = -1;
    std::string startMessage = "Keep one clip attached while transferring the other.";
    std::string finishMessage = "SECTION COMPLETE / You reached the end of the equipped line.";
};

struct ClimbState {
    int row = 0;
    int lean = 0;
    std::array<int, 2> clips{{0, 0}};
    int clipTargetSegment = 0;
    ClimbPhase phase = ClimbPhase::Climbing;
    double stamina = 100;
    double elapsed = 0;
    double fallDistance = 0;
    AttemptCondition condition = AttemptCondition::Calm;
    HazardKind hazard = HazardKind::None;
    double hazardSeconds = 0;
    int rockfallOriginRow = 0;
    double rockfallCenterY = 0;
    bool braced = false;
    double looseSeconds = 0;
    int falls = 0;
    std::string message;
};

// The simulation owns decisions; Unreal owns input, presentation and animation.
class ClimbSimulation {
public:
    // Camaleño constants retained for the current map and its scripted playtests.
    static constexpr int LastRow = 28;
    static constexpr std::array<int, 7> AnchorPoints{0, 4, 10, 14, 19, 24, LastRow};
    static constexpr int SegmentCount = static_cast<int>(AnchorPoints.size()) - 1;
    static constexpr int FirstMissingRow = 6;
    static constexpr int LooseRow = 20;
    static constexpr int WindRow = 9;
    static constexpr int RockfallRow = 17;
    static constexpr int InsectRow = 24;
    static constexpr int TremorRow = 22;
    static constexpr double TremorSeconds = 5.5;
    static constexpr double LeanOffset = 27;
    static constexpr double LongReachCm = 88;
    static constexpr double WetReachMinGrip = 45;
    static constexpr double ArrestBelowAnchor = 75;

    ClimbSimulation();
    // Success starts a fresh attempt with rows assigned from vector order.
    // Invalid profiles leave the current course and attempt intact.
    bool SetCourse(CourseProfile course);
    const std::vector<Hold>& Route() const { return course_.holds; }
    const std::vector<int>& Anchors() const { return course_.anchors; }
    const std::vector<double>& AnchorSag() const { return course_.anchorSagCm; }
    bool IsWalking(int row) const;
    int FinishPoint() const { return static_cast<int>(Route().size()) - 1; }
    const Hold* GetHold(int row) const;
    bool SetHoldDepth(int row, double depth);
    // Apply a checked fit for the current course and begin a fresh attempt.
    bool SetFittedPositions(const std::vector<Vec3>& holds, const std::vector<double>& anchorHeights);
    const ClimbState& State() const { return state_; }

    // Move along the nearest course direction, or shift weight when no side hold is that way.
    bool Step(int verticalDelta, int lateralDelta);
    MoveDirection NextDirection(int routeDelta) const;
    int GapLeanDirection(int routeDelta) const;
    bool IsLongReachAhead(int routeDelta) const;
    int SegmentAt(int point) const;
    // Camaleño-only compatibility for the existing native playtest entry point.
    static int SegmentForPoint(int point);
    bool IsInRockfallPath() const;
    double TremorStrength() const;
    double GripRecoveryRate() const;
    // The host commits at contact. Pass -1 to detach or the recorded cable segment to attach.
    bool CanCommitClip(int index, int segment) const;
    bool CommitClip(int index, int segment);
    bool ToggleClip(int index);
    bool Brace();
    bool Recover();
    void ForceFall();
    // Host reports contact distance in cm; nonfinite input is ignored, negative clamps to zero.
    void ReportGroundImpact(double fallDistance);
    // Terrain hosts report the impact. Headless callers retain the abstract fall limit.
    void Tick(double seconds, bool useTerrainImpact = false);
    void Restart(AttemptCondition condition = AttemptCondition::Calm);
    static AttemptCondition SelectCondition(std::uint32_t seed);
    bool AtAnchor() const;
    int AttachedCount() const;

private:
    CourseProfile course_;
    ClimbState state_;
    double moveCooldown_ = 0;
    double fallVelocity_ = 0;
    double arrestDistance_ = 0;
    bool fallProtected_ = false;
    bool encounterTriggered_ = false;
    int recoveryRow_ = 0;

    void BeginFall(const char* reason);
    void EnterHold();
    void TickSlice(double seconds, bool useTerrainImpact);
};

} // namespace vf
