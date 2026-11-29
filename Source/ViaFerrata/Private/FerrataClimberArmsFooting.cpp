#include "FerrataClimberArms.h"
#include "FerrataEnvironment.h"
#include "FerrataHardwarePlacement.h"
#include "FerrataScannedCliff.h"
#include "Dom/JsonObject.h"
#include "Engine/World.h"
#include "Math/RotationMatrix.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
constexpr double KneeBendDegrees = 32.0;
constexpr double FootSwingSeconds = 0.15;
constexpr double TrailingFootDelay = 0.10;
constexpr double MaximumLegStretch = 1.055;
constexpr double LegReachHipShiftCm = 6.0;
constexpr double CamalenoTreadCrownCm = 1.0;

FTransform PlaceSegment(const FVector& RestJoint, const FVector& Joint, const FQuat& Rotation)
{
    return FTransform(Rotation, Joint - Rotation.RotateVector(RestJoint));
}

bool ReadCoordinates(const FJsonObject& Object, const TCHAR* Field, TArrayView<double> Coordinates)
{
    const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
    if (!Object.TryGetArrayField(Field, Values) || Values->Num() != Coordinates.Num()) return false;
    for (int32 Axis = 0; Axis < Coordinates.Num(); ++Axis)
        if (!(*Values)[Axis]->TryGetNumber(Coordinates[Axis]) || !FMath::IsFinite(Coordinates[Axis])) return false;
    return true;
}
}

void UFerrataClimberArms::CacheLegRigs()
{
    // Joint centres measured on the imported trousers, in the clothes mesh's waist frame.
    LegRigs[0].Hip = FVector(-1.0, -10.1, -8.0);
    LegRigs[0].Knee = FVector(-4.9, -12.0, -42.0);
    LegRigs[0].Ankle = FVector(-12.1, -11.5, -84.1);
    LegRigs[1].Hip = FVector(-2.0, 9.3, -8.0);
    LegRigs[1].Knee = FVector(-8.0, 10.0, -42.0);
    LegRigs[1].Ankle = FVector(-10.5, 10.1, -84.1);
    const FVector Forefeet[2] = {FVector(1.8, -11.9, -97.0), FVector(4.5, 10.6, -97.0)};
    TMap<FIntPoint, FVector> BootFronts[2], TrouserFronts[2];
    double SoleDistance[2] = {TNumericLimits<double>::Max(), TNumericLimits<double>::Max()};
    for (const FClothesSection& Section : ClothesSections)
    {
        for (const FClothesVertex& Vertex : Section.Reference)
        {
            const FVector& Point = Vertex.Position;
            if (Point.Z >= -10.0) continue;
            const int32 Side = Point.Y < 0.0 ? 0 : 1;
            if (Section.bBoots)
            {
                // Keep an actual tread vertex for contact measurements and the outer silhouette for clearance.
                const double Distance = ((Point - Forefeet[Side]) * FVector(1, 1, 4)).SizeSquared();
                if (Distance < SoleDistance[Side])
                {
                    LegRigs[Side].Sole = Point;
                    SoleDistance[Side] = Distance;
                }
            }
            auto& Probes = Section.bBoots ? BootFronts[Side] : TrouserFronts[Side];
            const double CellHeight = Section.bBoots ? 4.0 : 12.0;
            const FIntPoint Cell(FMath::FloorToInt32(Point.Y / 5.0), FMath::FloorToInt32(Point.Z / CellHeight));
            FVector* Front = Probes.Find(Cell);
            if (!Front || Point.X > Front->X) Probes.Add(Cell, Point);
        }
    }
    for (int32 Side = 0; Side < 2; ++Side)
    {
        BootFronts[Side].GenerateValueArray(LegRigs[Side].BootProbes);
        TrouserFronts[Side].GenerateValueArray(LegRigs[Side].TrouserProbes);
    }
}

