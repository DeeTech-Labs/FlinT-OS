#pragma once
#include <cstdint>

// Core-side queue drain; I2C belongs exclusively to the hardware worker.
bool touchBegin();
bool touchReady();
void touchMaintain();
void touchInterrupt();
uint64_t touchNextWake();

// Only present when the selected board configures a touch controller.
// Core-only snapshot for deferring optional work while input is active.
bool touchBusy();
// Core task only. On resume the worker must observe a release before accepting a tap.
enum class TouchMode { active, wakeOnly, blocked };
void touchSetMode(TouchMode mode);
bool touchTakeDoubleTap();
// Core publishes the runtime selected by tick before painting the first frame.
void touchPublishGeneration();
struct TouchQueueStats {
    uint32_t coalesced{}, overflows{};
};
TouchQueueStats touchQueueStats();
bool touchWorkerBegin();
void touchWorkerMaintain(uint64_t at);
void touchWorkerInterrupt();
uint64_t touchWorkerNextWake();
