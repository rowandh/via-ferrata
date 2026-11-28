#include "FerrataProgress.h"

#include "FerrataSave.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

namespace
{
    constexpr const TCHAR* CurrentSlot = TEXT("ViaFerrataProgressV2");
    constexpr const TCHAR* LegacySlot = TEXT("ViaFerrataProgress");

    constexpr FFerrataCourse Courses[] = {
        {TEXT("CAMALEÑO"), TEXT("LOS LLANOS / CANTABRIA"), TEXT("K1 INITIATION"),
            TEXT("Sunlit limestone above the Liébana valley, with an exposed left traverse into the Picos de Europa."),
            TEXT("/Game/Maps/Camaleno")},
        {TEXT("PANDILLO"), TEXT("VEGA DE PAS / CANTABRIA"), TEXT("K2–K3"),
            TEXT("Climb two walls linked by an exposed traverse above the Aguasal waterfall."), TEXT("/Game/Maps/Pandillo")},
        {TEXT("SORROSAL"), TEXT("BROTO / HUESCA"), TEXT("K3"),
            TEXT("Layered cliffs beside the Sorrosal waterfall. Ladders, a tunnel and a suspended bridge."), TEXT("/Game/Maps/Sorrosal")},
        {TEXT("VALDEÓN"), TEXT("CORDIÑANES / LEÓN"), TEXT("K4"),
            TEXT("Two suspended bridges lead to a sustained overhang and an exposed Picos ridge."), TEXT("/Game/Maps/Valdeon")},
        {TEXT("SOCUEVA"), TEXT("ARREDONDO / CANTABRIA"), TEXT("K5 HARD VARIANT"),
            TEXT("Follow the direct limestone overhang, then cross open meadows to two upper walls above the Asón valley."), TEXT("/Game/Maps/Socueva")},
        {TEXT("PEÑARRUSCOS"), TEXT("LA HERMIDA / CANTABRIA"), TEXT("K6"),
            TEXT("Sustained overhangs, a split-foot traverse and a dihedral above the Deva River."), TEXT("/Game/Maps/Penarruscos")}
    };
    static_assert(UE_ARRAY_COUNT(Courses) == FerrataCourses::Count);

    bool IsPlayable(int32 CourseIndex)
    {
        return CourseIndex >= 0 && CourseIndex < FerrataCourses::Count && Courses[CourseIndex].MapPath;
    }

    float ValidSeconds(float Seconds)
    {
        return FMath::IsFinite(Seconds) && Seconds > 0 ? Seconds : 0;
    }
}

const FFerrataCourse& FerrataCourses::Get(int32 CourseIndex)
{
    return Courses[FMath::Clamp(CourseIndex, 0, Count - 1)];
}

void UFerrataProgress::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection);
    Save = NewObject<UFerrataSave>(this);
    FString Scenario;
    bIsolatedReplay = FParse::Value(FCommandLine::Get(), TEXT("VFAutoPlay="), Scenario);
    if (bIsolatedReplay) return;

    const bool bHasCurrent = UGameplayStatics::DoesSaveGameExist(CurrentSlot, 0);
    auto* Stored = Cast<UFerrataSave>(UGameplayStatics::LoadGameFromSlot(bHasCurrent ? CurrentSlot : LegacySlot, 0));
    if (!Stored || Stored->Version != Save->Version) return;
    if (bHasCurrent)
        Save = Stored;
    else
        // The initiation section changed after V1, so only its completion transfers.
        Save->bCamalenoCompleted = Stored->bCamalenoCompleted;
}

EFerrataCourseStatus UFerrataProgress::GetStatus(int32 CourseIndex) const
{
    if (!IsPlayable(CourseIndex)) return EFerrataCourseStatus::InDevelopment;
    if (!CanEnter(CourseIndex)) return EFerrataCourseStatus::Locked;
    return IsCompleted(CourseIndex) ? EFerrataCourseStatus::Completed : EFerrataCourseStatus::Available;
}

bool UFerrataProgress::CanEnter(int32 CourseIndex) const
{
    return IsPlayable(CourseIndex) && (CourseIndex == FerrataCourses::Camaleno || IsCompleted(CourseIndex - 1));
}

bool UFerrataProgress::IsCompleted(int32 CourseIndex) const
{
    if (!Save || !IsPlayable(CourseIndex)) return false;
    return CourseIndex == FerrataCourses::Camaleno ? Save->bCamalenoCompleted
                                                  : Save->LaterCourseBestSeconds.Contains(CourseIndex);
}

float UFerrataProgress::GetBestSeconds(int32 CourseIndex) const
{
    if (!Save || !IsPlayable(CourseIndex)) return 0;
    return ValidSeconds(CourseIndex == FerrataCourses::Camaleno ? Save->BestSeconds
                                                               : Save->LaterCourseBestSeconds.FindRef(CourseIndex));
}

bool UFerrataProgress::RecordCompletion(int32 CourseIndex, float AttemptSeconds)
{
    if (!Save || !CanEnter(CourseIndex)) return false;

    const float Previous = GetBestSeconds(CourseIndex);
    const float Attempt = ValidSeconds(AttemptSeconds);
    const float Best = Previous > 0 && Attempt > 0 ? FMath::Min(Previous, Attempt) : FMath::Max(Previous, Attempt);
    if (CourseIndex == FerrataCourses::Camaleno)
    {
        Save->bCamalenoCompleted = true;
        Save->BestSeconds = Best;
    }
    else Save->LaterCourseBestSeconds.Add(CourseIndex, Best);

    return bIsolatedReplay || UGameplayStatics::SaveGameToSlot(Save, CurrentSlot, 0);
}