void UFerrataClimberArms::ConfigureCamalenoFooting(const TArray<FVector>& StanceHarnessCenters,
    const FFerrataHardwarePlacement& Placement, AFerrataScannedCliff* Cliff)
{
    if (!Cliff || !Cliff->IsAvailable() || LegRigs[0].BootProbes.IsEmpty() || LegRigs[1].BootProbes.IsEmpty()) return;
    FootingCliff = Cliff;
    FootingWaists.Reset(StanceHarnessCenters.Num());
    FootingStances.Reset(StanceHarnessCenters.Num());
    FootingStances.SetNum(StanceHarnessCenters.Num());
    SteelFootings.Reset(Placement.Staples.Num());
    for (const FVector& Center : StanceHarnessCenters)
        FootingWaists.Add(Center - FVector::ForwardVector * WaistBehindHarnessCm);
    for (const auto& Entry : Placement.Staples)
    {
        const FFerrataStaplePlacement& Staple = Entry.Value;
        if (!Staple.bDrawStaple || Entry.Key == vf::ClimbSimulation::LooseRow) continue;
        FFootStance& Tread = SteelFootings.AddDefaulted_GetRef();
        for (int32 Side = 0; Side < 2; ++Side)
        {
            const double Sign = Side == 0 ? -1.0 : 1.0;
            const double Offset = Staple.GripWidthCm * 0.5 - 4.5;
            FBootPlant& Boot = Tread.Boots[Side];
            Boot.Point = Staple.GripCenter + Staple.GripRotation().RotateVector(
                FVector(0, Sign * Offset, CamalenoTreadCrownCm + 0.15));
            Boot.Rotation = FQuat(FVector::UpVector, FMath::DegreesToRadians(0.60 * Staple.YawDegrees + Sign * 8.0));
            Boot.BindPoint = LegRigs[Side].Sole;
            Boot.Row = Entry.Key;
        }
    }
    LoadCamalenoRockFooting();
    ResetCamalenoFooting();
}

void UFerrataClimberArms::LoadCamalenoRockFooting()
{
    FString Text;
    TSharedPtr<FJsonObject> Document;
    const TArray<TSharedPtr<FJsonValue>>* Fits = nullptr;
    int32 Version = 0;
    if (!FFileHelper::LoadFileToString(Text, *(FPaths::ProjectContentDir() / TEXT("Geography/camaleno_footing.json")))
        || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Document)
        || !Document || !Document->TryGetNumberField(TEXT("schemaVersion"), Version) || Version != 1
        || !Document->TryGetArrayField(TEXT("rockContacts"), Fits)) return;
    for (const TSharedPtr<FJsonValue>& Value : *Fits)
    {
        const TSharedPtr<FJsonObject>* Fit = nullptr;
        int32 Row = INDEX_NONE, Side = INDEX_NONE;
        if (!Value->TryGetObject(Fit) || !(*Fit)->TryGetNumberField(TEXT("row"), Row) || !FootingStances.IsValidIndex(Row)
            || !(*Fit)->TryGetNumberField(TEXT("side"), Side) || Side < 0 || Side > 1) continue;
        double Point[3], Rotation[4], Bind[3];
        if (!ReadCoordinates(**Fit, TEXT("point"), MakeArrayView(Point))
            || !ReadCoordinates(**Fit, TEXT("rotation"), MakeArrayView(Rotation))
            || !ReadCoordinates(**Fit, TEXT("bindPoint"), MakeArrayView(Bind))) continue;
        const FQuat Orientation(Rotation[0], Rotation[1], Rotation[2], Rotation[3]);
        if (!Orientation.IsNormalized()) continue;
        FVector BootVertex(Bind[0], Bind[1], Bind[2]);
        const auto& Rig = LegRigs[Side];
        if (BootVertex.Z > -90.0 || FVector::DistSquared(BootVertex, Rig.Sole) > FMath::Square(20.0)) continue;
        FootingStances[Row].Boots[Side] = {
            FVector(Point[0], Point[1], Point[2]), Orientation.GetNormalized(), BootVertex, Row, true};
    }
}

void UFerrataClimberArms::ResetCamalenoFooting()
{
    FootingRow = INDEX_NONE;
    NextLeadingFoot = 0;
    FootStepTime = 0.0;
    PelvisShiftY = 0.0;
    for (int32 Side = 0; Side < 2; ++Side)
    {
        FootSteps[Side] = {};
        FootContacts[Side] = {};
    }
}

bool UFerrataClimberArms::ReadFootContacts(FFerrataFootContact (&Contacts)[2]) const
{
    if (!IsVisible() || FootingRow == INDEX_NONE || !bClothesPosed) return false;
    Contacts[0] = FootContacts[0];
    Contacts[1] = FootContacts[1];
    return true;
}

