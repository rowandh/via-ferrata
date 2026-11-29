#include "FerrataHUD.h"

#include "FerrataPawn.h"
#include "FerrataProgress.h"
#include "FerrataSocuevaLayout.h"
#include "FerrataSorrosalLayout.h"
#include "CanvasItem.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"
#include "Engine/GameInstance.h"
#include "Fonts/FontMeasure.h"
#include "Fonts/CompositeFont.h"
#include "Framework/Application/SlateApplication.h"
#include "Misc/Paths.h"
#include "Rendering/SlateRenderer.h"

namespace
{
const FLinearColor Ink(0.018f, 0.033f, 0.043f, 0.94f);
const FLinearColor White(0.91f, 0.94f, 0.91f, 1);
const FLinearColor Muted(0.52f, 0.64f, 0.65f, 1);
const FLinearColor Amber(1.0f, 0.65f, 0.21f, 1);
const FLinearColor Cyan(0.28f, 0.88f, 0.82f, 1);
const FLinearColor Red(1.0f, 0.28f, 0.20f, 1);

FSlateFontInfo ScreenFont(UFont* Font, float Size, float Scale)
{
    FSlateFontInfo Info = Font->GetLegacySlateFontInfo();
    // Rasterize at the displayed size instead of enlarging the default glyph cache.
    Info.Size = FMath::Max(10, FMath::RoundToInt(Size * Scale * 0.75f));
    return Info;
}

const TCHAR* StatusLabel(EFerrataCourseStatus Status)
{
    switch (Status)
    {
        case EFerrataCourseStatus::Completed: return TEXT("COMPLETE / REPLAY");
        case EFerrataCourseStatus::Available: return TEXT("AVAILABLE");
        case EFerrataCourseStatus::Locked: return TEXT("LOCKED / PREREQUISITE");
        default: return TEXT("IN DEVELOPMENT");
    }
}

FString Clock(float Seconds)
{
    const int32 Whole = FMath::Max(0, FMath::FloorToInt(Seconds));
    return FString::Printf(TEXT("%02d:%02d"), Whole / 60, Whole % 60);
}

const TCHAR* MoveKey(vf::MoveDirection Direction)
{
    if (Direction.vertical) return Direction.vertical > 0 ? TEXT("W") : TEXT("S");
    return Direction.lateral < 0 ? TEXT("A") : TEXT("D");
}

}

void AFerrataHUD::Box(float X, float Y, float W, float H, FLinearColor Color)
{
    DrawRect(Color, Origin.X + X * UIScale, Origin.Y + Y * UIScale, W * UIScale, H * UIScale);
}

void AFerrataHUD::Line(float X1, float Y1, float X2, float Y2, FLinearColor Color, float Width)
{
    DrawLine(Origin.X + X1 * UIScale, Origin.Y + Y1 * UIScale,
             Origin.X + X2 * UIScale, Origin.Y + Y2 * UIScale, Color, Width * UIScale);
}

void AFerrataHUD::Label(const FString& Text, float X, float Y, float Size, FLinearColor Color, bool bCentered)
{
    const FSlateFontInfo Info = ScreenFont(Font, Size, UIScale);
    const FVector2D Measured = FSlateApplication::Get().GetRenderer()->GetFontMeasureService()->Measure(Text, Info);
    const float Left = Origin.X + X * UIScale - (bCentered ? Measured.X * 0.5f : 0);
    FCanvasTextItem Item(FVector2D(FMath::RoundToFloat(Left), FMath::RoundToFloat(Origin.Y + Y * UIScale)), FText::FromString(Text), Info, Color);
    Item.EnableShadow(FLinearColor(0, 0, 0, 0.55f), FVector2D(1, 1));
    Canvas->DrawItem(Item);
}

