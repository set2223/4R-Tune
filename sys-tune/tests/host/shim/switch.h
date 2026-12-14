#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef uint32_t u32;
typedef uint32_t Result;
typedef enum { PscPmModuleId_Audio = 28 } PscPmModuleId;
typedef struct PscPmModule PscPmModule;
Result pscmGetPmModule(PscPmModule*, PscPmModuleId, const u32*, size_t, bool);
