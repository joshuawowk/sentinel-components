/* The one register field crypto_clock.c writes, as a call that test_crypto_clock.c sees. */
#pragma once
void fake_set(const char *reg, const char *field, unsigned v);
#define REG_SET_FIELD(r, f, v) fake_set(#r, #f, v)