void AFerrataHUD::ArcadeLabel(const FString& Text, float X, float Y, float Size, float MaxWidth, FLinearColor Color)
{
    if (!ArcadeFont)
    {
        // Canvas validates the UFont before drawing, even when Slate can measure a standalone composite font.
        ArcadeFont = NewObject<UFont>(this, NAME_None, RF_Transient);
        ArcadeFont->FontCacheType = EFontCacheType::Runtime;
        ArcadeFont->GetMutableInternalCompositeFont() = FCompositeFont(
            FName(TEXT("Regular")), FPaths::Combine(FPaths::ProjectContentDir(), TEXT("Fonts/PressStart2P-Regular.ttf")),
            EFontHinting::Monochrome, EFontLoadingPolicy::LazyLoad);
    }
    FSlateFontInfo Info(ArcadeFont.Get(), FMath::Max(10, FMath::RoundToInt(Size * UIScale * 0.75f)), FName(TEXT("Regular")));
    const auto Measure = FSlateApplication::Get().GetRenderer()->GetFontMeasureService();
    while (Info.Size > 8 && Measure->Measure(Text, Info).X > MaxWidth * UIScale) Info.Size -= 1;
    FCanvasTextItem Item(FVector2D(FMath::RoundToFloat(Origin.X + X * UIScale), FMath::RoundToFloat(Origin.Y + Y * UIScale)), FText::FromString(Text), Info, Color);
    Item.EnableShadow(FLinearColor(0.035f, 0.15f, 0.16f, 1), FVector2D(3 * UIScale, 3 * UIScale));
    Canvas->DrawItem(Item);
}

void AFerrataHUD::Wrapped(const FString& Text, float X, float Y, float Width, float Size, FLinearColor Color)
{
    TArray<FString> Words;
    Text.ParseIntoArray(Words, TEXT(" "), true);
    FString Current;
    for (const FString& Word : Words)
    {
        const FString Candidate = Current.IsEmpty() ? Word : Current + TEXT(" ") + Word;
        const FVector2D Measured = FSlateApplication::Get().GetRenderer()->GetFontMeasureService()->Measure(Candidate, ScreenFont(Font, Size, UIScale));
        if (!Current.IsEmpty() && Measured.X > Width * UIScale)
        {
            Label(Current, X, Y, Size, Color);
            Y += FMath::Max(Size * 1.45f, static_cast<float>(Measured.Y / UIScale) * 1.1f);
            Current = Word;
        }
        else Current = Candidate;
    }
    if (!Current.IsEmpty()) Label(Current, X, Y, Size, Color);
}

void AFerrataHUD::Panel(float X, float Y, float W, float H, FLinearColor Accent)
{
    Box(X, Y, W, H, Ink);
    Box(X, Y, 3, H, Accent);
    Line(X + 3, Y, X + W, Y, FLinearColor(Accent.R, Accent.G, Accent.B, 0.28f));
    Line(X + W, Y, X + W, Y + H, FLinearColor(Accent.R, Accent.G, Accent.B, 0.14f));
}

void AFerrataHUD::MenuBackground()
{
    DrawRect(FLinearColor(0.006f, 0.016f, 0.021f, 0.88f), 0, 0, Canvas->SizeX, Canvas->SizeY);
    for (int32 Band = 0; Band < 19; ++Band)
    {
        const FLinearColor Color(0.17f, 0.48f, 0.47f, 0.08f + Band * 0.003f);
        float PreviousX = 660, PreviousY = 220 + Band * 24;
        for (int32 Point = 1; Point <= 45; ++Point)
        {
            const float X = 660 + Point * 20;
            const float Y = 230 + Band * 24 - 110 * FMath::Sin(Point * 0.065f + Band * 0.045f)
                - 70 * FMath::Sin(Point * 0.19f) - 34 * FMath::Cos(Point * 0.31f + Band * 0.09f);
            Line(PreviousX, PreviousY, X, Y, Color);
            PreviousX = X;
            PreviousY = Y;
        }
    }
    for (int32 Y = 0; Y < 900; Y += 5) Box(0, Y, 1600, 1, FLinearColor(0, 0, 0, 0.10f));
    Label(TEXT("V F   /   ALPINE ARCADE"), 82, 48, 18, Cyan);
    Label(TEXT("EXPEDITION / 01"), 1280, 48, 16, Muted);
    Line(82, 86, 1518, 86, FLinearColor(0.26f, 0.47f, 0.46f, 0.5f));
    Line(82, 812, 1518, 812, FLinearColor(0.26f, 0.47f, 0.46f, 0.5f));
}

