#include <algorithm>

#include "frame_pacer.hpp"

int FramePacer::ValidRefreshRate(const int nReportedHz)
{
	return nReportedHz >= MIN_VALID_REFRESH_RATE_HZ ? nReportedHz : FALLBACK_REFRESH_RATE_HZ;
}

FramePacer::FlipRate FramePacer::TargetFlipRate(const Display& display, const Options& options)
{
	FlipRate rate{};

	if (display.bVSync)
	{
		const int nRefreshHz = ValidRefreshRate(display.nRefreshRateHz);
		const bool bVRR = options.bFullscreenVRR && display.bFullscreen;
		const int nMaxHz = bVRR ? (std::max)(nRefreshHz - VRR_MARGIN_HZ, MIN_VALID_REFRESH_RATE_HZ) : nRefreshHz;

		rate.nHz = nMaxHz;
		rate.bPacedByVSync = !bVRR;

		if (options.bFPSLimitEnabled && options.nFPSLimit > 0 && options.nFPSLimit < nMaxHz)
		{
			rate.nHz = options.nFPSLimit;
			rate.bPacedByVSync = false;
		}
	}
	else if (options.bFPSLimitEnabled && options.nFPSLimit > 0)
	{
		rate.nHz = options.nFPSLimit;
	}

	if (display.bBackgrounded && (rate.nHz == 0 || rate.nHz > BACKGROUND_FPS_LIMIT))
	{
		rate.nHz = BACKGROUND_FPS_LIMIT;
		rate.bPacedByVSync = false;
	}

	return rate;
}

void FramePacer::Reset(const TimeType now)
{
	nNextLogicTickTime = now;
	nNextFlipCallTime = now;
	nNextFlipEndTarget = 0;
	nGridHz = 0;
}

void FramePacer::OnLogicTickStarted(const TimeType startTime, const int nLogicTicksPerSecond)
{
	if (startTime < nNextLogicTickTime)
	{
		// A tick that wasn't due (forced, e.g. under manual frame control during loads) must not move the schedule:
		// many forced ticks would otherwise push the next scheduled tick far into the future and stall logic after
		return;
	}

	const TimeType nInterval = MICROSECONDS_PER_SECOND / (std::max)(1, nLogicTicksPerSecond);

	if (startTime - nNextLogicTickTime > nInterval * MAX_LOGIC_CATCH_UP_TICKS)
	{
		// Too far behind: drop the missed ticks and start a new grid from now
		nNextLogicTickTime = startTime + nInterval;
	}
	else
	{
		// Drift-free: the next tick is one interval after when this one was *due*, so small lateness is caught up
		nNextLogicTickTime += nInterval;
	}
}

void FramePacer::OnFlipped(const TimeType flipStartTime, const TimeType flipEndTime, const Display& display, const Options& options)
{
	averageFlipDuration.update(flipEndTime - flipStartTime);

	const FlipRate rate = TargetFlipRate(display, options);

	if (rate.nHz <= 0)
	{
		// Unlimited
		nGridHz = 0;
		nNextFlipCallTime = flipEndTime;
		return;
	}

	const TimeType nPeriod = MICROSECONDS_PER_SECOND / rate.nHz;
	TimeType nNextFlipEnd;

	if (rate.bPacedByVSync)
	{
		// The vblank is the clock: Flip() returned at one, the next is a period later
		nGridHz = 0;
		nNextFlipEnd = flipEndTime + nPeriod;
	}
	else
	{
		// Software limit: keep a fixed grid of target end times so the rate is exact. Start a new grid when the rate
		// changes or after falling more than a period behind (e.g. a stall), instead of flipping back to back.
		if (nGridHz != rate.nHz || flipEndTime - nNextFlipEndTarget > nPeriod)
		{
			nNextFlipEndTarget = flipEndTime;
		}

		nGridHz = rate.nHz;
		nNextFlipEndTarget += nPeriod;
		nNextFlipEnd = nNextFlipEndTarget;
	}

	// Start Flip() early by its usual duration, so it ends on time
	nNextFlipCallTime = nNextFlipEnd - averageFlipDuration.get();
}

TimeType FramePacer::SleepBudget(const TimeType now, const Options& options) const
{
	if (options.nBusyWaitThresholdMs <= 0)
	{
		return 0; // 0 = never sleep (documented option behaviour)
	}

	const TimeType nDeadline = (std::min)(nNextLogicTickTime, nNextFlipCallTime);
	const TimeType nBudget = nDeadline - now - static_cast<TimeType>(options.nBusyWaitThresholdMs) * 1000;
	return nBudget > 0 ? nBudget : 0;
}
