#include "listening.hpp"
#include "playcount_fs.hpp"
#include "playcount_store.hpp"
#include "playcount_worker.hpp"

#include <cassert>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

using namespace tune::counts;
using namespace tune::impl;

namespace {
using Files = std::map<std::string, std::string>;
Files disk, durable;
FsFileSystem sd;
constexpr Result Failure = MAKERESULT(2, 99);
int calls = 0, fail = 0;
bool Fault() { return ++calls == fail; }

std::string snapshot() {
    FsFile file{};
    bool opened{};
    assert(OpenSnapshot(sd, file, opened) == 0);
    if (!opened)
        return {};
    const std::string text = *static_cast<std::string*>(file.stream);
    fsFileClose(&file);
    return text;
}

void reset_disk(Files state = {}) {
    disk = durable = std::move(state);
    calls = fail = 0;
}

void listening() {
    static_assert(ListenThreshold(60 * 44100, 44100) == 2880000);
    static_assert(ListenThreshold(60 * 48000 - 1, 48000) == 2160000);
    static_assert(ListenThreshold(0, 48000) == 2880000 && ListenThreshold(123, 0) == 2880000);
    static_assert(ListenThreshold(1, 44100) == 1);
    static_assert(ListenThreshold(44101, 44100) == 36001);
    static_assert(ListenThreshold(60 * 96000 - 1, 96000) == 2160000);
    Listening<5> sessions;
    PlayedRanges<4> output;
    std::vector<std::string> counts;
    const auto played = [&](u64 id, u32 frames) {
        sessions.Played(id, frames, [&](const char* path) { counts.emplace_back(path); });
    };
    const auto begin = [&](u64 id) {
        sessions.Begin(id, "/一.wav", 8, 48000, [&](u64 i) { return output.Uses(i); });
    };
    begin(1);
    output.Rebase(400, true);
    output.Append(1, 8, 2, 6); // 75% threshold is 6 frames after padding.
    assert(output.Observe(407, played) && counts.empty());
    assert(output.Observe(407, played) && counts.empty()); // paused, unchanged hardware
    output.Rebase(1000, true); // Seek drops one pending frame without credit.
    begin(1); // retains five frames
    output.Append(1, 4, 0, 4);
    assert(output.Observe(1001, played) && counts.size() == 1);
    begin(2); // Repeat One, same path but new session
    output.Append(2, 8, 0, 8);
    assert(output.Observe(1009, played) && counts.size() == 1);
    assert(output.Observe(1010, played) && counts.size() == 2);
    assert(!output.Observe(1234, played)); // implausible jump, unattributed
    assert(counts.size() == 2 && !output.Ready());
    output.Rebase(0, true); // new AudioOut session
    output.Append(2, 1, 0, 1);
    assert(output.Observe(1, played) && counts.size() == 2);
}

void full_table() {
    reset_disk();
    assert(StoreCount(sd, "/new.wav") == 0 && snapshot() == "1\t1\tsdmc" ":/new.wav\n");
    assert(StoreCount(sd, "/new.wav") == 0 && snapshot() == "2\t2\tsdmc" ":/new.wav\n");
    assert(StoreCount(sd, "/a\tb.wav") != 0 && StoreCount(sd, "/a/../b.wav") != 0);
    Row row;
    assert(!Decode("1\t4\tsdmc" ":/x.wav\r", row));
    assert(!Decode("18446744073709551616\t1\tsdmc" ":/x.wav", row));
    assert(!Decode("1\t1\tsdmc" ":/\xed\xa0\x80.wav", row));
    assert(Decode("5\t18\tsdmc" ":/Музыка/曲.mp3", row));
    std::string full;
    for (int i = 1; i <= 256; ++i) {
        full += std::to_string(i <= 2 ? 1 : 99) + '\t' + std::to_string(i) +
                "\tsdmc" ":/" + std::string(240, 'a') + std::to_string(i) + ".wav\n";
    }
    reset_disk({{MainPath, full}});
    assert(StoreCount(sd, "/top.wav") == 0);
    const auto after = snapshot();
    assert(std::count(after.begin(), after.end(), '\n') == 256);
    assert(!after.starts_with("1\t1\t") && after.starts_with("1\t2\t"));
    assert(after.ends_with("1\t257\tsdmc" ":/top.wav\n"));
    reset_disk({{MainPath, "1\t18446744073709551615\tsdmc" ":/x.wav\n"}});
    assert(StoreCount(sd, "/x.wav") != 0);
}

void transactions() {
    const std::string old = "3\t12\tsdmc" ":/a.wav\n";
    const std::string expected = "4\t13\tsdmc" ":/a.wav\n";
    const Files start{{MainPath, old}, {BackPath, "2\t11\tsdmc" ":/a.wav\n"}};
    for (int point = 1; point <= 30; ++point) {
        reset_disk(start);
        fail = point;
        const auto rc = StoreCount(sd, "/a.wav");
        fail = 0;
        const auto live = snapshot();
        assert(live == old || live == expected);
        if (!rc)
            assert(live == expected);
        disk = durable; // power loss at last successful filesystem commit
        const auto restarted = snapshot();
        assert(restarted == old || restarted == expected);
    }
    for (int point = 1; point <= 24; ++point) {
        reset_disk(start);
        fail = point;
        const auto rc = StoreReset(sd);
        fail = 0;
        const bool marker = disk.contains(ResetPath) || durable.contains(ResetPath);
        if (marker || !rc)
            assert(snapshot().empty());
        disk = durable;
        if (disk.contains(ResetPath)) {
            assert(snapshot().empty());
            assert(RecoverReset(sd) == 0);
        }
        if (!rc || durable.at(MainPath).empty()) {
            assert(snapshot().empty());
            assert(disk.contains(MainPath) && !disk.contains(BackPath) && !disk.contains(ResetPath));
        } else {
            assert(snapshot() == old);
        }
    }
}

void queued_reset() {
    reset_disk();
    SetWorkerReady(true);
    Credit("/old.wav");
    ProcessEvents(&sd);
    Credit("/queued.wav");
    uint32_t ticket = 0, duplicate = 0;
    assert(RequestReset(ticket) == 0 && ticket != 0);
    assert(RequestReset(duplicate) == 0 && duplicate == ticket);
    Credit("/after.wav");
    ProcessEvents(&sd);
    TunePlaycountResetV1 status{};
    assert(GetReset(status) == 0 && status.phase == TuneResetDone && snapshot().empty());
    disk = durable;
    assert(snapshot().empty());
    ProcessEvents(&sd);
    assert(snapshot() == "1\t1\tsdmc" ":/after.wav\n" && Diagnostics().old_epoch == 1);
    for (unsigned i = 0; i <= PendingCounts::Capacity; ++i)
        Credit("/no-sd.wav");
    assert(Diagnostics().overflow == 1);
    assert(RequestReset(ticket) == 0);
    ProcessEvents(nullptr);
    assert(GetReset(status) == 0 && status.ticket == ticket && status.phase == TuneResetFailed);
    assert(snapshot() == "1\t1\tsdmc" ":/after.wav\n");
    for (unsigned i = 0; i < PendingCounts::Capacity; ++i)
        ProcessEvents(&sd);
    assert(Diagnostics().old_epoch == 1 + PendingCounts::Capacity);
    assert(RequestReset(ticket) == 0);
    ProcessEvents(&sd);
    assert(GetReset(status) == 0 && status.phase == TuneResetDone);
}
}