double UFerrataClimberArms::BootRockClearance(int32 Side, const FTransform& BootToWorld) const
{
    const AFerrataEnvironment* Environment = ClothesEnvironment.Get();
    if (!Environment) return 100.0;
    double Clearance = 100.0;
    for (const FVector& Vertex : LegRigs[Side].BootProbes)
    {
        double Distance = 0.0;
        if (Environment->SampleClimbingSurface(BootToWorld.TransformPosition(Vertex), FVector::ForwardVector,
            Distance, EFerrataSurfaceDetail::Handhold))
            Clearance = FMath::Min(Clearance, Distance);
    }
    return Clearance;
}

double UFerrataClimberArms::TrouserRockClearance(int32 Side, const FArticulatedLeg& Leg, const FTransform& WaistToWorld) const
{
    const AFerrataEnvironment* Environment = ClothesEnvironment.Get();
    if (!Environment) return 100.0;
    double Clearance = 100.0;
    for (const FVector& Vertex : LegRigs[Side].TrouserProbes)
    {
        FQuat Rotation;
        const FVector Point = WaistToWorld.TransformPosition(SkinLegPoint(Vertex, false, Leg, Rotation));
        double Distance = 0.0;
        if (Environment->SampleClimbingSurface(Point, FVector::ForwardVector, Distance))
            Clearance = FMath::Min(Clearance, Distance);
    }
    return Clearance;
}

void UFerrataClimberArms::ResolveFootingStance(int32 Row)
{
    FFootStance& Stance = FootingStances[Row];
    const AFerrataScannedCliff* Cliff = FootingCliff.Get();
    if (Stance.bResolved || !Cliff) return;
    Stance.bResolved = true;
    const FVector& Waist = FootingWaists[Row];
    for (int32 Side = 0; Side < 2; ++Side)
    {
        const FLegRig& Rig = LegRigs[Side];
        const FBootPlant Rock = Stance.Boots[Side];
        Stance.Boots[Side] = {};
        const double Sign = Side == 0 ? -1.0 : 1.0;
        const double LegLength = FVector::Distance(Rig.Hip, Rig.Knee) + FVector::Distance(Rig.Knee, Rig.Ankle);
        double Best = TNumericLimits<double>::Max();
        const auto Consider = [&](const FBootPlant& Plant, double MinimumDrop = 31.0, double MinimumClearance = -0.65) {
            const FVector Local = Plant.Point - Waist;
            const FVector Ankle = Local + Plant.Rotation.RotateVector(Rig.Ankle - Plant.BindPoint);
            const double Reach = FVector::Distance(Rig.Hip, Ankle);
            if (Local.Z > -MinimumDrop || Local.Z < -104.0 || Local.Y * Sign < -19.0
                || Reach > LegLength * 1.045 + LegReachHipShiftCm)
                return;
            const double Score = FMath::Abs(Reach - 67.0) * 0.55 + FMath::Abs(Local.Y - Sign * 17.0) * 0.25
                + FMath::Abs(Local.X - 33.0) * 0.15;
            if (Score >= Best || BootRockClearance(Side, PlaceSegment(Plant.BindPoint, Plant.Point, Plant.Rotation)) < MinimumClearance)
                return;
            Best = Score;
            Stance.Boots[Side] = Plant;
        };
        for (const FFootStance& Tread : SteelFootings)
            if (Tread.Boots[Side].Row < Row) Consider(Tread.Boots[Side]);
        if (Stance.Boots[Side].IsValid()) continue;
        if (Rock.IsValid()) Consider(Rock, 28.0, -2.0);
        if (Stance.Boots[Side].IsValid()) continue;

        const FVector ToeForward = FVector(1, Sign * 0.16, 0).GetSafeNormal();
        const auto ConsiderRock = [&](const FHitResult& Hit, double MinSlope, int32 SupportRow) {
            if (Hit.ImpactNormal.Z < MinSlope) return;
            const FVector Tilt = FVector::VectorPlaneProject(Hit.ImpactNormal, FVector::UpVector).GetClampedToMaxSize(0.48);
            const FQuat Rotation = FRotationMatrix::MakeFromZX(FVector::UpVector + Tilt, ToeForward).ToQuat();
            Consider({Hit.ImpactPoint + FVector::UpVector * 0.30, Rotation, Rig.Sole, SupportRow, true});
        };
        if (Row == 0)
        {
            const FCollisionQueryParams Trace(SCENE_QUERY_STAT(CamalenoBootGround), true, GetOwner());
            for (const double Forward : {0.0, 7.0, 14.0})
            {
                const FVector Origin = Waist + FVector(Forward, Sign * 17.0, 0);
                FHitResult Hit;
                if (GetWorld()->LineTraceSingleByChannel(Hit, Origin - FVector(0, 0, 76), Origin - FVector(0, 0, 112),
                    ECC_Visibility, Trace))
                    ConsiderRock(Hit, 0.60, 0);
            }
            if (Stance.Boots[Side].IsValid()) continue;
        }
        // High steps can use the last tread when the rock below it is smooth.
        for (const FFootStance& Tread : SteelFootings)
            if (Tread.Boots[Side].Row < Row) Consider(Tread.Boots[Side], 18.0);
        if (Stance.Boots[Side].IsValid()) continue;
        // Search below each hip for up-facing steps in the collision scan.
        for (const double Drop : {72.0, 58.0, 86.0, 44.0})
        {
            for (const double Across : {15.0, 25.0})
            {
                const FVector Probe = Waist + FVector(0, Sign * Across, -Drop);
                float FaceX = 0.0f;
                if (!Cliff->SampleRockX(Probe.Y, Probe.Z, FaceX)) continue;
                for (const double Depth : {-10.0, -3.0, 4.0})
                {
                    const FVector Sample(FaceX + Depth, Probe.Y, Probe.Z);
                    FHitResult Hit;
                    if (Cliff->TraceRock(Sample + FVector(0, 0, 9), Sample - FVector(0, 0, 9), Hit))
                        ConsiderRock(Hit, 0.48, Row);
                }
            }
        }
    }
}

