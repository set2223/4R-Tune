#pragma once

#include <cstdint>

using u64 = std::uint64_t;
using Result = std::uint32_t;

enum SetLanguage { SetLanguage_JA = 0, SetLanguage_ENUS = 1, SetLanguage_RU = 10 };
constexpr bool R_SUCCEEDED(Result rc) { return rc == 0; }

Result setInitialize();
Result setGetSystemLanguage(u64* code);
Result setMakeLanguage(u64 code, SetLanguage* language);
void setExit();
