#include "ClimbSimulation.h"
#include "FerrataPandilloLayout.h"
#include "FerrataPenarruscosLayout.h"
#include "FerrataSocuevaLayout.h"
#include "FerrataSorrosalLayout.h"
#include "FerrataValdeonLayout.h"

#include <cassert>
#include <cmath>
#include <iostream>
#include <limits>
#include <set>

using namespace vf;
using Course = ClimbSimulation;
constexpr int FirstAnchor = Course::AnchorPoints[1];
constexpr int TraverseStart = Course::AnchorPoints[2];
constexpr int TraverseEnd = Course::AnchorPoints[3];

static void move(ClimbSimulation& climb, int up = 1, int across = 0) {
    climb.Tick(0.4);
    const bool moved = climb.Step(up, across);
    if (!moved)
        std::cerr << "Move failed at row " << climb.State().row << ", lean " << climb.State().lean << ": " << climb.State().message << '\n';
    assert(moved);
}

static void reachGap(ClimbSimulation& climb, int direction) {
    const int lean = climb.GapLeanDirection(direction);
    assert(lean != 0);
    if (climb.State().lean != lean) assert(climb.Step(0, lean));
    const auto command = climb.NextDirection(direction);
    move(climb, command.vertical, command.lateral);
}

static void transfer(ClimbSimulation& climb) {
    for (int clip = 0; clip < 2; ++clip) {
        assert(climb.ToggleClip(clip));
        assert(climb.AttachedCount() == 1);
        assert(climb.ToggleClip(clip));
        assert(climb.AttachedCount() == 2);
    }
}

// Follow the single equipped line, deliberately responding to each warning.
static int climbTo(ClimbSimulation& climb, int row) {
    int transfers = 0;
    while (climb.State().row < row) {
        if (climb.AtAnchor()) {
            transfer(climb);
            ++transfers;
        }
        if (climb.State().hazard == HazardKind::Wind) {
            assert(climb.Brace());
            climb.Tick(3.3);
        } else if (climb.State().hazard == HazardKind::Rockfall) {
            if (climb.IsInRockfallPath()) move(climb, 0, 1);
            climb.Tick(3.1);
        } else if (climb.State().hazard == HazardKind::Insects) {
            assert(climb.Brace());
            climb.Tick(4.1);
        } else if (climb.State().hazard == HazardKind::Tremor) {
            assert(climb.Brace());
            climb.Tick(Course::TremorSeconds + 0.1);
        }
        climb.Tick(0.7);
        if (climb.GapLeanDirection(1)) reachGap(climb, 1);
        else {
            const auto command = climb.NextDirection(1);
            const int previous = climb.State().row;
            move(climb, command.vertical, command.lateral);
            assert(climb.State().row == previous + 1);
        }
    }
    return transfers;
}

static void tireAtBase(ClimbSimulation& climb, double grip) {
    while (climb.State().stamina > grip) {
        climb.Tick(0.241);
        assert(climb.Step(climb.State().row == 0 ? 1 : -1, 0));
    }
}

static CourseProfile pandilloProfileFixture() {
    // Fictional coordinates for a slab, an equipped ledge and a steeper exit.
    CourseProfile course;
    course.holds = {
        {42, {0, 0, 0}, HoldKind::Safe}, {0, {25, 9, 57}, HoldKind::Rock},
        {0, {51, 17, 118}, HoldKind::Safe}, {0, {59, 76, 122}, HoldKind::Rock},
        {0, {64, 141, 117}, HoldKind::Rock}, {0, {70, 146, 200}, HoldKind::Safe},
        {0, {77, 153, 284}, HoldKind::Loose}, {0, {81, 158, 365}, HoldKind::Safe},
    };
    course.anchors = {0, 2, 4, 5, 7};
    course.windPoint = 1;
    course.rockfallPoint = 3;
    course.startMessage = "PROFILE FIXTURE / Start at the slab.";
    course.finishMessage = "SECTION COMPLETE / Fixture exit reached.";
    return course;
}

