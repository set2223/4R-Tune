#include <switch.h>
using s8 = int8_t;
#include <switch/nacp.h>
#include <cassert>
#include <cstdio>
#include <cstring>

enum NsApplicationControlSource { NsApplicationControlSource_Storage = 1 };
struct NsApplicationControlData { NacpStruct nacp; u8 icon[0x20000]; };

namespace {
constexpr u64 Pid = 0x8d, Program = 0x0100000012340000;
Result infoInit, infoGet, nsInit, nsGet, langGet;
int infoSessions, nsSessions, preferred = 9;
bool names = true;
u64 responseSize = sizeof(NsApplicationControlData);
}

Result pminfoInitialize() { infoSessions += infoInit == 0; return infoInit; }
Result pminfoGetProgramId(u64* id, u64 pid) {
    assert(infoSessions == 1 && pid == Pid);
    *id = Program;
    return infoGet;
}
void pminfoExit() { assert(infoSessions-- == 1); }
Result nsInitialize() { nsSessions += nsInit == 0; return nsInit; }
void nsExit() { assert(nsSessions-- == 1); }
Result nsGetApplicationControlData(NsApplicationControlSource source, u64 program,
    NsApplicationControlData* buffer, size_t size, u64* bytes) {
    assert(nsSessions == 1 && !infoSessions && program == Program);
    assert(source == NsApplicationControlSource_Storage && size == 0x24000);
    std::memset(buffer, 0, size);
    if (names) {
        std::strcpy(buffer->nacp.lang[0].author, "Author only");
        std::strcpy(buffer->nacp.lang[3].name, "Game Name");
        std::strcpy(buffer->nacp.lang[9].name, "Игра");
    }
    *bytes = responseSize;
    return nsGet;
}
Result nacpGetLanguageEntry(NacpStruct* nacp, NacpLanguageEntry** language) {
    *language = &nacp->lang[preferred];
    return langGet;
}

#include "../../source/game_name.cpp"
namespace stage1 {
void logLine(const char*, ...) {}
void logResult(const char*, Result) {}
}

int main() {
    char name[16];
    const auto lookup = [&](const char* expected, size_t size = sizeof(name)) {
        stage1::readGameName(Pid, name, size);
        assert(!std::strcmp(name, expected) && infoSessions == 0 && nsSessions == 0);
    };
    lookup("Игра");
    lookup("И", 4); // no partial UTF-8 character
    preferred = 0; lookup("Game Name");
    preferred = 9; langGet = 4; lookup("Game Name");
    names = false; lookup("");
    names = true; responseSize = sizeof(NacpStruct) - 1; lookup("");
    responseSize = sizeof(NsApplicationControlData) + 1; lookup("");
    responseSize = sizeof(NacpStruct); lookup("Game Name");
    nsGet = 3; lookup("");
    nsInit = 2; lookup("");
    infoGet = 5; lookup("");
    infoInit = 6; lookup("");
    stage1::readGameName(0, nullptr, 0);
    std::puts("Game title: PID/ProgramID, NS storage and full mapped size, language fallback, errors and UTF-8 PASS");
}
