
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
