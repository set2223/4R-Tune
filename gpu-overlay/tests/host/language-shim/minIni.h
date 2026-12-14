#pragma once

int ini_gets(const char* section, const char* key, const char* fallback,
    char* value, int capacity, const char* path);