int main() {
    {
        ClimbSimulation climb;
        std::vector<Vec3> fitted;
        for (const auto& hold : climb.Route()) fitted.push_back(hold.position);
        fitted[1].x = 20;
        assert(!climb.SetFittedPositions(fitted, {-15}));
        assert(climb.GetHold(1)->position.x == 0);
        assert(climb.SetFittedPositions(fitted, {-15, 245, 613, 588, 940, 1309, 1560}));
        move(climb);
        assert(climb.GetHold(1)->position.x == 20);
        climb.ForceFall();
        climb.Tick(2);
        assert(climb.State().phase == ClimbPhase::Arrested);
        assert(climb.State().fallDistance == 57 + 15 + ClimbSimulation::ArrestBelowAnchor);
    }
    {
        ClimbSimulation climb;
        assert(climb.SetCourse(pandilloProfileFixture()));
        assert(climb.FinishPoint() == 7 && (climb.Anchors() == std::vector<int>{0, 2, 4, 5, 7}));
        assert(climb.GetHold(8) == nullptr && climb.GetHold(0)->row == 0 && climb.GetHold(3)->row == 3);
        assert(climb.State().message == "PROFILE FIXTURE / Start at the slab.");
        assert(climb.SegmentAt(2) == 1 && Course::SegmentForPoint(2) == 0);
        climb.Restart(AttemptCondition::Wind);
        move(climb);
        assert(climb.State().row == 1 && climb.State().hazard == HazardKind::Wind);
        assert(climb.Brace());
        climb.Tick(3.3);
        move(climb);
        assert(climb.State().row == 2 && climb.AtAnchor() && climb.NextDirection(1).lateral == 1);
        climb.Tick(0.4);
        assert(!climb.Step(0, 1) && climb.State().clipTargetSegment == 1);
        assert(climb.ToggleClip(0) && climb.ToggleClip(0));
        assert(!climb.Step(0, 1));
        assert(climb.ToggleClip(1) && climb.ToggleClip(1));
        move(climb, 0, 1);
        assert(climb.State().row == 3 && climb.GetHold(3)->kind == HoldKind::Rock);
        climb.ForceFall();
        climb.Tick(2);
        assert(climb.State().phase == ClimbPhase::Arrested && climb.State().fallDistance == 80);
        assert(climb.Recover());
        move(climb, 0, 1);
        assert(climb.State().row == 4 && climb.AtAnchor());
        climb.Tick(0.4);
        assert(!climb.Step(1, 0) && climb.State().clipTargetSegment == 2);
        transfer(climb);
        assert(climb.Step(1, 0)); // The short span ends at the next anchor.
        assert(climb.State().row == 5 && climb.AtAnchor());
        move(climb, -1);
        climb.Tick(0.4);
        assert(!climb.Step(0, -1) && climb.State().clipTargetSegment == 1);
        transfer(climb);
        move(climb, 0, -1);
        assert(climb.State().row == 3);
        climbTo(climb, 5);
        transfer(climb);
        move(climb);
        assert(climb.State().row == 6 && climb.State().looseSeconds > 0);
        climb.Tick(3.5);
        assert(climb.State().phase == ClimbPhase::Arrested && climb.Recover());
        assert(climb.State().row == 5);
        move(climb);
        move(climb);
        assert(climb.State().row == 7 && climb.State().phase == ClimbPhase::Complete);
        assert(climb.State().message == "SECTION COMPLETE / Fixture exit reached.");

        climb.Restart(AttemptCondition::Rockfall);
        climbTo(climb, 3);
        assert(climb.State().hazard == HazardKind::Rockfall && climb.State().rockfallOriginRow == 3);
        climb.Restart(AttemptCondition::Insects);
        climbTo(climb, 6);
        assert(climb.State().hazard == HazardKind::None && climb.State().falls == 0);
    }
    {
        ClimbSimulation climb;
        assert(climb.SetCourse(pandilloProfileFixture()));
        move(climb);
        assert(climb.ToggleClip(1));
        const ClimbState before = climb.State();
        assert(!climb.SetCourse(CourseProfile{}));
        auto invalid = pandilloProfileFixture();
        invalid.anchors = {1, 2, 7};
        assert(!climb.SetCourse(invalid));
        invalid.anchors = {0, 4, 2, 7};
        assert(!climb.SetCourse(invalid));
        invalid = pandilloProfileFixture();
        invalid.windPoint = 8;
        assert(!climb.SetCourse(invalid));
        invalid.windPoint = -2;
        assert(!climb.SetCourse(invalid));
        invalid = pandilloProfileFixture();
        invalid.insectPoint = 6; // A standing encounter on a failing hold is unsound.
        assert(!climb.SetCourse(invalid));
        invalid = pandilloProfileFixture();
        invalid.holds[2].position.z = std::numeric_limits<double>::quiet_NaN();
        assert(!climb.SetCourse(invalid));
        invalid = pandilloProfileFixture();
        invalid.holds[3].kind = HoldKind::Missing; // The current gap gesture requires a vertical reach.
        assert(!climb.SetCourse(invalid));
        assert(climb.State().row == before.row && climb.State().clips == before.clips);
        assert(climb.State().message == before.message && climb.State().elapsed == before.elapsed);
        assert(climb.FinishPoint() == 7 && climb.GetHold(3)->kind == HoldKind::Rock);
    }
    {
        ClimbSimulation climb;
        const auto original = *climb.GetHold(Course::FirstMissingRow);
        assert(climb.SetHoldDepth(Course::FirstMissingRow, 36.5));
        assert(climb.GetHold(Course::FirstMissingRow)->position.x == 36.5);
        assert(climb.GetHold(Course::FirstMissingRow)->position.y == original.position.y);
        assert(climb.GetHold(Course::FirstMissingRow)->kind == HoldKind::Missing);
        assert(!climb.SetHoldDepth(-1, 0));
        assert(!climb.SetHoldDepth(Course::LastRow + 1, 0));
        assert(!climb.SetHoldDepth(0, std::numeric_limits<double>::quiet_NaN()));
        assert(!climb.SetHoldDepth(0, 10001));
        climb.Restart();
        assert(climb.GetHold(Course::FirstMissingRow)->position.x == 36.5);
    }
    {
        ClimbSimulation climb;
        assert(climb.Route().size() == Course::LastRow + 1);
        assert(climb.GetHold(-1) == nullptr);
        assert(climb.GetHold(Course::LastRow + 1) == nullptr);
        assert(climb.GetHold(Course::FirstMissingRow)->kind == HoldKind::Missing);
        assert(climb.GetHold(Course::LooseRow)->kind == HoldKind::Loose);
        const auto spacing = [&climb](int first, int second) {
            const auto& from = climb.GetHold(first)->position;
            const auto& to = climb.GetHold(second)->position;
            return std::hypot(to.y - from.y, to.z - from.z);
        };
        int missing = 0, loose = 0, rock = 0;
        std::set<double> heights;
        for (const Hold& hold : climb.Route()) {
            assert(&hold == climb.GetHold(hold.row));
            if (hold.kind == HoldKind::Safe || hold.kind == HoldKind::Loose)
                assert(heights.insert(hold.position.z).second);
            if (hold.row > 0) {
                const double interval = spacing(hold.row - 1, hold.row);
                assert(interval >= 45 && interval <= 110);
            }
            missing += hold.kind == HoldKind::Missing;
            loose += hold.kind == HoldKind::Loose;
            rock += hold.kind == HoldKind::Rock;
        }
        assert(missing == 1 && loose == 1 && rock == 6 && heights.size() == 22);
        assert(climb.GetHold(8)->kind == HoldKind::Rock && climb.GetHold(16)->kind == HoldKind::Rock);
        assert(spacing(7, 9) > 130 && spacing(7, 9) < 145);
        assert(spacing(15, 17) > 130 && spacing(15, 17) < 145);
        assert(spacing(24, 25) > spacing(25, 26) + 20);
        assert(spacing(26, 27) > spacing(27, 28) + 12);
        for (int point : Course::AnchorPoints) assert(climb.GetHold(point)->kind == HoldKind::Safe);
        const auto& crest = climb.GetHold(Course::LastRow)->position;
        const auto& traverseStart = climb.GetHold(TraverseStart)->position;
        const auto& traverseEnd = climb.GetHold(TraverseEnd)->position;
        assert(crest.z == 1560 && traverseStart.z == 613);
        assert(traverseStart.y - traverseEnd.y > 200 && traverseEnd.z < traverseStart.z);
        assert(!climb.ToggleClip(-1));
        assert(!climb.ToggleClip(2));
        assert(!climb.Step(2, 0));
        assert(!climb.Step(1, -1));
        assert(!climb.Step(std::numeric_limits<int>::min(), 0));
        assert(!climb.Step(0, std::numeric_limits<int>::max()));
        climb.Tick(std::numeric_limits<double>::quiet_NaN());
        climb.Tick(-1);
        assert(climb.State().elapsed == 0);
    }
    {
        ClimbSimulation climb;
        climbTo(climb, TraverseStart);
        assert(climb.AtAnchor() && climb.NextDirection(1).lateral == -1);
        assert(climb.NextDirection(-1).vertical == -1);
        climb.Tick(0.4);
        assert(!climb.Step(1, 0) && climb.State().falls == 0); // Up is no longer the next hold.
        assert(!climb.Step(0, -1) && climb.State().clipTargetSegment == 2);
        assert(climb.ToggleClip(0) && climb.ToggleClip(0));
        assert(!climb.Step(0, -1)); // The second clip still carries the old stop.
        assert(climb.ToggleClip(1) && climb.ToggleClip(1));
        move(climb, 0, -1);
        assert(climb.State().row == TraverseStart + 1 && climb.NextDirection(-1).lateral == 1);
        move(climb, 0, 1);
        assert(climb.State().row == TraverseStart);
        climbTo(climb, TraverseEnd);
        climb.Tick(0.4);
        assert(!climb.Step(1, 0));
        transfer(climb);
        move(climb);
        move(climb, -1);
        climb.Tick(0.4);
        assert(!climb.Step(0, 1) && climb.State().clipTargetSegment == 2);
        transfer(climb);
        move(climb, 0, 1);
        assert(climb.State().row == TraverseEnd - 1);
        climb.ForceFall();
        climb.Tick(1);
        assert(climb.State().phase == ClimbPhase::Arrested);
        assert(climb.State().fallDistance == climb.GetHold(TraverseEnd - 1)->position.z
            - climb.GetHold(TraverseEnd)->position.z + Course::ArrestBelowAnchor);
    }
    {
        ClimbSimulation climb;
        for (int row = 1; row <= FirstAnchor; ++row)
            move(climb);
        climb.Tick(0.3);
        assert(!climb.Step(1, 0));
        assert(climb.State().row == FirstAnchor);
        assert(climb.ToggleClip(0));
        assert(climb.AttachedCount() == 1);
        assert(climb.ToggleClip(0));
        assert(climb.State().clips[0] == 1);
        assert(!climb.Step(1, 0));
        assert(climb.ToggleClip(1));
        assert(climb.ToggleClip(1));
        assert(climb.Step(1, 0));
        move(climb, -1, 0);
        climb.Tick(0.3);
        assert(!climb.Step(-1, 0));
        transfer(climb);
        assert(climb.Step(-1, 0));
        assert(climb.State().row == FirstAnchor - 1);
    }
    {
        ClimbSimulation climb;
        climbTo(climb, FirstAnchor);
        assert(!climb.CanCommitClip(0, 1)); // An attached clip must first detach.
        assert(!climb.CommitClip(-1, -1) && !climb.CommitClip(2, -1));
        assert(climb.CanCommitClip(1, -1) && climb.CommitClip(1, -1));
        assert(climb.CanCommitClip(1, 0) && climb.CanCommitClip(1, 1));
        assert(climb.CommitClip(1, 1));
        assert(climb.CanCommitClip(0, -1));
        assert(climb.State().clips[0] == 0 && climb.AttachedCount() == 2);
        climb.Tick(0.4);
        assert(!climb.Step(1, 0)); // A queued detach still leaves the old cable stop live.
        assert(climb.CommitClip(0, -1));
        const int recordedSegment = climb.State().clipTargetSegment;
        assert(recordedSegment == 1 && climb.CanCommitClip(0, recordedSegment));
        assert(!climb.Step(-1, 0) && climb.State().clipTargetSegment == 0);
        assert(climb.CommitClip(0, recordedSegment));
        assert(climb.State().clips[0] == 1 && climb.State().clipTargetSegment == 0);
        assert(climb.AttachedCount() == 2);
    }
    {
        ClimbSimulation climb;
        climbTo(climb, FirstAnchor);
        assert(climb.CommitClip(0, -1) && climb.CommitClip(1, -1));
        assert(climb.CanCommitClip(0, 0)); // The old span is still reachable from the stop.
        move(climb);
        const auto before = climb.State();
        assert(!climb.CanCommitClip(0, 0) && !climb.CommitClip(0, 0));
        assert(!climb.CommitClip(0, -1) && !climb.CommitClip(0, -2));
        assert(!climb.CommitClip(0, std::numeric_limits<int>::max()));
        assert(climb.State().clips == before.clips && climb.State().message == before.message);
        assert(climb.State().clipTargetSegment == before.clipTargetSegment && climb.State().row == before.row);
        assert(climb.ToggleClip(0) && climb.State().clips[0] == 1);
    }
    {
        ClimbSimulation ready;
        climbTo(ready, FirstAnchor);
        assert(ready.CommitClip(0, -1) && ready.CommitClip(1, -1));
        assert(ready.CanCommitClip(0, 1) && ready.AttachedCount() == 0);
        auto beforeContact = ready;
        beforeContact.ForceFall();
        const auto falling = beforeContact.State();
        assert(!beforeContact.CanCommitClip(0, 1) && !beforeContact.CommitClip(0, 1));
        assert(beforeContact.State().clips == falling.clips && beforeContact.State().message == falling.message);
        beforeContact.Tick(2);
        assert(beforeContact.State().phase == ClimbPhase::Dead);

        assert(ready.CommitClip(0, 1));
        assert(ready.CanCommitClip(0, -1));
        auto afterRelease = ready;
        assert(afterRelease.CommitClip(0, -1));
        afterRelease.ForceFall();
        afterRelease.Tick(2);
        assert(afterRelease.State().phase == ClimbPhase::Dead);

        ready.ForceFall(); // The queued release has not taken effect.
        assert(!ready.CanCommitClip(0, -1) && !ready.CommitClip(0, -1));
        assert(ready.AttachedCount() == 1);
        ready.Tick(2);
        assert(ready.State().phase == ClimbPhase::Arrested);
        assert(!ready.CommitClip(0, -1));
    }
    {
        ClimbSimulation climb;
        auto clipped = climb;
        climb.ToggleClip(0);
        climb.ToggleClip(1);
        assert(climb.AttachedCount() == 0);
        climb.Tick(20);
        assert(climb.State().phase == ClimbPhase::Climbing && climb.State().falls == 0);
        for (int row = 1; row <= FirstAnchor; ++row) {
            move(climb);
            move(clipped);
            assert(climb.State().stamina == clipped.State().stamina);
        }
        move(climb); // Unattached gear no longer has an anchor to stop it.
        assert(climb.State().row == Course::FirstMissingRow - 1 && climb.State().falls == 0);
        climb.Tick(0.3);
        assert(!climb.Step(1, 0)); // Reaching for the missing staple is the fall trigger.
        assert(climb.State().phase == ClimbPhase::Falling);
        assert(!climb.ToggleClip(0)); // A late click cannot retroactively catch a fatal fall.
        assert(!climb.Recover());
        climb.Tick(2);
        assert(climb.State().phase == ClimbPhase::Dead);
        assert(!climb.Step(1, 0));
        climb.Restart();
        assert(climb.State().row == 0 && climb.AttachedCount() == 2);
        assert(climb.State().falls == 0 && climb.State().stamina == 100);
    }
    {
        ClimbSimulation climb;
        move(climb);
        climb.ToggleClip(0);
        climb.ForceFall();
        climb.Tick(2);
        assert(climb.State().phase == ClimbPhase::Arrested);
        assert(climb.State().fallDistance == climb.GetHold(1)->position.z + Course::ArrestBelowAnchor);
        assert(climb.Recover());
        assert(climb.State().phase == ClimbPhase::Climbing);
        assert(climb.State().row == 1 && climb.State().fallDistance == 0);
        assert(climb.AttachedCount() == 1);
    }
    {
        ClimbSimulation climb;
        for (int row = 1; row <= FirstAnchor; ++row)
            move(climb);
        transfer(climb);
        move(climb); // Sound row between the anchor and the missing rung.
        assert(climb.State().row == Course::FirstMissingRow - 1);
        assert(climb.ToggleClip(0));
        assert(climb.ToggleClip(1));
        climb.Tick(0.4);
        assert(!climb.Step(1, 0)); // Missing rung starts an unprotected fall.
        climb.Tick(0.4);
        const double impactDistance = 60; // Terrain trace intersects before this frame's final position.
        assert(climb.State().fallDistance > impactDistance && climb.State().fallDistance < 260);
        assert(climb.State().phase == ClimbPhase::Falling);
        climb.ReportGroundImpact(impactDistance);
        assert(climb.State().phase == ClimbPhase::Dead);
        assert(climb.State().message.find("FATAL IMPACT") != std::string::npos);
        assert(climb.State().falls == 1 && climb.AttachedCount() == 0);
        assert(climb.State().fallDistance == impactDistance);
        assert(!climb.Recover() && !climb.ToggleClip(0));
        const double elapsed = climb.State().elapsed;
        const std::string message = climb.State().message;
        climb.ReportGroundImpact(999);
        climb.Tick(2);
        assert(climb.State().phase == ClimbPhase::Dead);
        assert(climb.State().elapsed == elapsed && climb.State().message == message);
        climb.Restart();
        assert(climb.State().phase == ClimbPhase::Climbing && climb.State().fallDistance == 0);
    }
    {
        ClimbSimulation climb;
        const std::string initialMessage = climb.State().message;
        climb.ReportGroundImpact(123);
        assert(climb.State().phase == ClimbPhase::Climbing && climb.State().falls == 0);
        assert(climb.State().message == initialMessage && climb.State().stamina == 100);
        for (int row = 1; row <= FirstAnchor; ++row)
            move(climb);
        assert(climb.ToggleClip(0)); // One properly attached clip still protects the fall.
        climb.ForceFall();
        climb.Tick(0.3);
        const double impactDistance = 22.5;
        const double stamina = climb.State().stamina;
        assert(climb.State().fallDistance > impactDistance && climb.State().fallDistance < 260);
        assert(climb.State().phase == ClimbPhase::Falling);
        climb.ReportGroundImpact(impactDistance);
        assert(climb.State().phase == ClimbPhase::Arrested);
        assert(climb.State().fallDistance == impactDistance); // Do not snap through terrain to cable stop.
        assert(climb.State().stamina == stamina - 20 && climb.State().falls == 1);
        assert(climb.AttachedCount() == 1);
        const std::string message = climb.State().message;
        climb.ReportGroundImpact(999);
        climb.Tick(1);
        assert(climb.State().stamina == stamina - 20 && climb.State().message == message);
        assert(climb.State().fallDistance == impactDistance);
        assert(climb.Recover());
        assert(climb.State().phase == ClimbPhase::Climbing && climb.State().row == FirstAnchor);
        assert(climb.State().fallDistance == 0 && climb.AttachedCount() == 1);
    }
    {
        ClimbSimulation climb;
        assert(climb.ToggleClip(0) && climb.ToggleClip(1));
        climb.ForceFall();
        climb.Tick(2.25, true);
        assert(climb.State().phase == ClimbPhase::Falling && climb.State().fallDistance > 2000);
        climb.ReportGroundImpact(2173.0);
        assert(climb.State().phase == ClimbPhase::Dead && climb.State().fallDistance == 2173.0);
        assert(climb.State().message.find("FATAL IMPACT") == 0);
    }
    {
        ClimbSimulation climb;
        climb.ForceFall();
        climb.Tick(0.1);
        const double distance = climb.State().fallDistance;
        const double stamina = climb.State().stamina;
        const std::string message = climb.State().message;
        for (const double invalid : {std::numeric_limits<double>::quiet_NaN(),
                                     std::numeric_limits<double>::infinity(),
                                     -std::numeric_limits<double>::infinity()}) {
            climb.ReportGroundImpact(invalid);
            assert(climb.State().phase == ClimbPhase::Falling);
            assert(climb.State().fallDistance == distance && climb.State().stamina == stamina);
            assert(climb.State().message == message);
        }
        climb.ReportGroundImpact(-0.25); // A contact slightly above the starting foot position.
        assert(climb.State().phase == ClimbPhase::Arrested && climb.State().fallDistance == 0);
        assert(climb.Recover());
    }
    {
        ClimbSimulation beforeTransfer, duringTransfer;
        for (int row = 1; row <= FirstAnchor; ++row) {
            move(beforeTransfer);
            move(duringTransfer);
        }
        beforeTransfer.ForceFall();
        beforeTransfer.Tick(2);
        assert(beforeTransfer.State().phase == ClimbPhase::Arrested);
        assert(beforeTransfer.State().fallDistance == beforeTransfer.GetHold(FirstAnchor)->position.z + Course::ArrestBelowAnchor);
        assert(duringTransfer.ToggleClip(0));
        assert(duringTransfer.ToggleClip(0));
        assert(duringTransfer.State().clips[0] == 1);
        assert(duringTransfer.State().clips[1] == 0);
        duringTransfer.ForceFall();
        duringTransfer.Tick(2);
        assert(duringTransfer.State().phase == ClimbPhase::Arrested);
        assert(duringTransfer.State().fallDistance == Course::ArrestBelowAnchor);
        assert(!duringTransfer.ToggleClip(0));
        assert(duringTransfer.Recover());
        duringTransfer.Tick(0.4);
        assert(!duringTransfer.Step(1, 0)); // Recovery retains the old second clip's cable stop.
        assert(duringTransfer.ToggleClip(1));
        assert(duringTransfer.ToggleClip(1));
        assert(duringTransfer.Step(1, 0));
    }
    {
        ClimbSimulation climb;
        for (int row = 1; row <= FirstAnchor; ++row)
            move(climb);
        transfer(climb);
        move(climb);
        assert(climb.State().row == Course::FirstMissingRow - 1);
        climb.Tick(0.3);
        assert(!climb.Step(1, 0)); // Reaching straight into the missing staple falls.
        climb.Tick(2);
        assert(climb.State().phase == ClimbPhase::Arrested);
        assert(climb.Recover());
        assert(climb.GapLeanDirection(1) == 1);
        reachGap(climb, 1);
        assert(climb.State().row == Course::FirstMissingRow + 1);
        assert(climb.State().lean == 0 && climb.GapLeanDirection(-1) == -1);
        reachGap(climb, -1);
        assert(climb.State().row == Course::FirstMissingRow - 1);
    }
    {
        ClimbSimulation climb;
        climbTo(climb, Course::LooseRow - 1);
        transfer(climb);
        move(climb);
        assert(climb.State().looseSeconds > 0);
        const double looseSeconds = climb.State().looseSeconds;
        assert(climb.Step(0, -1));
        assert(climb.State().looseSeconds == looseSeconds && climb.State().row == Course::LooseRow);
        climb.Tick(2);
        assert(climb.State().phase == ClimbPhase::Falling || climb.State().phase == ClimbPhase::Arrested);
        climb.Tick(2);
        assert(climb.Recover());
        assert(climb.State().row == Course::LooseRow - 1);
        move(climb);
        move(climb); // Escape the loose rung before failure.
        climb.Tick(2);
        assert(climb.State().phase == ClimbPhase::Climbing);
    }
    {
        ClimbSimulation climb;
        climb.Restart(AttemptCondition::Wind);
        climbTo(climb, Course::WindRow);
        assert(climb.State().hazard == HazardKind::Wind);
        climb.Tick(3.3);
        climb.Tick(2);
        assert(climb.State().phase == ClimbPhase::Arrested);
        assert(climb.Recover());
        climb.Restart(AttemptCondition::Wind);
        climbTo(climb, Course::WindRow);
        assert(climb.Brace());
        climb.Tick(3.3);
        assert(climb.State().phase == ClimbPhase::Climbing);
        assert(climb.State().hazard == HazardKind::None);
        assert(!climb.State().braced);
    }
    {
        ClimbSimulation climb;
        climb.Restart(AttemptCondition::Rockfall);
        climbTo(climb, Course::RockfallRow);
        assert(climb.State().hazard == HazardKind::Rockfall);
        climb.Brace();
        climb.Tick(3.1);
        climb.Tick(2);
        assert(climb.State().phase == ClimbPhase::Arrested);
        climb.Restart(AttemptCondition::Rockfall);
        climbTo(climb, Course::RockfallRow);
        assert(climb.IsInRockfallPath());
        move(climb, 0, 1);
        assert(!climb.IsInRockfallPath() && climb.State().row == Course::RockfallRow);
        climb.Tick(3.1);
        assert(climb.State().phase == ClimbPhase::Climbing);
        assert(climb.State().hazard == HazardKind::None);
    }
    {
        ClimbSimulation climb;
        climb.Restart(AttemptCondition::Insects);
        climbTo(climb, Course::InsectRow);
        assert(climb.State().hazard == HazardKind::Insects && climb.State().hazardSeconds == 4);
        assert(climb.Brace());
        assert(climb.State().message.find("FACE TUCKED") == 0);
        while (climb.State().hazard != HazardKind::None) climb.Tick(1.0 / 60);
        assert(climb.State().phase == ClimbPhase::Climbing && climb.State().falls == 0);
        assert(climb.State().stamina == 100 && !climb.State().braced);
        assert(climb.State().message.find("INSECTS PASSED /") == 0);
        move(climb, -1);
        move(climb);
        assert(climb.State().hazard == HazardKind::None); // Crossing the trigger again does not retrigger it.
        climb.Restart(AttemptCondition::Insects);
        assert(climb.State().hazard == HazardKind::None && !climb.State().braced);
        climbTo(climb, Course::InsectRow);
        assert(climb.State().hazard == HazardKind::Insects);
        assert(climb.Brace());
        move(climb, 0, -1); // Movement cancels the tucked-face defense.
        assert(!climb.State().braced && climb.State().hazard == HazardKind::Insects);
        while (climb.State().hazard != HazardKind::None) climb.Tick(1.0 / 60);
        assert(std::abs(climb.State().stamina - 85) < 1e-9);
        assert(climb.State().falls == 0 && climb.State().phase == ClimbPhase::Climbing);
        assert(climb.State().message.find("INSECTS PASSED /") == 0);
        move(climb, 0, 1);
        assert(climb.State().hazard == HazardKind::None);
    }
    {
        ClimbSimulation climb;
        climb.Restart(AttemptCondition::Tremor);
        climbTo(climb, Course::TremorRow);
        assert(climb.State().hazard == HazardKind::Tremor && climb.TremorStrength() == 0);
        climb.Tick(1.65);
        assert(climb.TremorStrength() > 0.6 && climb.State().stamina < 95);
        climb.Tick(1.05);
        assert(climb.TremorStrength() == 0 && climb.State().phase == ClimbPhase::Climbing);
        assert(climb.Brace());
        climb.Tick(1.3);
        assert(climb.TremorStrength() > 0.95 && climb.State().braced && climb.State().falls == 0);
        climb.Tick(1.6);
        assert(climb.State().hazard == HazardKind::None && !climb.State().braced && climb.State().falls == 0);
        move(climb, -1);
        move(climb);
        assert(climb.State().hazard == HazardKind::None);

        for (bool protectedFall : {false, true}) {
            climb.Restart(AttemptCondition::Tremor);
            climbTo(climb, Course::TremorRow);
            if (!protectedFall) {
                assert(climb.ToggleClip(0) && climb.ToggleClip(1));
                assert(climb.AttachedCount() == 0 && climb.State().phase == ClimbPhase::Climbing);
            }
            climb.Tick(Course::TremorSeconds + 3.0);
            assert(climb.State().phase == (protectedFall ? ClimbPhase::Arrested : ClimbPhase::Dead));
            assert(climb.State().falls == 1 && climb.State().hazard == HazardKind::None);
        }
    }
    {
        std::array<int, 6> conditions{};
        for (std::uint32_t roll = 0; roll < 200; ++roll)
            ++conditions[static_cast<int>(Course::SelectCondition(roll))];
        assert((conditions == std::array<int, 6>{140, 15, 13, 15, 15, 2}));

        for (const AttemptCondition condition : {AttemptCondition::Calm, AttemptCondition::Wind,
                AttemptCondition::Rockfall, AttemptCondition::Insects, AttemptCondition::Wet, AttemptCondition::Tremor}) {
            ClimbSimulation climb;
            climb.Restart(condition);
            assert(climb.State().condition == condition);
            climbTo(climb, Course::WindRow);
            assert(climb.State().hazard == (condition == AttemptCondition::Wind ? HazardKind::Wind : HazardKind::None));
            climbTo(climb, Course::RockfallRow);
            assert(climb.State().hazard == (condition == AttemptCondition::Rockfall ? HazardKind::Rockfall : HazardKind::None));
            climbTo(climb, Course::InsectRow);
            assert(climb.State().hazard == (condition == AttemptCondition::Insects ? HazardKind::Insects : HazardKind::None));
            climbTo(climb, Course::LastRow);
            assert(climb.State().phase == ClimbPhase::Complete && climb.State().falls == 0);
        }
    }
    {
        ClimbSimulation climb;
        climb.Restart(AttemptCondition::Insects);
        climbTo(climb, Course::InsectRow);
        climb.ForceFall();
        assert(climb.State().hazard == HazardKind::None && climb.State().hazardSeconds == 0);
        climb.Tick(2);
        assert(climb.Recover());
        transfer(climb);
        move(climb);
        assert(climb.State().hazard == HazardKind::None); // An interrupted encounter also stays consumed.
        climb.Restart(AttemptCondition::Insects);
        climbTo(climb, Course::InsectRow);
        transfer(climb);
        for (int row = Course::InsectRow + 1; row <= Course::LastRow; ++row) {
            climb.Tick(0.241);
            assert(climb.Step(1, 0));
        }
        assert(climb.State().phase == ClimbPhase::Complete);
        assert(climb.State().hazard == HazardKind::None && climb.State().hazardSeconds == 0);
    }
    {
        ClimbSimulation climb;
        climb.Restart(AttemptCondition::Insects);
        climbTo(climb, Course::InsectRow - 1);
        // Arrive tired and keep climbing/descending during the swarm.
        while (climb.State().stamina > 55 || climb.State().row != Course::InsectRow - 1) {
            climb.Tick(0.241);
            assert(climb.Step(climb.State().row == Course::InsectRow - 1 ? -1 : 1, 0));
        }
        climb.Tick(0.241);
        assert(climb.Step(1, 0));
        for (int step = 0; step < 16; ++step) {
            climb.Tick(0.241);
            assert(climb.Step(step % 2 == 0 ? -1 : 1, 0));
        }
        while (climb.State().hazard != HazardKind::None) climb.Tick(1.0 / 60);
        assert(climb.State().stamina == 0);
        assert(climb.State().phase == ClimbPhase::Climbing && climb.State().falls == 0);
        climb.Tick(0.1);
        assert(!climb.Step(-1, 0));
        assert(climb.State().phase == ClimbPhase::Falling); // A subsequent exhausted move retains its normal consequence.
    }
    {
        // The same deliberate long reach succeeds on dry rock with this grip.
        // Wet rock needs a rest first. Unclipped resting is safe in both conditions.
        for (AttemptCondition condition : {AttemptCondition::Calm, AttemptCondition::Wet}) {
            ClimbSimulation climb;
            climb.Restart(condition);
            tireAtBase(climb, 57);
            while (climb.State().row < Course::FirstMissingRow - 1) {
                if (climb.AtAnchor()) transfer(climb);
                climb.Tick(0.241);
                assert(climb.Step(1, 0));
            }
            assert(climb.State().stamina < Course::WetReachMinGrip && climb.State().stamina > 7);
            climb.Tick(0.241);
            assert(climb.Step(0, climb.GapLeanDirection(1)));
            if (condition == AttemptCondition::Wet) {
                assert(!climb.Step(1, 0));
                assert(climb.State().phase == ClimbPhase::Falling && climb.State().message.find("WET REACH /") == 0);
                climb.Tick(2);
                assert(climb.Recover());
                assert(climb.ToggleClip(0) && climb.ToggleClip(1));
                climb.Tick(3);
                assert(climb.State().phase == ClimbPhase::Climbing && climb.State().falls == 1);
                assert(climb.State().stamina >= Course::WetReachMinGrip);
                reachGap(climb, 1);
            } else {
                assert(climb.Step(1, 0));
                assert(climb.State().falls == 0);
            }
            assert(climb.State().row == Course::FirstMissingRow + 1);
        }
    }
    {
        ClimbSimulation climb;
        climb.Restart(AttemptCondition::Wet);
        constexpr int LongReachFrom = 21;
        climbTo(climb, LongReachFrom);
        assert(climb.GetHold(LongReachFrom + 1)->kind == HoldKind::Rock);
        assert(climb.GapLeanDirection(1) == 0 && climb.IsLongReachAhead(1));
        // Use real movement to deplete grip below the wet threshold before the natural hold.
        while (climb.State().stamina >= Course::WetReachMinGrip || climb.State().row != LongReachFrom) {
            climb.Tick(0.241);
            assert(climb.Step(climb.State().row == LongReachFrom ? -1 : 1, 0));
        }
        climb.Tick(0.241);
        assert(!climb.Step(1, 0) && climb.State().phase == ClimbPhase::Falling);
        climb.Tick(2);
        assert(climb.Recover());
        climb.Tick(3);
        move(climb);
        assert(climb.State().row == LongReachFrom + 1);
    }
    {
        ClimbSimulation climb;
        assert(climb.Step(1, 0));
        assert(climb.State().stamina == 96.5);
        climb.Tick(20);
        assert(climb.Step(-1, 0));
        assert(climb.State().stamina == 98.5);
        climb.Tick(20);
        assert(climb.Step(0, 1));
        assert(climb.State().stamina == 100 && climb.State().row == 0 && climb.State().lean == 1);
        assert(climb.Step(0, 1) && climb.State().lean == 0);
    }
    {
        ClimbSimulation climb;
        move(climb);
        assert(climb.State().stamina < 100);
        climb.Tick(20);
        assert(climb.State().stamina == 100);
        for (int step = 0; step < 80 && climb.State().phase == ClimbPhase::Climbing; ++step) {
            climb.Tick(0.241);
            climb.Step(climb.State().row == 0 ? 1 : -1, 0);
        }
        assert(climb.State().phase == ClimbPhase::Falling);
    }
    {
        ClimbSimulation climb;
        const int transfers = climbTo(climb, ClimbSimulation::LastRow);
        assert(transfers == 5);
        assert(climb.State().clips[0] == 5 && climb.State().clips[1] == 5);
        assert(climb.GetHold(climb.State().row)->position.z == 1560);
        assert(climb.State().phase == ClimbPhase::Complete);
        assert(climb.State().falls == 0);
        const double finishTime = climb.State().elapsed;
        climb.Tick(10);
        assert(climb.State().elapsed == finishTime);
        assert(!climb.ToggleClip(0));
        assert(!climb.Recover());
        const std::string message = climb.State().message;
        climb.ReportGroundImpact(100);
        assert(climb.State().phase == ClimbPhase::Complete && climb.State().message == message);
    }
    {
        ClimbSimulation smallFrames, largeFrames;
        smallFrames.ForceFall();
        largeFrames.ForceFall();
        for (int i = 0; i < 120; ++i)
            smallFrames.Tick(1.0 / 60.0);
        largeFrames.Tick(2);
        assert(smallFrames.State().phase == largeFrames.State().phase);
        assert(std::abs(smallFrames.State().fallDistance - largeFrames.State().fallDistance) < 0.001);
    }
    {
        ClimbSimulation smallFrames, halfSecondFrames;
        smallFrames.Restart(AttemptCondition::Wind);
        halfSecondFrames.Restart(AttemptCondition::Wind);
        climbTo(smallFrames, Course::WindRow);
        climbTo(halfSecondFrames, Course::WindRow);
        for (int i = 0; i < 240; ++i)
            smallFrames.Tick(1.0 / 60.0);
        for (int i = 0; i < 8; ++i)
            halfSecondFrames.Tick(0.5);
        assert(smallFrames.State().phase == halfSecondFrames.State().phase);
        assert(smallFrames.State().falls == halfSecondFrames.State().falls);
        assert(std::abs(smallFrames.State().fallDistance - halfSecondFrames.State().fallDistance) < 0.001);
        assert(std::abs(smallFrames.State().stamina - halfSecondFrames.State().stamina) < 0.001);
        assert(std::abs(smallFrames.State().elapsed - halfSecondFrames.State().elapsed) < 0.001);
    }
    {
        const auto profile = pandillo::MakeProfile();
        assert(profile.holds.front().position.z < profile.holds[pandillo::LedgeStart].position.z);
        assert(profile.holds[pandillo::LedgeStart].position.y - profile.holds[pandillo::SecondWallStart].position.y > 500);
        assert(profile.holds[pandillo::Crest].position.z - profile.holds.back().position.z > 350);
        for (const auto condition : {AttemptCondition::Calm, AttemptCondition::Wind, AttemptCondition::Rockfall,
                 AttemptCondition::Insects, AttemptCondition::Wet, AttemptCondition::Tremor}) {
            ClimbSimulation climb;
            assert(climb.SetCourse(profile));
            climb.Restart(condition);
            assert(climbTo(climb, climb.FinishPoint()) == static_cast<int>(profile.anchors.size()) - 2);
            assert(climb.State().phase == ClimbPhase::Complete && climb.State().falls == 0 && climb.AttachedCount() == 2);
        }
    }
    {
        const auto profile = sorrosal::MakeProfile();
        assert(sorrosal::IsLadder(sorrosal::LadderMiddle));
        assert(sorrosal::IsTunnel(sorrosal::TunnelMiddle));
        assert(sorrosal::IsBridge(sorrosal::BridgeMiddle));
        assert(sorrosal::LadderLast < sorrosal::TunnelFirst && sorrosal::TunnelLast < sorrosal::BridgeFirst);
        for (const auto condition : {AttemptCondition::Calm, AttemptCondition::Wind, AttemptCondition::Rockfall,
                 AttemptCondition::Insects, AttemptCondition::Wet, AttemptCondition::Tremor}) {
            ClimbSimulation climb;
            assert(climb.SetCourse(profile));
            climb.Restart(condition);
            // Allow the climber to rest on a sound hold before a longer reach.
            int transfers = 0;
            for (int row = 1; row <= climb.FinishPoint(); ++row) {
                if (condition == AttemptCondition::Wet && climb.IsLongReachAhead(1) && climb.State().stamina < 50)
                    climb.Tick(3.0);
                transfers += climbTo(climb, row);
            }
            assert(transfers == static_cast<int>(profile.anchors.size()) - 2);
            assert(climb.State().phase == ClimbPhase::Complete && climb.State().falls == 0 && climb.AttachedCount() == 2);
        }
    }
    {
        const auto profile = valdeon::MakeProfile();
        assert(std::abs(valdeon::BridgeLength(0) - 3500) < 16);
        assert(std::abs(valdeon::BridgeLength(1) - 3000) < 16);
        assert(profile.holds[valdeon::OverhangRow()].gripLoad > 1.55);
        for (const auto condition : {AttemptCondition::Calm, AttemptCondition::Wind, AttemptCondition::Rockfall,
                 AttemptCondition::Insects, AttemptCondition::Wet, AttemptCondition::Tremor}) {
            ClimbSimulation climb;
            assert(climb.SetCourse(profile));
            climb.Restart(condition);
            int transfers = 0;
            while (climb.State().row < climb.FinishPoint()) {
                const int row = climb.State().row;
                const bool recoveryStance = profile.holds[row].gripLoad < 1.15;
                const bool preciseReach = condition == AttemptCondition::Wet && climb.IsLongReachAhead(1);
                const bool overhangAhead = profile.holds[row + 1].gripLoad > 1.38;
                if (recoveryStance && (climb.State().stamina < 48
                    || ((preciseReach || overhangAhead) && climb.State().stamina < 92)))
                    climb.Tick(10);
                transfers += climbTo(climb, row + 1);
            }
            assert(transfers == static_cast<int>(profile.anchors.size()) - 2);
            assert(climb.State().phase == ClimbPhase::Complete && climb.State().falls == 0 && climb.AttachedCount() == 2);
        }
    }
    {
        ClimbSimulation climb;
        assert(climb.SetCourse(valdeon::MakeProfile()));
        climb.Restart(AttemptCondition::Wet);
        const int middle = valdeon::BridgeMiddle(0);
        climbTo(climb, middle);
        assert(climb.IsWalking(middle) && climb.GetHold(middle)->narrowFooting);
        assert(climb.Step(0, 1));
        climb.Tick(0.4);
        assert(!climb.Step(1, 0) && climb.State().phase == ClimbPhase::Falling);
        climb.Tick(2);
        assert(climb.State().phase == ClimbPhase::Arrested && climb.State().fallDistance > 25 && climb.State().fallDistance < 130);
        assert(climb.Recover());
        assert(climb.ToggleClip(0) && climb.ToggleClip(1) && climb.AttachedCount() == 0);
        climb.Tick(1);
        assert(climb.State().phase == ClimbPhase::Climbing);
        move(climb);
        assert(climb.State().row == middle + 1 && climb.State().falls == 1);
        assert(climb.Step(0, -1));
        climb.Tick(0.4);
        assert(!climb.Step(1, 0) && climb.State().phase == ClimbPhase::Falling);
        climb.Tick(4);
        assert(climb.State().phase == ClimbPhase::Dead && climb.State().falls == 2);
    }
    {
        const auto profile = socueva::MakeProfile();
        assert(socueva::ForkRow() < socueva::OverhangRow() && socueva::OverhangRow() < socueva::TraverseRow());
        assert(socueva::IsWalking(socueva::MeadowRow()) && !socueva::IsWalking(socueva::SecondWallRow()));
        assert(socueva::Direction(socueva::RightExitRow(), socueva::RightExitRow() + 1).lateral == 1);
        assert(socueva::IsWalking(socueva::UpperSlopeRow()) && !socueva::IsWalking(socueva::FinalWallRow()));
        assert(socueva::IsWalking(socueva::FinishRow()) && profile.holds[socueva::OverhangRow()].gripLoad > 1.65);
        for (const auto condition : {AttemptCondition::Calm, AttemptCondition::Wind, AttemptCondition::Rockfall,
                 AttemptCondition::Insects, AttemptCondition::Wet, AttemptCondition::Tremor}) {
            ClimbSimulation climb;
            assert(climb.SetCourse(profile));
            climb.Restart(condition);
            int transfers = 0;
            while (climb.State().row < climb.FinishPoint()) {
                const int row = climb.State().row;
                const bool preciseReach = condition == AttemptCondition::Wet && climb.IsLongReachAhead(1);
                const bool overhangAhead = profile.holds[row + 1].gripLoad > 1.53;
                if (climb.GripRecoveryRate() > 2.0 && (climb.State().stamina < 40
                    || ((preciseReach || overhangAhead) && climb.State().stamina < 96)))
                    climb.Tick(12);
                transfers += climbTo(climb, row + 1);
            }
            assert(transfers == static_cast<int>(profile.anchors.size()) - 2);
            assert(climb.State().phase == ClimbPhase::Complete && climb.State().falls == 0 && climb.AttachedCount() == 2);
        }
    }
    {
        namespace route = penarruscos;
        const auto profile = route::MakeProfile();
        assert(route::IsWalking(0) && route::IsWalking(route::FinishRow()));
        assert(profile.holds[route::OverhangRow()].gripLoad > 1.8);
        assert(profile.holds[route::UpperOverhangRow()].gripLoad > 1.8);
        assert(route::HasSplitFooting(route::EspatarradoRow()));
        assert(route::Direction(route::EspatarradoRow(), route::EspatarradoRow() + 1).lateral == -1);
        for (const auto condition : {AttemptCondition::Calm, AttemptCondition::Wind, AttemptCondition::Rockfall,
                 AttemptCondition::Insects, AttemptCondition::Wet, AttemptCondition::Tremor}) {
            ClimbSimulation climb;
            assert(climb.SetCourse(profile));
            climb.Restart(condition);
            int transfers = 0;
            while (climb.State().row < climb.FinishPoint()) {
                const int row = climb.State().row;
                const bool wetReach = condition == AttemptCondition::Wet && climb.IsLongReachAhead(1);
                bool overhangAhead = false;
                for (int next = row + 1; next <= std::min(row + 4, climb.FinishPoint()); ++next)
                    overhangAhead |= profile.holds[next].gripLoad > 1.53;
                if (climb.GripRecoveryRate() >= 4.0 && (climb.State().stamina < 40
                    || ((wetReach || overhangAhead) && climb.State().stamina < 96)))
                    climb.Tick(12.0);
                transfers += climbTo(climb, row + 1);
            }
            assert(transfers == static_cast<int>(profile.anchors.size()) - 2);
            assert(climb.State().phase == ClimbPhase::Complete && climb.State().falls == 0 && climb.AttachedCount() == 2);
        }
    }
    std::cout << "Climbing simulation: all six Northern Spain routes, clipping, falls, recovery, hazards, stamina and completion passed.\n";
}