void AFerrataHUD::Region(const UFerrataProgress& Progress)
{
    ArcadeLabel(TEXT("VIA"), 82, 135, 90, 1100, White);
    ArcadeLabel(TEXT("FERRATA"), 78, 228, 116, 1100, Amber);
    Label(TEXT("EARN THE VIEW."), 87, 365, 24, Cyan);
    Label(TEXT("01 / SELECT REGION"), 87, 438, 17, Muted);
    Panel(82, 478, 810, 159, Cyan);
    ArcadeLabel(TEXT("> NORTHERN SPAIN"), 113, 507, 32, 740, White);
    Label(TEXT("PICOS DE EUROPA  /  CANTABRIA  /  PYRENEES"), 117, 557, 17, Muted);
    int32 Available = 0;
    for (int32 Index = 0; Index < FerrataCourses::Count; ++Index)
        if (Progress.CanEnter(Index)) ++Available;
    Label(FString::Printf(TEXT("%d REAL ROUTES   ·   %d AVAILABLE"), FerrataCourses::Count, Available), 117, 592, 15, Cyan);
    Panel(1024, 472, 494, 229, Amber);
    Label(TEXT("THE CLIMBER'S RULE"), 1054, 501, 18, Amber);
    Wrapped(TEXT("Move one clip at a time. Keep the other on the cable."), 1054, 539, 420, 25, White);
    Label(TEXT("An unprotected fall is fatal."), 1054, 632, 19, Muted);
    Label(TEXT("[ ENTER ]  CHOOSE YOUR COURSE"), 87, 713, 25, Amber);
    Label(TEXT("[ F10 ]  QUIT GAME"), 87, 755, 20, White);
    Label(TEXT("Inspired by real routes. Fictional hazards. Not climbing instruction."), 87, 825, 15, Muted);
}

void AFerrataHUD::Courses(const AFerrataPawn& Pawn, const UFerrataProgress& Progress)
{
    const int32 Selected = FMath::Clamp(Pawn.SelectedCourse, 0, FerrataCourses::Count - 1);
    const auto& Course = FerrataCourses::Get(Selected);
    const EFerrataCourseStatus SelectedStatus = Progress.GetStatus(Selected);
    const bool bCanEnter = Progress.CanEnter(Selected);
    ArcadeLabel(TEXT("NORTHERN SPAIN"), 82, 125, 55, 1436, White);
    Label(TEXT("02 / SELECT COURSE     EASY  →  EXTREME"), 85, 201, 17, Muted);
    for (int32 Index = 0; Index < FerrataCourses::Count; ++Index)
    {
        const auto& RowCourse = FerrataCourses::Get(Index);
        const float Y = 246 + Index * 79;
        const bool bSelected = Index == Selected;
        const FLinearColor Color = Progress.CanEnter(Index) ? Cyan : Muted;
        if (bSelected) Panel(82, Y, 780, 69, Amber);
        else Box(82, Y, 780, 69, FLinearColor(0.022f, 0.038f, 0.049f, 0.73f));
        Label(FString::Printf(TEXT("%02d"), Index + 1), 103, Y + 23, 19, bSelected ? Amber : Muted);
        ArcadeLabel(RowCourse.Title, 154, Y + 13, 25, 410, bSelected ? White : Color);
        Label(RowCourse.Grade, 156, Y + 44, 12, Muted);
        Label(StatusLabel(Progress.GetStatus(Index)), 589, Y + 27, 12, Color);
    }
    Panel(918, 246, 600, 464, bCanEnter ? Cyan : Muted);
    Label(FString::Printf(TEXT("ROUTE %02d"), Selected + 1), 952, 274, 16, Amber);
    ArcadeLabel(Course.Title, 952, 317, 41, 515, White);
    Label(Course.Location, 954, 377, 15, Cyan);
    Wrapped(Course.Description, 954, 421, 515, 23, White);
    if (bCanEnter)
    {
        Label(TEXT("PLAYABLE SECTION"), 954, 566, 15, Amber);
        if (Selected == Pawn.GetActiveCourse())
        {
            const auto& Sim = Pawn.Simulation();
            const double Base = Sim.GetHold(0)->position.z;
            double High = Base;
            for (const auto& Hold : Sim.Route()) High = FMath::Max(High, Hold.position.z);
            Label(FString::Printf(TEXT("%.1f m high point  ·  %d cable transfers"), (High - Base) / 100.0,
                static_cast<int32>(Sim.Anchors().size()) - 2), 954, 603, 17, Muted);
        }
        const float BestSeconds = Progress.GetBestSeconds(Selected);
        const FString Record = BestSeconds > 0 ? TEXT("BEST ASCENT  ") + Clock(BestSeconds)
            : SelectedStatus == EFerrataCourseStatus::Completed ? TEXT("Climb again to set a record.") : TEXT("FIRST ASCENT");
        Label(Record, 954, 649, 19, Cyan);
    }
    else if (SelectedStatus == EFerrataCourseStatus::Locked)
    {
        Label(TEXT("LOCKED"), 954, 574, 18, Amber);
        Wrapped(FString::Printf(TEXT("Complete %s to unlock this course."), FerrataCourses::Get(Selected - 1).Title),
            954, 616, 515, 20, Muted);
    }
    else Label(TEXT("IN DEVELOPMENT"), 954, 574, 18, Amber);
    if (!Pawn.MenuMessage.IsEmpty()) Wrapped(Pawn.MenuMessage, 918, 741, 600, 17, Amber);
    Label(bCanEnter ? TEXT("[ W / S ]  SELECT     [ ENTER ]  CLIMB     [ ESC ]  REGION")
                   : TEXT("[ W / S ]  SELECT     [ ESC ]  REGION"), 87, 825, 18, White);
    Label(TEXT("[ F10 ]  QUIT GAME"), 918, 825, 18, White);
}

