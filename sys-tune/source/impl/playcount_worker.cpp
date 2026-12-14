#include "playcount_worker.hpp"
#include "playcount_store.hpp"
#include "../tune_result.hpp"

namespace tune::counts {
namespace {

PendingCounts pending;
std::atomic<bool> ready{};
std::atomic<uint32_t> requested{}, completed{}, result{};
uint32_t recovery_epoch = UINT32_MAX; // Owned by the SD worker.
std::atomic<uint32_t> written{}, errors{}, old_epoch{};

}

void SetWorkerReady(bool value) {
    ready.store(value);
}

void Credit(std::string_view path) {
    if (ready.load(std::memory_order_relaxed)) {
        pending.Push(path, requested.load(std::memory_order_acquire));
    }
}

Result GetReset(TunePlaycountResetV1& out) {
    R_UNLESS(ready.load(), FileOpenFailure);
    const auto ticket = requested.load();
    const bool done = ticket == completed.load(std::memory_order_acquire);
    const auto rc = done ? result.load(std::memory_order_relaxed) : 0;
    out = {TuneStage4Version, ticket, !ticket ? TuneResetIdle : !done ? TuneResetPending :
           rc ? TuneResetFailed : TuneResetDone, rc};
    return 0;
}

Result RequestReset(uint32_t& ticket) {
    R_UNLESS(ready.load(), FileOpenFailure);
    ticket = requested.load();
    if (ticket == completed.load(std::memory_order_acquire)) {
        ++ticket;
        if (!ticket) {
            ++ticket;
        }
        requested.store(ticket, std::memory_order_release);
    }
    return 0;
}

void ProcessEvents(FsFileSystem* sd) {
    const auto epoch = requested.load(std::memory_order_acquire);
    if (epoch != completed.load(std::memory_order_relaxed)) {
        const Result rc = sd ? StoreReset(*sd) : FileOpenFailure;
        if (R_FAILED(rc)) {
            ++errors;
        }
        result.store(rc, std::memory_order_relaxed);
        completed.store(epoch, std::memory_order_release);
        return;
    }
    if (sd && recovery_epoch != epoch && R_SUCCEEDED(RecoverReset(*sd))) {
        recovery_epoch = epoch;
    }
    Event event;
    for (unsigned n = 0; n < 2 && pending.Pop(event); ++n) {
        if (event.epoch != epoch || requested.load(std::memory_order_acquire) != epoch) {
            ++old_epoch;
        } else if (sd && R_SUCCEEDED(StoreCount(*sd, event.path))) {
            ++written;
        } else {
            ++errors;
        }
    }
}

Counters Diagnostics() {
    return {written.load(), errors.load(), old_epoch.load(), pending.Lost()};
}

}
