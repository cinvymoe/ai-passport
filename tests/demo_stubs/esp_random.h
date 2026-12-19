#pragma once

// Deterministic stand-in for ESP-IDF's esp_random.h (demo_mahjong.c resolves
// it via __has_include when compiling on the host with -Itests/demo_stubs).
// Only the page runtime test includes this; tids stay reproducible.

#include <stdint.h>

static inline uint32_t esp_random(void)
{
    static uint32_t test_random_state = 0xA5A50001u;
    test_random_state += 0x9E3779B9u; /* splitmix-style step, no deps */
    return test_random_state;
}