void AFerrataHUD::Climbing(const AFerrataPawn& Pawn)
{
    const vf::ClimbSimulation& Sim = Pawn.Simulation();
    const vf::ClimbState& State = Sim.State();
    const FLinearColor Glass(0.018f, 0.033f, 0.043f, 0.58f);
    const float Progress = static_cast<float>(State.row) / Sim.FinishPoint();

    Box(34, 32, 260, 67, Glass);
    Label(FerrataCourses::Get(Pawn.GetActiveCourse()).Title, 49, 42, 24, White);
    Label(FString::Printf(TEXT("%02d / %d   ·   %.1f m"), State.row, Sim.FinishPoint(),
        (Sim.GetHold(State.row)->position.z - Sim.GetHold(0)->position.z) / 100.0), 50, 75, 16, White);
    Box(34, 99, 260 * Progress, 2, Cyan);
    Box(1448, 32, 118, 45, Glass);
    Label(Clock(Pawn.ClimbSeconds), 1507, 41, 27, White, true);

    const int32 Attached = Sim.AttachedCount();
    const bool bDanger = Attached == 0;
    Box(34, 790, 432, 72, Glass);
    for (int32 Clip = 0; Clip < 2; ++Clip)
    {
        const float X = 49 + Clip * 149;
        const bool bAttached = State.clips[Clip] >= 0;
        const FLinearColor Color = bAttached ? Cyan : Red;
        Line(X, 803, X, 845, Color, 3);
        Label(FString::Printf(TEXT("%s   %s"), Clip == 0 ? TEXT("Q") : TEXT("E"),
            bAttached ? TEXT("CLIPPED") : TEXT("DETACHED")), X + 11, 800, 18, Color);
        FString Detail = bAttached ? FString::Printf(TEXT("Cable %02d"), State.clips[Clip] + 1) : TEXT("Detached");
        if (Pawn.IsClipInHand(Clip)) Detail = TEXT("Held in hand");
        if (Pawn.IsClipTransferPending(Clip))
            Detail = TEXT("Moving clip");
        Label(Detail, X + 11, 829, 15, White);
    }
    const bool bWet = State.condition == vf::AttemptCondition::Wet;
    const bool bLowWetGrip = bWet && State.stamina < vf::ClimbSimulation::WetReachMinGrip;
    const FLinearColor GripColor = State.stamina < 25 || bLowWetGrip ? Amber : White;
    Label(FString::Printf(TEXT("%d%%"), FMath::FloorToInt32(State.stamina)), 352, 800, 21, GripColor);
    Label(TEXT("GRIP"), 352, 829, 14, GripColor);
    Box(352, 852, 96, 4, FLinearColor(0.20f, 0.25f, 0.25f, 0.8f));
    Box(352, 852, 96 * FMath::Clamp(static_cast<float>(State.stamina / 100.0), 0.0f, 1.0f), 4,
        State.stamina < 25 || bLowWetGrip ? Amber : Cyan);
    if (Attached < 2)
    {
        Box(34, 113, 432, 31, FLinearColor(0.06f, 0.02f, 0.02f, 0.82f));
        Label(bDanger ? TEXT("UNPROTECTED — A FALL IS FATAL") : TEXT("ONE CLIP DETACHED — KEEP THE OTHER CLIPPED"),
            48, 120, 17, bDanger ? Red : Amber);
    }
    else if (State.stamina < 25)
    {
        Label(Sim.GripRecoveryRate() < 0.0 ? TEXT("LOW GRIP · Move to a resting stance")
                                          : TEXT("LOW GRIP · Rest on this hold"), 49, 759, 17, Amber);
    }
    else if (State.phase == vf::ClimbPhase::Climbing && Sim.GripRecoveryRate() < 0.0)
    {
        Label(TEXT("OVERHANG · Grip drains while hanging"), 49, 759, 17, Amber);
    }
    Label(TEXT("F  gear    V  view    Esc  pause"), 1284, 840, 16, White, true);

    if (State.phase == vf::ClimbPhase::Climbing)
    {
        const vf::Hold* Next = Sim.GetHold(State.row + 1);
        const auto Forward = Sim.NextDirection(1);
        const auto Reverse = Sim.NextDirection(-1);
        const int32 ForwardLean = Sim.GapLeanDirection(1);
        const int32 ReverseLean = Sim.GapLeanDirection(-1);
        if (ForwardLean != 0 || ReverseLean != 0)
        {
            const auto Across = ForwardLean != 0 ? Forward : Reverse;
            const int32 RequiredLean = ForwardLean != 0 ? ForwardLean : ReverseLean;
            const TCHAR* LeanKey = RequiredLean < 0 ? TEXT("A") : TEXT("D");
            const TCHAR* StepKey = MoveKey(Across);
            Box(1256, 132, 310, bLowWetGrip ? 84 : 62, Glass);
            Label(Across.vertical > 0 ? TEXT("MISSING STAPLE ABOVE") : TEXT("MISSING STAPLE BELOW"), 1272, 143, 16, Amber);
            Label(State.lean == RequiredLean
                ? FString::Printf(TEXT("%s · Reach past the gap"), StepKey)
                : FString::Printf(TEXT("%s then %s · Reach past the gap"), LeanKey, StepKey),
                1272, 168, 17, bLowWetGrip ? Muted : White);
            if (bLowWetGrip)
                Label(TEXT("Wait for at least 45% grip"), 1272, 193, 16, Amber);
        }
        else if (Next && Next->kind == vf::HoldKind::Loose)
        {
            Box(1256, 132, 310, 42, Glass);
            Label(TEXT("LOOSE STAPLE AHEAD · Move quickly"), 1272, 144, 16, Amber);
        }
        else if (Pawn.GetActiveCourse() == FerrataCourses::Socueva && State.row == vf::socueva::ForkRow())
        {
            Box(1256, 132, 310, 42, Glass);
            Label(TEXT("W · Take the direct K5 line"), 1272, 144, 16, Cyan);
        }
        else if (Pawn.IsWalkingSection())
        {
            Box(1256, 132, 310, 42, Glass);
            const TCHAR* Instruction = TEXT("W · Follow the safety cable");
            if (Sim.IsWalking(State.row))
                Instruction = Sim.GetHold(State.row)->narrowFooting && bWet
                    ? TEXT("W · Keep centred on the wet treads") : TEXT("Hold W · Follow the safety cable");
            else if (vf::sorrosal::IsBridge(State.row)) Instruction = TEXT("W · Step along the foot cable");
            else if (vf::sorrosal::IsTunnel(State.row)) Instruction = TEXT("W · Walk through the tunnel");
            Label(Instruction, 1272, 144, 16, Cyan);
        }
        else if (Sim.IsLongReachAhead(1) || Sim.IsLongReachAhead(-1))
        {
            const bool bForward = Sim.IsLongReachAhead(1);
            const auto Across = bForward ? Forward : Reverse;
            Box(1256, 132, 310, bLowWetGrip ? 84 : 62, Glass);
            Label(TEXT("LONG REACH"), 1272, 143, 16, Amber);
            const TCHAR* Direction = Across.lateral < 0 ? TEXT("left") : Across.lateral > 0 ? TEXT("right")
                : Across.vertical > 0 ? TEXT("up") : TEXT("down");
            Label(FString::Printf(TEXT("%s · Reach %s"), MoveKey(Across), Direction), 1272, 168, 17, bLowWetGrip ? Muted : White);
            if (bLowWetGrip)
                Label(TEXT("Wait for at least 45% grip"), 1272, 193, 16, Amber);
        }
        else if (Forward.lateral != 0)
        {
            Box(1256, 132, 310, 62, Glass);
            Label(TEXT("FOLLOW THE TRAVERSE"), 1272, 143, 16, Cyan);
            Label(Forward.lateral < 0 ? TEXT("A · Traverse left") : TEXT("D · Traverse right"), 1272, 168, 17, White);
        }
        else if (Next && Next->kind == vf::HoldKind::Rock)
        {
            Box(1256, 132, 310, 42, Glass);
            Label(FString::Printf(TEXT("%s · Reach for the rock grip"), MoveKey(Forward)), 1272, 144, 16, Cyan);
        }
    }

    if (State.hazard != vf::HazardKind::None)
    {
        const bool bWind = State.hazard == vf::HazardKind::Wind;
        const bool bInsects = State.hazard == vf::HazardKind::Insects;
        const bool bTremor = State.hazard == vf::HazardKind::Tremor;
        const TCHAR* HazardName = TEXT("ROCKFALL");
        if (bWind) HazardName = TEXT("CROSSWIND");
        if (bInsects) HazardName = TEXT("INSECT SWARM");
        if (bTremor) HazardName = TEXT("TREMOR");
        Box(550, 32, 500, 69, Glass);
        Label(FString::Printf(TEXT("%s  ·  %.1f s"), HazardName,
            State.hazardSeconds), 800, 42, 23, bWind || bInsects ? Amber : Red, true);
        const FString Instruction = bInsects
            ? (State.braced ? TEXT("FACE TUCKED · hold still") : TEXT("SPACE · tuck your face and hold still"))
            : bWind
            ? (State.braced ? TEXT("BRACED · hold still") : TEXT("SPACE · brace and hold still"))
            : bTremor
            ? (State.braced ? TEXT("BRACED · wait for aftershock") : TEXT("SPACE · brace through the shaking"))
            : Sim.IsInRockfallPath() ? TEXT("A / D · Lean away from the stones") : TEXT("CLEAR OF PATH · Hold your position");
        Label(Instruction, 800, 76, 18, White, true);
    }
    else if (State.message.rfind("INSECTS PASSED /", 0) == 0)
    {
        Box(550, 32, 500, 44, Glass);
        Label(State.stamina < 95 ? TEXT("SWARM PASSED · Rest to recover grip") : TEXT("SWARM PASSED · Continue when ready"),
            800, 44, 19, State.stamina < 95 ? Amber : Cyan, true);
    }
    else if (State.looseSeconds > 0)
    {
        Box(580, 32, 440, 44, Glass);
        Label(FString::Printf(TEXT("LOOSE STAPLE · MOVE OFF IN %.1f s"), State.looseSeconds), 800, 44, 19, Amber, true);
    }
    else if (bWet && State.phase == vf::ClimbPhase::Climbing)
    {
        Box(552, 32, 496, 44, Glass);
        Label(TEXT("WET ROCK · Rest to 45% grip before long reaches"), 800, 44, 18, Amber, true);
    }

    // The anchor hint disappears on the first clip action; clip badges continue to show protection.
    const bool bAnchorHint = Sim.AtAnchor() && State.phase == vf::ClimbPhase::Climbing
        && State.message.rfind("ANCHOR /", 0) == 0;
    const bool bCableStop = State.message.rfind("CABLE STOP /", 0) == 0;
    if ((bAnchorHint || bCableStop) && State.hazard == vf::HazardKind::None)
    {
        Box(530, 809, 540, 42, Glass);
    Label(TEXT("ANCHOR · Q twice, then E twice · keep one clipped"), 800, 821, 18, Cyan, true);
    }

    if (State.phase == vf::ClimbPhase::Arrested)
    {
        Box(540, 354, 520, 92, Glass);
        Label(TEXT("YOUR LANYARD CAUGHT YOU"), 800, 370, 25, White, true);
        Label(TEXT("R · RECOVER TO A SOUND HOLD"), 800, 411, 21, Amber, true);
    }
    else if (State.phase == vf::ClimbPhase::Falling)
    {
        Label(Attached > 0 ? TEXT("FALLING / LANYARD LOADING") : TEXT("FALLING / NO ATTACHMENT"),
            800, 360, 26, Red, true);
    }

    if (State.row <= 1 && Pawn.ClimbSeconds < 8 && State.phase == vf::ClimbPhase::Climbing)
    {
        const float Alpha = FMath::Clamp((8.f - Pawn.ClimbSeconds) / 2.f, 0.f, 1.f);
        Box(495, 160, 610, 66, FLinearColor(Glass.R, Glass.G, Glass.B, Glass.A * Alpha));
        Label(TEXT("W / S climb · A / D traverse or lean · Mouse look"), 800, 171, 19,
            FLinearColor(White.R, White.G, White.B, Alpha), true);
        Label(TEXT("At anchors: Q and E transfer each clip separately"), 800, 201, 17,
            FLinearColor(Cyan.R, Cyan.G, Cyan.B, Alpha), true);
    }
}