Result fsFsGetEntryType(FsFileSystem*, const char* path, FsDirEntryType* type) {
    if (Fault())
        return Failure;
    *type = FsDirEntryType_File;
    return disk.contains(path) ? 0 : Missing;
}
Result fsFsCreateDirectory(FsFileSystem*, const char*) { return Fault() ? Failure : 0; }
Result fsFsCreateFile(FsFileSystem*, const char* path, s64 bytes, u32) {
    if (Fault())
        return Failure;
    assert(!disk.contains(path));
    disk[path].resize(bytes);
    return 0;
}
Result fsFsDeleteFile(FsFileSystem*, const char* path) {
    return Fault() ? Failure : disk.erase(path) ? 0 : Missing;
}
Result fsFsRenameFile(FsFileSystem*, const char* from, const char* to) {
    if (Fault())
        return Failure;
    auto node = disk.extract(from);
    assert(!node.empty() && !disk.contains(to));
    node.key() = to;
    disk.insert(std::move(node));
    return 0;
}
Result fsFsCommit(FsFileSystem*) {
    if (Fault())
        return Failure;
    durable = disk;
    return 0;
}
Result fsFsOpenFile(FsFileSystem*, const char* path, u32, FsFile* file) {
    if (Fault())
        return Failure;
    auto at = disk.find(path);
    if (at == disk.end())
        return Missing;
    file->stream = &at->second;
    return 0;
}
Result fsFileRead(FsFile* file, s64 offset, void* dst, u64 size, u32, u64* bytes) {
    if (Fault())
        return Failure;
    auto& data = *static_cast<std::string*>(file->stream);
    *bytes = data.copy(static_cast<char*>(dst), size, offset);
    return 0;
}
Result fsFileWrite(FsFile* file, s64 offset, const void* data, u64 size, u32) {
    if (Fault())
        return Failure;
    auto& value = *static_cast<std::string*>(file->stream);
    assert(static_cast<u64>(offset) == value.size());
    value.append(static_cast<const char*>(data), size);
    return 0;
}
Result fsFileFlush(FsFile*) { return Fault() ? Failure : 0; }
Result fsFileGetSize(FsFile* file, s64* size) {
    if (Fault())
        return Failure;
    *size = static_cast<std::string*>(file->stream)->size();
    return 0;
}
void fsFileClose(FsFile* file) { file->stream = nullptr; }

int main() {
    listening();
    full_table();
    transactions();
    queued_reset();
    std::puts("Playcounts: 60s/75%, pause/seek/partial/Repeat, bounded TSV, faults, reboot, queued reset PASS");
}
