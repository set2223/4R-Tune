#include "game_name.hpp"
#include "startup_log.hpp"
#include "utf8.hpp"

#include <algorithm>
#include <cstring>
#include <memory>

namespace stage1 {

void readGameName(u64 pid, char* output, size_t capacity) {
    if (!capacity)
        return;
    output[0] = 0;
    if (!pid)
        return;

    u64 program = 0;
    Result rc = pminfoInitialize();
    logLine("game title PID=0x%llX pminfoInitialize Result=0x%08X",
        static_cast<unsigned long long>(pid), rc);
    if (R_FAILED(rc))
        return;
    rc = pminfoGetProgramId(&program, pid);
    pminfoExit();
    logLine("game title ProgramID=0x%016llX pminfoGetProgramId Result=0x%08X",
        static_cast<unsigned long long>(program), rc);
    if (R_FAILED(rc) || !program)
        return;

    rc = nsInitialize();
    logResult("game title nsInitialize", rc);
    if (R_FAILED(rc))
        return;
    // The full IPC extent includes 128 KiB for the optional JPEG. The
    // worker borrows this buffer only for the lookup and never decodes it.
    const std::unique_ptr<NsApplicationControlData> data(new (std::nothrow) NsApplicationControlData);
    if (!data) {
        logLine("game title allocation failed bytes=%u", unsigned(sizeof(NsApplicationControlData)));
        nsExit();
        return;
    }

    u64 bytes = 0;
    rc = nsGetApplicationControlData(NsApplicationControlSource_Storage, program,
        data.get(), sizeof(*data), &bytes);
    logLine("game title nsGetApplicationControlData (Storage) Result=0x%08X bytes=%llu capacity=%u",
        rc, static_cast<unsigned long long>(bytes), unsigned(sizeof(*data)));
    if (R_SUCCEEDED(rc) && bytes >= sizeof(data->nacp) && bytes <= sizeof(*data)) {
        NacpLanguageEntry* language = nullptr;
        const auto languageRc = nacpGetLanguageEntry(&data->nacp, &language);
        logResult("game title nacpGetLanguageEntry", languageRc);
        if (R_FAILED(languageRc) || !language || !language->name[0]) {
            auto& entries = data->nacp.lang;
            const auto first = std::find_if(std::begin(entries), std::end(entries),
                [](const auto& entry) { return entry.name[0] != 0; });
            language = first == std::end(entries) ? nullptr : first;
        }
        if (language) {
            const auto* end = std::find(std::begin(language->name), std::end(language->name), '\0');
            const std::string_view name(language->name, end - language->name);
            size_t copied = 0;
            while (copied < name.size()) {
                const auto next = utf8Next(name, copied).next;
                if (next >= capacity)
                    break;
                copied = next;
            }
            std::memcpy(output, name.data(), copied);
            output[copied] = '\0';
        }
    }
    nsExit();
    logLine("game title name=%.220s", output[0] ? output : "<unavailable>");
}

}