void AFerrataHUD::Overlay(const AFerrataPawn& Pawn, const UFerrataProgress& Progress, bool bPaused)
{
    const bool bWon = Pawn.Simulation().State().phase == vf::ClimbPhase::Complete;
    if (bWon && !bPaused)
    {
        Panel(45, 635, 620, 210, Amber);
        ArcadeLabel(Pawn.GetActiveCourse() == FerrataCourses::Penarruscos
            ? TEXT("NORTHERN SPAIN COMPLETE") : TEXT("YOU EARNED THE VIEW"), 68, 658, 30, 574, White);
        Label(FString::Printf(TEXT("%s / SECTION COMPLETE"), FerrataCourses::Get(Pawn.GetActiveCourse()).Title), 70, 708, 15, Amber);
        Label(FString::Printf(TEXT("ASCENT %s   ·   %d FALLS"), *Clock(Pawn.ClimbSeconds), Pawn.Simulation().State().falls), 70, 748, 21, White);
        const int32 Next = Pawn.GetActiveCourse() + 1;
        if (Progress.GetStatus(Next) == EFerrataCourseStatus::Available)
            Label(FString::Printf(TEXT("%s AVAILABLE"), FerrataCourses::Get(Next).Title), 70, 777, 15, Cyan);
        Label(TEXT("[ ENTER ] RETRY   [ ESC ] COURSES   [ F10 ] QUIT"), 70, 801, 17, Muted);
        return;
    }
    DrawRect(FLinearColor(0.005f, 0.012f, 0.018f, 0.79f), 0, 0, Canvas->SizeX, Canvas->SizeY);
    const FLinearColor Accent = bPaused ? Cyan : Red;
    Panel(380, 180, 840, 540, Accent);
    Label(bPaused ? TEXT("TAKE A BREATH") : TEXT("THE LINE WAS OPEN"), 800, 222, 40, White, true);
    Label(bPaused ? TEXT("ASCENT PAUSED") : TEXT("FATAL FALL / EXPEDITION ENDED"), 800, 291, 18, Accent, true);
    if (bPaused)
    {
        Label(TEXT("W / S     climb / descend"), 442, 352, 21, White);
        Label(TEXT("A / D     traverse or lean      MOUSE     look"), 442, 397, 21, White);
        Label(TEXT("Q / E     detach or reattach each clip"), 442, 442, 21, White);
        Label(TEXT("SPACE     brace / tuck face     R     recover"), 442, 487, 21, White);
        Label(TEXT("F  inspect gear    V  panorama    X  release grip"), 442, 532, 18, Amber);
        Label(TEXT("[ ENTER ]  RESUME     [ ESC ]  COURSES"), 800, 636, 24, Cyan, true);
    }
    else
    {
        Label(Clock(Pawn.ClimbSeconds), 800, 361, 65, White, true);
        const auto& Sim = Pawn.Simulation();
        Label(FString::Printf(TEXT("%d FALLS   /   %.1f m UP"), Sim.State().falls,
            (Sim.GetHold(Sim.State().row)->position.z - Sim.GetHold(0)->position.z) / 100.0), 800, 454, 19, Muted, true);
        Wrapped(TEXT("Both clips were detached when you fell. Keep one attachment while moving the other past an anchor."), 442, 511, 714, 21, White);
        Label(TEXT("[ ENTER ]  RETRY     [ ESC ]  COURSES"), 800, 636, 24, Accent, true);
    }
    Label(TEXT("[ F10 ]  QUIT GAME"), 800, 674, 19, White, true);
}

