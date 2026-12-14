#pragma once
#include <switch.h>

struct NWindow;
enum PlServiceType { PlServiceType_User };
enum PlSharedFontType { PlSharedFontType_Standard, PlSharedFontType_NintendoExt };
struct PlFontData {
    const void* address;
    unsigned size, type;
};
Result plInitialize(PlServiceType);
void plExit();
Result plGetSharedFontByType(PlFontData*, PlSharedFontType);
