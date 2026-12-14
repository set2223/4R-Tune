#include "../../source/i18n.hpp"
#include "../../source/startup_log.hpp"
#include <minIni.h>

#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <string_view>

namespace {

using stage1::UiLanguage;
constexpr Result failure = 0x1234;
constexpr u64 code = 0x12345678;
enum class FailAt { None, Init, Get, Make };

std::string calls, log;
std::string_view overrideValue;
SetLanguage systemLanguage;
FailAt failAt;
bool debug;

void check(std::string_view value, SetLanguage system, FailAt fail, UiLanguage expected,
    std::string_view expectedCalls, std::string_view expectedLog, bool debugFlag = true) {
    calls.clear();
    log.clear();
    overrideValue = value;
    systemLanguage = system;
    failAt = fail;
    debug = debugFlag;
    assert(stage1::readUiLanguage() == expected);
    assert(calls == expectedCalls);
    assert(log == expectedLog);
}

} // namespace

int ini_gets(const char* section, const char* key, const char* fallback,
    char* value, int capacity, const char* path) {
    assert(std::string_view(section) == "appearance" && std::string_view(key) == "language");
    assert(std::string_view(path) == "/config/sys-tune/ui.ini" && !*fallback);
    calls += 'r';
    const auto v = overrideValue.empty() ? std::string_view(fallback) : overrideValue;
    return std::snprintf(value, capacity, "%.*s", int(v.size()), v.data());
}

Result setInitialize() {
    calls += 'i';
    return failAt == FailAt::Init ? failure : 0;
}

Result setGetSystemLanguage(u64* out) {
    calls += 'g';
    *out = code;
    return failAt == FailAt::Get ? failure : 0;
}

Result setMakeLanguage(u64 value, SetLanguage* out) {
    assert(value == code);
    calls += 'm';
    *out = systemLanguage;
    return failAt == FailAt::Make ? failure : 0;
}

void setExit() { calls += 'x'; }

namespace stage1 {

bool sdLogEnabled() { return debug; }
void logLine(const char* format, ...) {
    assert(log.empty());
    char message[128];
    std::va_list args;
    va_start(args, format);
    std::vsnprintf(message, sizeof(message), format, args);
    va_end(args);
    log = message;
}

} // namespace stage1

int main() {
    constexpr auto good = FailAt::None;
    constexpr char enSystem[] = "UI language source=system Result=0x00000000 language=en";
    constexpr char ruSystem[] = "UI language source=system Result=0x00000000 language=ru";
    constexpr char fallback[] = "UI language source=fallback Result=0x00001234 language=en";
    check("", SetLanguage_RU, good, UiLanguage::Ru, "rigmx", ruSystem);
    check("", SetLanguage_ENUS, good, UiLanguage::En, "rigmx", enSystem);
    check("", SetLanguage_JA, good, UiLanguage::En, "rigmx", enSystem);
    check("", SetLanguage_RU, FailAt::Init, UiLanguage::En, "ri", fallback);
    check("", SetLanguage_RU, FailAt::Get, UiLanguage::En, "rigx", fallback);
    check("", SetLanguage_RU, FailAt::Make, UiLanguage::En, "rigmx", fallback);
    check("en", SetLanguage_RU, FailAt::Init, UiLanguage::En, "r",
        "UI language source=ui.ini Result=0x00000000 language=en");
    check("ru", SetLanguage_JA, FailAt::Init, UiLanguage::Ru, "r",
        "UI language source=ui.ini Result=0x00000000 language=ru");
    check("auto", SetLanguage_RU, good, UiLanguage::Ru, "rigmx", ruSystem);
    check("broken", SetLanguage_RU, good, UiLanguage::Ru, "rigmx", ruSystem);
    check("en-extraneous-value", SetLanguage_RU, good, UiLanguage::Ru, "rigmx", "", false);
    std::puts("Language selection: system RU/ENUS/JA, all set failures, read-only INI en/ru/auto/invalid and debug gating PASS");
}
