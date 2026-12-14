#include <switch.h>

/* The service accepts a u32 ID. Use C's enum conversion for the custom ID. */
Result tuneGetSleepPmModule(PscPmModule* module, u32 id) {
    /* Declare the audio service as this module's power dependency. */
    const u32 dependencies[] = {PscPmModuleId_Audio};
    return pscmGetPmModule(module, (PscPmModuleId)id, dependencies, 1, true);
}
