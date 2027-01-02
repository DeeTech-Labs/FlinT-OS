#pragma once
#include <flint/core.h>
void displayBegin();
bool displaySafeStartPrompt();
void displayScene(flint::Core &core, const FlintRender::Scene &scene);
void displayRecovery(const char *message);
void displayDiagnostics(flint::Values &values);

// Core-task controls for the physical panel and its PWM backlight.
flint::Error displayBrightness(unsigned percent);
inline constexpr unsigned DisplayDimSteps = 8;
bool displayDim(unsigned step);
// First later step with a different integer PWM level, or DisplayDimSteps + 1.
unsigned displayNextDimStep();
bool displayOff();
bool displayVisible();
bool displayInRecovery();