void AFerrataHUD::DrawHUD()
{
    Super::DrawHUD();
    if (!Canvas || !GEngine) return;
    const AFerrataPawn* Pawn = Cast<AFerrataPawn>(GetOwningPawn());
    if (!Pawn) return;
    const auto* Progress = UGameInstance::GetSubsystem<UFerrataProgress>(GetGameInstance());
    if (!Progress) return;
    Font = GEngine->GetMediumFont();
    if (!Font) return;
    UIScale = FMath::Min(Canvas->SizeX / 1600.0f, Canvas->SizeY / 900.0f);
    Origin = FVector2D((Canvas->SizeX - 1600 * UIScale) * 0.5f, (Canvas->SizeY - 900 * UIScale) * 0.5f);
    if (Pawn->Screen == EFerrataScreen::Region || Pawn->Screen == EFerrataScreen::Courses)
    {
        MenuBackground();
        if (Pawn->Screen == EFerrataScreen::Region) Region(*Progress);
        else Courses(*Pawn, *Progress);
        Label(TEXT("Arms — DJMaesen / CC BY 4.0   ·   Trees — Rico Cilliers / Poly Haven CC0   ·   ")
            TEXT("SoundBible audio — Mark DiAngelo, Caroline Ford, Daniel Simion / CC BY 3.0"), 800, 851, 12, Muted, true);
    }
    else
    {
        const bool bSummit = Pawn->Screen == EFerrataScreen::Result && Pawn->Simulation().State().phase == vf::ClimbPhase::Complete;
        if (!bSummit) Climbing(*Pawn);
        if (Pawn->Screen == EFerrataScreen::Paused || Pawn->Screen == EFerrataScreen::Result)
            Overlay(*Pawn, *Progress, Pawn->Screen == EFerrataScreen::Paused);
    }
    Box(0, 872, 1600, 28, FLinearColor(0.006f, 0.016f, 0.021f, 0.82f));
    const TCHAR* GeographyCredit = TEXT("Obra derivada de PNOA 2023 y MDT05-cob1 2008-2015 · CC BY 4.0 · scne.es");
    if (Pawn->GetActiveCourse() == FerrataCourses::Camaleno)
        GeographyCredit = TEXT("Obra derivada de PNOA 2023 y MDT05-cob1 2008-2015 · CC BY 4.0 · scne.es   |   Obra derivada de MDSNV 2008-2015 CC-BY 4.0 scne.es");
    else if (Pawn->GetActiveCourse() == FerrataCourses::Sorrosal)
        GeographyCredit = TEXT("Obra derivada de PNOA 2024 y MDT05-cob1 2008-2015 · CC BY 4.0 · scne.es");
    else if (Pawn->GetActiveCourse() == FerrataCourses::Valdeon || Pawn->GetActiveCourse() == FerrataCourses::Socueva)
        GeographyCredit = TEXT("Obra derivada de PNOA 2023 y MDT05-cob1 / MDT25-cob1 2008-2015 · CC BY 4.0 · scne.es");
    else if (Pawn->GetActiveCourse() == FerrataCourses::Penarruscos)
        GeographyCredit = TEXT("IGN PNOA 2023 / MDT05–25 / BTN · CC BY 4.0 · scne.es   |   © OpenStreetMap contributors · ODbL");
    Label(GeographyCredit, 800, 876, 12, White, true);
}
