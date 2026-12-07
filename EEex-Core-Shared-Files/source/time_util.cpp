
#include "time_util.hpp"

//---------------------------//
//          Globals          //
//---------------------------//

TimeType numTicksInMicrosecond;
TimeType performanceFrequency = 1;
TimeType initTime;

//-----------------------------//
//          Functions          //
//-----------------------------//

DWORD getHighestRefreshRate()
{
	DWORD highestRefreshRate = 0;

	DISPLAY_DEVICE displayDevice;
	displayDevice.cb = sizeof(DISPLAY_DEVICE);

	DEVMODE devMode;
	devMode.dmSize = sizeof(DEVMODE);
	devMode.dmDriverExtra = 0;

	for (DWORD deviceIndex = 0; EnumDisplayDevices(NULL, deviceIndex, &displayDevice, 0); ++deviceIndex)
	{
		if ((displayDevice.StateFlags & DISPLAY_DEVICE_ACTIVE) == 0)
		{
			continue;
		}

		if (!EnumDisplaySettings(displayDevice.DeviceName, ENUM_CURRENT_SETTINGS, &devMode))
		{
			continue;
		}

		if (devMode.dmDisplayFrequency > highestRefreshRate)
		{
			highestRefreshRate = devMode.dmDisplayFrequency;
		}
	}

	return highestRefreshRate;
}

TimeType getInitTime()
{
	return initTime;
}

TimeType getTime()
{
	LARGE_INTEGER result;
	QueryPerformanceCounter(&result);
	// Split to avoid both overflow and losing precision when the counter frequency isn't a whole number of MHz
	return (result.QuadPart / performanceFrequency) * 1000000
		+ (result.QuadPart % performanceFrequency) * 1000000 / performanceFrequency;
}

void initTimeUtil()
{
	LARGE_INTEGER result;
	QueryPerformanceFrequency(&result);
	performanceFrequency = result.QuadPart;
	numTicksInMicrosecond = result.QuadPart / 1000000;
	initTime = getTime();
}

//////////////////////
// Precise sleeping //
//////////////////////

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

void sleepMicroseconds(const TimeType microseconds)
{
	if (microseconds <= 0)
	{
		return;
	}

	// A high-resolution waitable timer wakes within about 0.5 ms of the deadline, where Sleep() / SDL_Delay() round
	// to the system timer period (1 ms at best, 15.6 ms by default). Precise wakeups mean less time busy-waiting
	// before each frame. Only the main thread calls this, so one timer is enough.
	static HANDLE hTimer = nullptr;
	static bool bTimerUnavailable = false;

	if (hTimer == nullptr && !bTimerUnavailable)
	{
		hTimer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
		bTimerUnavailable = hTimer == nullptr; // Older Windows / Wine without support: fall back to Sleep()
	}

	if (hTimer != nullptr)
	{
		LARGE_INTEGER dueTime;
		dueTime.QuadPart = -microseconds * 10; // Relative, in 100 ns units

		if (SetWaitableTimer(hTimer, &dueTime, 0, nullptr, nullptr, FALSE))
		{
			WaitForSingleObject(hTimer, INFINITE);
			return;
		}
	}

	// Round down so the caller's busy-wait covers the remainder instead of oversleeping
	const DWORD milliseconds = static_cast<DWORD>(microseconds / 1000);

	if (milliseconds > 0)
	{
		Sleep(milliseconds);
	}
}
