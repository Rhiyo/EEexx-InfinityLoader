#pragma once

// Microseconds. Kept separate from time_util.hpp (which needs <Windows.h>) so platform-independent code, such as
// FramePacer and its tests, can use it.
typedef long long TimeType;

constexpr TimeType MICROSECONDS_PER_SECOND = 1000000;
