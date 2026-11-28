#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "FerrataProgress.generated.h"

class UFerrataSave;

struct FFerrataCourse
{
    const TCHAR* Title;
    const TCHAR* Location;
    const TCHAR* Grade;
    const TCHAR* Description;
    const TCHAR* MapPath;
};

namespace FerrataCourses
{
    // The order is part of the save format and the Northern Spain circuit.
    inline constexpr int32 Camaleno = 0;
    inline constexpr int32 Pandillo = 1;
    inline constexpr int32 Sorrosal = 2;
    inline constexpr int32 Valdeon = 3;
    inline constexpr int32 Socueva = 4;
    inline constexpr int32 Penarruscos = 5;
    inline constexpr int32 Count = 6;

    VIAFERRATA_API const FFerrataCourse& Get(int32 CourseIndex);
}

enum class EFerrataCourseStatus : uint8
{
    InDevelopment,
    Locked,
    Available,
    Completed
};

UCLASS()
class VIAFERRATA_API UFerrataProgress : public UGameInstanceSubsystem
{
    GENERATED_BODY()

public:
    virtual void Initialize(FSubsystemCollectionBase& Collection) override;

    EFerrataCourseStatus GetStatus(int32 CourseIndex) const;
    bool CanEnter(int32 CourseIndex) const;
    bool IsCompleted(int32 CourseIndex) const;
    float GetBestSeconds(int32 CourseIndex) const;
    bool RecordCompletion(int32 CourseIndex, float AttemptSeconds);

private:
    UPROPERTY(Transient) TObjectPtr<UFerrataSave> Save;
    bool bIsolatedReplay = false;
};
