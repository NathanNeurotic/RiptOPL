#pragma once
#include <tamtypes.h>

// Simulated EE bus timer; host delays advance it without sleeping.
constexpr u64 kBUSCLK = 147456000;
inline u64 hostBusTicks = 0;
static inline u64 GetTimerSystemTime() { return hostBusTicks; }
