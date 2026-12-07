
#pragma once

#include <Windows.h>

#include "time_type.hpp"

//-----------------------------//
//          Functions          //
//-----------------------------//

DWORD getHighestRefreshRate();
TimeType getInitTime();
TimeType getTime();
void initTimeUtil();
// Sleeps for about `microseconds`, using a high-resolution timer where available (Windows 10 1803+)
void sleepMicroseconds(TimeType microseconds);