UFerrataClimberArms::FArticulatedLeg UFerrataClimberArms::SolveLeg(int32 Side, const FVector& HipShift,
    const FVector& Sole, const FVector& BindPoint, const FQuat& BootRotation, double KneeDegrees) const
{
    const FLegRig& Rig = LegRigs[Side];
    const FVector AnkleTarget = Sole + BootRotation.RotateVector(Rig.Ankle - BindPoint);
    const FVector ToAnkle = AnkleTarget - Rig.Hip - HipShift;
    const FVector Axis = ToAnkle.GetSafeNormal(UE_SMALL_NUMBER, -FVector::UpVector);
    const FVector Thigh = Rig.Knee - Rig.Hip;
    const FVector Shin = Rig.Ankle - Rig.Knee;
    const double ThighLength = Thigh.Size(), ShinLength = Shin.Size();
    const double ReachShift = FMath::Clamp(ToAnkle.Size() - (ThighLength + ShinLength) * 1.035, 0.0, LegReachHipShiftCm);
    const FVector Hip = Rig.Hip + HipShift + Axis * ReachShift;
    const double Reach = ToAnkle.Size() - ReachShift;
    // A small reach allowance avoids locking the knees at the ends of a high step.
    const double Stretch = FMath::Clamp(Reach / (ThighLength + ShinLength - 0.35), 1.0, MaximumLegStretch);
    const double Upper = ThighLength * Stretch, Lower = ShinLength * Stretch;
    const double Length = FMath::Clamp(Reach, FMath::Abs(Upper - Lower) + 1.0, Upper + Lower - 0.25);
    const double Along = (FMath::Square(Upper) - FMath::Square(Lower) + FMath::Square(Length)) / (2.0 * Length);
    const double Bend = FMath::Sqrt(FMath::Max(0.0, FMath::Square(Upper) - FMath::Square(Along)));
    const double Angle = FMath::DegreesToRadians(KneeDegrees);
    const FVector Pole(FMath::Cos(Angle), (Side == 0 ? -1.0 : 1.0) * FMath::Sin(Angle), 0);
    const FVector Knee = Hip + Axis * Along + FVector::VectorPlaneProject(Pole, Axis).GetSafeNormal() * Bend;
    const FVector Ankle = Hip + Axis * Length;
    const FQuat ThighRotation = FQuat::FindBetweenNormals(Thigh / ThighLength, (Knee - Hip).GetSafeNormal());
    const FQuat ShinRotation = FQuat::FindBetweenNormals(Shin / ShinLength, (Ankle - Knee).GetSafeNormal());
    FArticulatedLeg Result;
    Result.Thigh = PlaceSegment(Rig.Hip, Hip, ThighRotation);
    Result.Shin = PlaceSegment(Rig.Knee, Knee, ShinRotation);
    Result.Boot = PlaceSegment(Rig.Ankle, Ankle, BootRotation);
    Result.Sole = Result.Boot.TransformPosition(BindPoint);
    return Result;
}

