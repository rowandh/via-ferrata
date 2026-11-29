#pragma once

#include "CoreMinimal.h"
#include "GameFramework/HUD.h"
#include "FerrataHUD.generated.h"

class AFerrataPawn;
class UFerrataProgress;
class UFont;

UCLASS()
class VIAFERRATA_API AFerrataHUD : public AHUD
{
    GENERATED_BODY()
public:
    virtual void DrawHUD() override;

private:
    float UIScale = 1;
    FVector2D Origin = FVector2D::ZeroVector;
    UFont* Font = nullptr;
    UPROPERTY(Transient)
    TObjectPtr<UFont> ArcadeFont;
    void Box(float X, float Y, float W, float H, FLinearColor Color);
    void Line(float X1, float Y1, float X2, float Y2, FLinearColor Color, float Width = 1);
    void Label(const FString& Text, float X, float Y, float Size, FLinearColor Color, bool bCentered = false);
    void ArcadeLabel(const FString& Text, float X, float Y, float Size, float MaxWidth, FLinearColor Color);
    void Wrapped(const FString& Text, float X, float Y, float Width, float Size, FLinearColor Color);
    void Panel(float X, float Y, float W, float H, FLinearColor Accent);
    void MenuBackground();
    void Region(const UFerrataProgress& Progress);
    void Courses(const AFerrataPawn& Pawn, const UFerrataProgress& Progress);
    void Climbing(const AFerrataPawn& Pawn);
    void Overlay(const AFerrataPawn& Pawn, const UFerrataProgress& Progress, bool bPaused);
};
