#pragma once
#include <flint/core.h>
void displayBegin();
void displayScene(flint::Core &core, const FlintRender::Scene &scene);
void displayRecovery(const char *message);
void displayDiagnostics(flint::Values &values);

// Core-task controls for the physical panel and its PWM backlight.
flint::Error displayBrightness(unsigned percent);
bool displayDim(bool dimmed);
bool displayOff();
bool displayVisible();
bool displayInRecovery();
