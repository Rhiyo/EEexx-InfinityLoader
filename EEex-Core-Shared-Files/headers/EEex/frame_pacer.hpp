#pragma once

#include "averages.hpp"
#include "time_type.hpp"

// Decides when the uncapped main loop runs logic ticks, presents frames and sleeps.
//
// Pure scheduling logic: it never reads the clock or calls the engine, every time is passed in. That keeps it
// testable off-Windows (see tests/frame_pacer_test.cpp), and keeps uncap_fps.cpp focused on driving the engine.
//
// Logic ticks run on a fixed, drift-free grid (TIMER_UPDATES_PER_SECOND, normally 30/s). Small lateness is caught up
// so the long-run tick rate is exact; after a long stall (area load, save, window drag) the missed ticks are dropped
// instead of being run back to back, which would make creatures jump ahead.
//
// Frames are presented ("flipped"):
//   - VSync at the refresh rate: right after the previous vblank; Flip() itself waits for the next one.
//   - A software limit (FPS limit, VRR margin, background limit): on a fixed grid, so e.g. a 100 FPS limit gives
//     100 FPS rather than slightly less from accumulated overshoot.
//   - Otherwise: as fast as possible.
class FramePacer
{
public:

	static constexpr int FALLBACK_REFRESH_RATE_HZ = 60;
	// Windows (and Wine) can report 0 or 1 Hz for "hardware default"; anything this low is treated as unknown
	static constexpr int MIN_VALID_REFRESH_RATE_HZ = 24;
	// Stay this far under the refresh rate with VRR (G-Sync / FreeSync) so frames never hit VSync back-pressure
	static constexpr int VRR_MARGIN_HZ = 3;
	// Render rate while minimised or alt-tabbed: the engine's own logic rate
	static constexpr int BACKGROUND_FPS_LIMIT = 30;
	// Logic ticks later than this are dropped instead of caught up
	static constexpr int MAX_LOGIC_CATCH_UP_TICKS = 3;

	// The display state when a frame was presented
	struct Display
	{
		bool bVSync = true;
		int nRefreshRateHz = FALLBACK_REFRESH_RATE_HZ; // As reported; invalid values are handled
		bool bFullscreen = false;
		bool bBackgrounded = false;                    // Minimised, hidden or without keyboard focus
	};

	// The user's options (EEex::UncapFPS_*)
	struct Options
	{
		bool bFPSLimitEnabled = false;
		int nFPSLimit = 0;
		bool bFullscreenVRR = false;
		int nBusyWaitThresholdMs = 1;                  // 0 = never sleep
	};

	struct FlipRate
	{
		int nHz = 0;                                   // 0 = unlimited
		bool bPacedByVSync = false;                    // Flip() blocks until vblank at this rate
	};

	static int ValidRefreshRate(int nReportedHz);
	static FlipRate TargetFlipRate(const Display& display, const Options& options);

	// Starts a new schedule: the first logic tick and frame are due at `now`
	void Reset(TimeType now);

	//////////////////
	// Logic ticks  //
	//////////////////

	bool IsLogicTickDue(TimeType now) const { return now >= nNextLogicTickTime; }
	TimeType LogicTickLateBy(TimeType now) const { return now - nNextLogicTickTime; }
	TimeType NextLogicTickTime() const { return nNextLogicTickTime; }

	// Call when a logic tick starts (at `startTime`); schedules the next one. Ticks that weren't due yet (forced
	// by the engine) are ignored.
	void OnLogicTickStarted(TimeType startTime, int nLogicTicksPerSecond);

	////////////
	// Frames //
	////////////

	bool IsFlipDue(TimeType now) const { return now >= nNextFlipCallTime; }
	TimeType NextFlipCallTime() const { return nNextFlipCallTime; }
	TimeType AverageFlipDuration() const { return averageFlipDuration.get(); }

	// Call after Flip() returns; schedules the next one
	void OnFlipped(TimeType flipStartTime, TimeType flipEndTime, const Display& display, const Options& options);

	//////////////
	// Sleeping //
	//////////////

	// How long the main loop may sleep before the next logic tick or frame is due, in microseconds. The last
	// nBusyWaitThresholdMs milliseconds before a deadline are left to busy-waiting, which is more precise.
	TimeType SleepBudget(TimeType now, const Options& options) const;

private:

	TimeType nNextLogicTickTime = 0;
	TimeType nNextFlipCallTime = 0;

	// Software-limited pacing: the grid of flip end times, and the rate it was built for
	TimeType nNextFlipEndTarget = 0;
	int nGridHz = 0;

	ExponentialMovingAverage<TimeType> averageFlipDuration{};
};
