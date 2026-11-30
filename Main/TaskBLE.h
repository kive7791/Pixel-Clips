#pragma once
#include <Arduino.h>
void taskBleBegin();
void taskBleUpdate();
bool taskViewVisible();
void taskToggleView();
void taskNextPage();
uint8_t taskCount();
uint8_t taskDoneCount();
uint8_t taskPage();
const char *taskText(uint8_t index);
bool taskIsDone(uint8_t index);

// Changes when a committed task list or displayed task page changes.
uint32_t taskDisplayRevision();