FVector UFerrataClimberArms::SkinLegPoint(const FVector& Point, bool bBoot, const FArticulatedLeg& Leg, FQuat& Rotation) const
{
    if (bBoot || Point.Z <= -85.0)
    {
        Rotation = Leg.Boot.GetRotation();
        return Leg.Boot.TransformPosition(Point);
    }
    const double Knee = FMath::SmoothStep(35.0, 49.0, -Point.Z);
    const double Cuff = FMath::SmoothStep(70.0, 85.0, -Point.Z);
    const FTransform& Upper = Cuff > 0.0 ? Leg.Shin : Leg.Thigh;
    const FTransform& Lower = Cuff > 0.0 ? Leg.Boot : Leg.Shin;
    const double Bend = Cuff > 0.0 ? Cuff : Knee;
    const double Hip = FMath::SmoothStep(4.8, 26.0, -Point.Z);
    Rotation = FQuat::Slerp(FQuat::Identity, FQuat::Slerp(Upper.GetRotation(), Lower.GetRotation(), Bend), Hip);
    return FMath::Lerp(Point, FMath::Lerp(Upper.TransformPosition(Point), Lower.TransformPosition(Point), Bend), Hip);
}

void UFerrataClimberArms::UpdateFooting(const FVector& Waist, const FQuat& Facing, int32 Row, double DeltaSeconds)
{
    if (!FootingStances.IsValidIndex(Row))
    {
        FootingRow = INDEX_NONE;
        for (FFootStep& Step : FootSteps)
            Step.Blend = FMath::FInterpConstantTo(Step.Blend, 0.0, DeltaSeconds, 10.0);
        return;
    }
    if (Row != FootingRow)
    {
        ResolveFootingStance(Row);
        const bool bNewStance = FootingRow == INDEX_NONE;
        const double Across = bNewStance ? 0.0 : FootingWaists[Row].Y - FootingWaists[FootingRow].Y;
        const int32 Lead = FMath::Abs(Across) > 20.0 ? (Across < 0.0 ? 0 : 1) : NextLeadingFoot;
        NextLeadingFoot = 1 - Lead;
        for (int32 Side = 0; Side < 2; ++Side)
        {
            FFootStep& Step = FootSteps[Side];
            Step.Goal = FootingStances[Row].Boots[Side];
            if (bNewStance)
            {
                Step.Current = Step.Goal;
                Step.KneeDegrees = KneeBendDegrees;
                if (DeltaSeconds == 0.0 && Step.Goal.IsValid()) Step.Blend = 1.0;
            }
            Step.Start = Step.Current;
            if (!Step.Start.IsValid() && Step.Goal.IsValid())
            {
                if (Step.Start.BindPoint.IsNearlyZero())
                {
                    Step.Start.BindPoint = LegRigs[Side].Sole;
                    Step.Start.Point = Waist + Facing.RotateVector(Step.Start.BindPoint + FVector(9, Side == 0 ? -5 : 5, 0));
                    Step.Start.Rotation = Facing;
                }
            }
            Step.Delay = Side == Lead ? 0.0 : TrailingFootDelay;
        }
        FootStepTime = bNewStance ? FootSwingSeconds + TrailingFootDelay : 0.0;
        FootingRow = Row;
    }
    FootStepTime += DeltaSeconds;

    double Travel[2];
    bool Moving[2];
    for (int32 Side = 0; Side < 2; ++Side)
    {
        const FFootStep& Step = FootSteps[Side];
        Travel[Side] = FMath::Clamp((FootStepTime - Step.Delay) / FootSwingSeconds, 0.0, 1.0);
        Moving[Side] = Step.Goal.IsValid() && Travel[Side] > 0.0 && Travel[Side] < 1.0
            && !Step.Start.Point.Equals(Step.Goal.Point, 0.25);
    }
    const double PelvisTarget = Moving[0] == Moving[1] ? 0.0 : Moving[0] ? 3.0 : -3.0;
    PelvisShiftY = FMath::FInterpTo(PelvisShiftY, PelvisTarget, DeltaSeconds, 13.0);
    const FVector HipShift(0, PelvisShiftY, 0);
    const FTransform WaistToWorld(Facing, Waist);
    for (int32 Side = 0; Side < 2; ++Side)
    {
        FFootStep& Step = FootSteps[Side];
        FFerrataFootContact& Contact = FootContacts[Side];
        Contact = {};
        Step.Blend = FMath::FInterpConstantTo(Step.Blend, Step.Goal.IsValid() ? 1.0 : 0.0, DeltaSeconds, 10.0);
        if (!Step.Goal.IsValid())
        {
            Step.Current = {};
            continue;
        }

        Step.Current = Travel[Side] == 0.0 ? Step.Start : Step.Goal;
        const double Ease = FMath::SmoothStep(0.0, 1.0, Travel[Side]);
        if (Moving[Side])
        {
            const double Lift = FMath::Square(FMath::Sin(UE_DOUBLE_PI * Travel[Side]));
            const double Away = 10.0 + FMath::Min(11.0, FVector::Distance(Step.Start.Point, Step.Goal.Point) * 0.12);
            const FVector Arc(-Away, Side == 0 ? -3.5 : 3.5, 9.0);
            Step.Current.Point = FMath::Lerp(Step.Start.Point, Step.Goal.Point, Ease) + Facing.RotateVector(Arc) * Lift;
            Step.Current.Rotation = FQuat::Slerp(Step.Start.Rotation, Step.Goal.Rotation, Ease)
                * FQuat(FVector::RightVector, FMath::DegreesToRadians(-14.0 * Lift));
            Step.Current.BindPoint = FMath::Lerp(Step.Start.BindPoint, Step.Goal.BindPoint, Ease);
            Step.Current.Row = INDEX_NONE;
            const double Clearance = BootRockClearance(Side, PlaceSegment(Step.Current.BindPoint, Step.Current.Point, Step.Current.Rotation));
            Step.Current.Point -= Facing.GetForwardVector() * FMath::Clamp(1.0 - Clearance, 0.0, 18.0);
        }
        const FBootPlant Intended = Step.Current;
        const FVector LocalSole = WaistToWorld.InverseTransformPosition(Intended.Point);
        const FQuat LocalRotation = Facing.Inverse() * Intended.Rotation;
        const auto Pose = [&](double Angle) { return SolveLeg(Side, HipShift, LocalSole, Intended.BindPoint, LocalRotation, Angle); };
        Step.Leg = Pose(Step.KneeDegrees);
        double Clearance = TrouserRockClearance(Side, Step.Leg, WaistToWorld);
        const double RestAngle = FMath::FInterpTo(Step.KneeDegrees, KneeBendDegrees, DeltaSeconds, 6.0);
        if (Clearance < 1.5 || !FMath::IsNearlyEqual(RestAngle, Step.KneeDegrees, 0.05))
        {
            for (const double Bend : {RestAngle, 66.0, 96.0, 126.0, 150.0})
            {
                const FArticulatedLeg Candidate = Pose(Bend);
                const double Gap = TrouserRockClearance(Side, Candidate, WaistToWorld);
                if (Gap >= 1.5 || Gap > Clearance)
                {
                    Step.Leg = Candidate;
                    Clearance = Gap;
                    Step.KneeDegrees = Bend;
                }
                if (Gap >= 1.5) break;
            }
        }
        Contact.Sole = WaistToWorld.TransformPosition(Step.Leg.Sole);
        Step.Current.Point = Contact.Sole;
        Contact.Support = Intended.Point;
        Contact.SupportRow = Intended.Row;
        Contact.bRock = Intended.bRock;
        Contact.RockClearanceCm = FMath::Min(Clearance, BootRockClearance(Side, Step.Leg.Boot * WaistToWorld));
        Contact.bPlanted = Intended.IsValid() && Step.Blend >= 1.0 && Contact.Sole.Equals(Contact.Support, 0.35);
        if (!Contact.bPlanted) Step.Current.Row = INDEX_NONE;
    }
}
