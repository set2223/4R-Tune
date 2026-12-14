#pragma once

#include <switch.h>

namespace stage1 {

void openStartupLog();
void closeStartupLog();
void deferSdLog(bool defer);
bool sdLogEnabled();
void logLine(const char* format, ...) __attribute__((format(printf, 1, 2)));
void logResult(const char* operation, Result result);
void logAbort(Result result, const char* operation, bool recovery);

} // namespace stage1
