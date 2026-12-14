#pragma once

#include <string_view>

#include "dsee_wire.h"

namespace stage1 {

static_assert(sizeof(DseeStatusV1) == 24 && sizeof(DseeSetV1) == 16);
static_assert(sizeof(TuneGainCompV1) == 8 && sizeof(TunePlaycountResetV1) == 16);

enum class DseeAvailability { Unavailable, Stock, Transport, Invalid, Supported };
enum class TestProfile { Absent, Override, Unreadable };

struct DseeProfile {
    unsigned enabled = 0, mode = 1;
};

struct DseeView {
    DseeStatusV1 status{};
    unsigned mode = 1;
    DseeAvailability availability = DseeAvailability::Unavailable;

    bool available() const { return availability == DseeAvailability::Supported; }
    bool active() const { return available() && status.effective_state == 1; }
    bool iconAnimated() const { return available() && status.requested_enabled && status.effective_state != 0; }
};

constexpr bool supportsDseeMode(const DseeStatusV1& status, unsigned mode) {
    return mode < 2 && (status.supported_modes & (1u << mode));
}

constexpr bool validDseeStatus(const DseeStatusV1& status) {
    return status.version == 1 && !(status.supported_modes & ~3u)
        && status.requested_enabled <= 1 && supportsDseeMode(status, status.requested_mode)
        && status.effective_state <= 2 && (status.effective_state == 0 ? status.effective_mode == DseeNoMode
            : supportsDseeMode(status, status.effective_mode));
}

constexpr DseeAvailability dseeFailure(DseeReply reply) {
    if (reply.kind == DseeReplyService && reply.result == DseeUnknownCommand)
        return DseeAvailability::Stock;
    return reply.kind == DseeReplyTransport ? DseeAvailability::Transport : DseeAvailability::Invalid;
}

constexpr bool validGain(DseeReply reply, TuneGainCompV1 gain) {
    return reply.kind == DseeReplyOk && gain.version == TuneStage4Version && gain.enabled <= 1;
}

constexpr bool validReset(DseeReply reply, TunePlaycountResetV1 reset) {
    return reply.kind == DseeReplyOk && reset.version == TuneStage4Version && reset.phase <= TuneResetFailed
        && (reset.ticket == 0) == (reset.phase == TuneResetIdle)
        && (reset.result != 0) == (reset.phase == TuneResetFailed);
}

constexpr unsigned preferredMode(const DseeStatusV1& status, unsigned mode) {
    return supportsDseeMode(status, mode) ? mode : status.requested_mode;
}

constexpr bool shouldRestoreDsee(DseeStatusV1 status, DseeProfile profile, TestProfile test) {
    return !status.requested_enabled && profile.enabled == 1 && supportsDseeMode(status, profile.mode)
        && test == TestProfile::Absent;
}

inline constexpr unsigned DseeTestLimit = 512;

inline bool validTestProfile(std::string_view text) {
    // Same grammar as 3A's dsee_control.cpp. Only a complete test profile
    // can take priority over the saved overlay profile at module startup.
    if (text.size() > DseeTestLimit)
        return false;
    if (text.starts_with("\xef\xbb\xbf"))
        text.remove_prefix(3);
    const auto trim = [](std::string_view value) {
        constexpr std::string_view spaces = " \t\r";
        const auto first = value.find_first_not_of(spaces);
        return first == value.npos ? std::string_view{} : value.substr(first, value.find_last_not_of(spaces) - first + 1);
    };
    bool section = false;
    unsigned fields = 0;
    while (!text.empty()) {
        const auto end = text.find('\n');
        const auto line = trim(text.substr(0, end));
        text.remove_prefix(end == text.npos ? text.size() : end + 1);
        if (line.empty() || line.front() == ';' || line.front() == '#')
            continue;
        if (!section && line == "[dsee]") {
            section = true;
            continue;
        }
        const auto equal = line.find('=');
        if (!section || equal == line.npos)
            return false;
        const auto key = trim(line.substr(0, equal)), value = trim(line.substr(equal + 1));
        unsigned field = 0;
        if ((key == "enabled" || key == "mode") && (value == "0" || value == "1"))
            field = key == "enabled" ? 1 : 2;
        else if (key == "headroom" && (value == "none" || value == "knee" || value == "pre3_knee" || value == "pre3_knee_post5"))
            field = 4;
        if (!field || (fields & field))
            return false;
        fields |= field;
    }
    return fields == 7;
}

} // namespace stage1
