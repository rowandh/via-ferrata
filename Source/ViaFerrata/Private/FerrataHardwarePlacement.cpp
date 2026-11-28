#include "FerrataHardwarePlacement.h"
#include "ClimbSimulation.h"
#include "FerrataScannedCliff.h"
#include "Dom/JsonObject.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
    bool ReadNumber(const FJsonObject& Entry, const TCHAR* Key, double& Value)
    {
        return Entry.TryGetNumberField(Key, Value) && FMath::IsFinite(Value);
    }

    bool ReadPoint(const FJsonObject& Entry, const TCHAR* Key, FVector& Point)
    {
        const TArray<TSharedPtr<FJsonValue>>* Coordinates = nullptr;
        if (!Entry.TryGetArrayField(Key, Coordinates) || Coordinates->Num() != 3) return false;
        for (int32 Axis = 0; Axis < 3; ++Axis)
            if (!(*Coordinates)[Axis]->TryGetNumber(Point[Axis]) || !FMath::IsFinite(Point[Axis])) return false;
        return true;
    }

    bool StapleHitsRock(const FFerrataStaplePlacement& Staple, const AFerrataScannedCliff& Cliff)
    {
        const FQuat Rotation = Staple.GripRotation();
        constexpr double BendRadius = 7.0;
        for (int32 Side : {-1, 1})
        {
            const double Depth = Side < 0 ? Staple.LeftDepthCm : Staple.RightDepthCm;
            const FVector AtGrip = Staple.GripCenter + Rotation.RotateVector(FVector(0, Side * (Staple.GripWidthCm * 0.5 + BendRadius), 0));
            const FVector EmbeddedTip = AtGrip + Rotation.RotateVector(FVector(Depth, 0, 0));
            FHitResult Hit;
            if (!Cliff.TraceRock(AtGrip, EmbeddedTip, Hit) || Hit.Distance < BendRadius - 1.0 || Hit.Distance > Depth - 0.5)
                return false;
        }
        return true;
    }
}

bool FFerrataHardwarePlacement::LoadCamaleno(const vf::ClimbSimulation& Climb, const AFerrataScannedCliff& Cliff)
{
    FString Source;
    TSharedPtr<FJsonObject> Data;
    if (!FFileHelper::LoadFileToString(Source, *(FPaths::ProjectContentDir() / TEXT("Geography/camaleno_hardware.json"))) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Source), Data) || !Data.IsValid()) return false;
    double SchemaVersion = 0;
    const TArray<TSharedPtr<FJsonValue>> *StapleRows = nullptr, *AnchorRows = nullptr;
    if (!ReadNumber(*Data, TEXT("schema_version"), SchemaVersion) || SchemaVersion != 1 ||
        !Data->TryGetArrayField(TEXT("staples"), StapleRows) ||
        !Data->TryGetArrayField(TEXT("anchors"), AnchorRows)) return false;

    FFerrataHardwarePlacement Loaded;
    int32 StapleIndex = 0;
    for (const vf::Hold& Hold : Climb.Route())
    {
        if (Hold.kind == vf::HoldKind::Missing || Hold.kind == vf::HoldKind::Rock) continue;
        if (!StapleRows->IsValidIndex(StapleIndex)) return false;
        const auto Row = (*StapleRows)[StapleIndex++]->AsObject();
        FFerrataStaplePlacement Staple;
        double Index = -1;
        if (!Row || !ReadNumber(*Row, TEXT("row"), Index) || Index != Hold.row ||
            !ReadPoint(*Row, TEXT("gripCenter"), Staple.GripCenter) ||
            !ReadNumber(*Row, TEXT("yawDeg"), Staple.YawDegrees) ||
            !ReadNumber(*Row, TEXT("gripWidthCm"), Staple.GripWidthCm) || Staple.GripWidthCm < 22.0 ||
            !ReadNumber(*Row, TEXT("leftDepthCm"), Staple.LeftDepthCm) ||
            !ReadNumber(*Row, TEXT("rightDepthCm"), Staple.RightDepthCm) ||
            !StapleHitsRock(Staple, Cliff))
        {
            UE_LOG(LogTemp, Warning, TEXT("Camaleno staple %d: placement does not match the cliff"), Hold.row);
            return false;
        }
        Loaded.Staples.Add(Hold.row, Staple);
    }
    if (StapleIndex != StapleRows->Num() || AnchorRows->Num() != static_cast<int32>(Climb.Anchors().size())) return false;
    for (int32 I = 0; I < AnchorRows->Num(); ++I)
    {
        const auto Row = (*AnchorRows)[I]->AsObject();
        const int32 Anchor = Climb.Anchors()[I];
        FFerrataAnchorPlacement Placement;
        double Index = -1;
        FHitResult Hit;
        if (!Row || !ReadNumber(*Row, TEXT("row"), Index) || Index != Anchor ||
            !ReadPoint(*Row, TEXT("cablePoint"), Placement.CablePoint) ||
            !ReadPoint(*Row, TEXT("rockMount"), Placement.RockMount) ||
            !Cliff.TraceRock(Placement.CablePoint, Placement.RockMount, Hit))
        {
            UE_LOG(LogTemp, Warning, TEXT("Camaleno anchor %d: mount does not intersect the cliff"), Anchor);
            return false;
        }
        Loaded.Anchors.Add(Anchor, Placement);
    }
    *this = MoveTemp(Loaded);
    return true;
}
