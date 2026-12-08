// Stub for pico-infones' optional CPU-time meter (pico_lib not vendored).
#pragma once
#include <stdint.h>
namespace util {
inline void WorkMeterMark(uint32_t) {}
inline void WorkMeterReset() {}
template <class F> inline void WorkMeterEnum(int, int, F) {}
}
