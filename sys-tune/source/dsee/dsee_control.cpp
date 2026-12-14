#include "dsee_control.hpp"

#include <array>
#include <atomic>
#include <optional>

namespace tune::dsee {
namespace {

constexpr std::array headroom_names{"none", "knee", "pre3_knee", "pre3_knee_post5"};

constexpr uint32_t Encode(DseeRequest r) {
    return r.enabled | (r.mode << 1) | (r.headroom << 2);
}

constexpr DseeRequest Decode(uint32_t packed) {
    return {packed & 1u, (packed >> 1) & 1u, packed >> 2};
}

static_assert(std::atomic<uint32_t>::is_always_lock_free);
std::atomic<uint32_t> requested{Encode(DefaultRequest)};
std::atomic<uint32_t> effective{DseeBypass};
std::atomic<uint32_t> gain_comp{1};
std::optional<uint32_t> last_ini;

std::string_view Trim(std::string_view s) {
    constexpr std::string_view whitespace{" \t\r"};
    const auto first = s.find_first_not_of(whitespace);
    if (first == s.npos) {
        return {};
    }
    return s.substr(first, s.find_last_not_of(whitespace) - first + 1);
}

std::optional<DseeRequest> Parse(std::string_view text) {
    if (text.size() > IniMaxBytes) {
        return std::nullopt;
    }
    if (text.starts_with("\xEF\xBB\xBF")) {
        text.remove_prefix(3);
    }

    DseeRequest result{};
    bool section = false;
    unsigned fields = 0;
    while (!text.empty()) {
        const auto end = text.find('\n');
        const auto line = Trim(text.substr(0, end));
        text.remove_prefix(end == text.npos ? text.size() : end + 1);
        if (line.empty() || line.front() == ';' || line.front() == '#') {
            continue;
        }
        if (!section && line == "[dsee]") {
            section = true;
            continue;
        }

        const auto equal = line.find('=');
        if (!section || equal == line.npos) {
            return std::nullopt;
        }
        const auto key = Trim(line.substr(0, equal));
        const auto val = Trim(line.substr(equal + 1));
        unsigned field;
        if ((key == "enabled" || key == "mode") && (val == "0" || val == "1")) {
            if (key == "enabled") {
                field = 1;
                result.enabled = val == "1";
            } else {
                field = 2;
                result.mode = val == "1";
            }
        } else if (key == "headroom") {
            field = 4;
            for (result.headroom = 0; result.headroom < headroom_names.size(); ++result.headroom) {
                if (val == headroom_names[result.headroom]) {
                    break;
                }
            }
            if (result.headroom == headroom_names.size()) {
                return std::nullopt;
            }
        } else {
            return std::nullopt;
        }
        if (fields & field) {
            return std::nullopt;
        }
        fields |= field;
    }
    return fields == 7 ? std::optional(result) : std::nullopt;
}

}

DseeRequest Requested() {
    return Decode(requested.load());
}

StatusV1 Status() {
    const auto request = Requested();
    const uint32_t current = effective.load();
    const uint32_t state = current & 3u;
    return {Version, DseeSupportedModes, request.enabled, request.mode, state,
            state == DseeBypass ? DseeMode_None : current >> 2};
}

bool Set(const SetCommandV1& command) {
    if (command.version != Version || command.enabled > 1 || command.mode > DseeMode_F76 || command.reserved) {
        return false;
    }
    uint32_t current = requested.load();
    uint32_t next;
    do {
        next = (current & ~3u) | command.enabled | (command.mode << 1);
    } while (!requested.compare_exchange_weak(current, next));
    return true;
}

TuneGainCompV1 GainComp() {
    return {TuneStage4Version, gain_comp.load(std::memory_order_relaxed)};
}

bool SetGainComp(TuneGainCompV1 command) {
    if (command.version != TuneStage4Version || command.enabled > 1) {
        return false;
    }
    gain_comp.store(command.enabled, std::memory_order_relaxed);
    return true;
}

void PublishEffective(DseeEffective value) {
    effective.store(value.state == DseeBypass ? 0 : value.state | (value.mode << 2));
}

void ObserveIni(std::string_view text) {
    const auto parsed = Parse(text);
    if (parsed) {
        const uint32_t next = Encode(*parsed);
        if (last_ini != next) {
            last_ini = next;
            requested.store(next);
        }
    }
}

void ObserveMissingIni() {
    if (last_ini) {
        last_ini.reset();
        requested.store(Encode(DefaultRequest));
    }
}

const char* HeadroomName(uint32_t value) {
    return value < headroom_names.size() ? headroom_names[value] : "unknown";
}

}
