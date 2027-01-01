// The slow part of checking a PIN, tied to this one chip. No hardware calls here:
// tools/host_tests/test_pin_stretch.c runs it with a software HMAC.
#pragma once

#include <stdbool.h>
#include <stdint.h>

// HMAC-SHA256 of 32 bytes with a key that can't be read, only used (the chip's).
typedef bool (*chip_hmac_t)(void *ctx, const uint8_t in[32], uint8_t out[32]);

#define PIN_ROUNDS_MIN 2000u
#define PIN_ROUNDS_MAX 1000000u

// x = chip(x), `rounds` times. Each step needs the one before and the chip, so
// guesses can't be split up or moved to another computer.
bool pin_stretch(chip_hmac_t chip, void *ctx, const uint8_t in[32], uint32_t rounds, uint8_t out[32]);

// How many rounds take `want_ms`, when `tried` rounds took `took_us`.
uint32_t pin_rounds_for(uint32_t tried, uint64_t took_us, uint32_t want_ms);
