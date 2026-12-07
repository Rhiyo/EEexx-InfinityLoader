// Host-side tests for FramePacer: a simulated main loop with a simulated clock, display and logic costs.
// Build and run (any platform):
//   c++ -std=c++20 -O2 -I headers/EEex tests/frame_pacer_test.cpp source/frame_pacer.cpp -o frame_pacer_test && ./frame_pacer_test

#include <cmath>
#include <cstdio>
#include <functional>

#include "frame_pacer.hpp"

static int failures = 0;

static void check(const bool ok, const char* what, const double value, const double lo, const double hi)
{
	std::printf("  %-4s %-58s %10.1f  (expected %.1f .. %.1f)\n", ok ? "ok" : "FAIL", what, value, lo, hi);
	if (!ok) ++failures;
}

static void expectRange(const char* what, const double value, const double lo, const double hi)
{
	check(value >= lo && value <= hi, what, value, lo, hi);
}

struct SimConfig
{
	FramePacer::Display display{};
	FramePacer::Options options{};
	int logicTicksPerSecond = 30;
	TimeType seconds = 10;
	TimeType logicCost = 2000;    // µs per logic tick
	TimeType renderCost = 1500;   // µs to render after a flip
	TimeType flipCostNoVSync = 300;
	TimeType spinCost = 20;       // one busy-wait loop iteration
	TimeType oversleep = 0;       // sleep overshoot
	// Optional: extra time for the logic tick starting at simulated time t (stalls)
	std::function<TimeType(TimeType)> extraLogicCost = [](TimeType) { return TimeType{0}; };
	// Optional: change the display at time t
	std::function<void(TimeType, FramePacer::Display&)> displayAt = [](TimeType, FramePacer::Display&) {};
};


// The upstream EEex v1.3.1 algorithm, for comparison: logic target += interval + lateBy/10 (no cap), next flip call =
// flip end + period - average flip time, no background limit, refresh rate used as reported.
class UpstreamPacer
{
	TimeType nextTick = 0, nextFlip = 0;
	ExponentialMovingAverage<TimeType> avgFlip{};
public:
	void Reset(TimeType now) { nextTick = now; nextFlip = 0; }
	bool IsLogicTickDue(TimeType now) const { return now >= nextTick; }
	TimeType LogicTickLateBy(TimeType now) const { return now - nextTick; }
	void OnLogicTickStarted(TimeType start, int tps) { const TimeType late = start - nextTick; nextTick += 1000000 / tps + late / 10; }
	bool IsFlipDue(TimeType now) const { return now >= nextFlip; }
	void OnFlipped(TimeType s, TimeType e, const FramePacer::Display& d, const FramePacer::Options& o)
	{
		avgFlip.update(e - s);
		if (d.bVSync) { const int hz = o.bFPSLimitEnabled ? std::min(o.nFPSLimit, d.nRefreshRateHz) : d.nRefreshRateHz; nextFlip = e + 1000000 / std::max(hz, 1) - avgFlip.get(); }
		else if (o.bFPSLimitEnabled) nextFlip = e + 1000000 / o.nFPSLimit - avgFlip.get();
		else nextFlip = e;
	}
	TimeType SleepBudget(TimeType now, const FramePacer::Options& o) const
	{
		if (o.nBusyWaitThresholdMs == 0) return 0;
		const TimeType ms = (std::min(nextTick, nextFlip) - now) / 1000;
		return ms >= o.nBusyWaitThresholdMs ? (ms - o.nBusyWaitThresholdMs) * 1000 : 0;
	}
};

struct SimResult
{
	int flips = 0;
	int ticks = 0;
	int maxBackToBackTicks = 0;   // logic ticks started within 1 ms of the previous one
	TimeType maxLogicLate = 0;
	TimeType sleptTotal = 0;
	TimeType minSleep = 0;
	int ticksInWindow = 0;        // ticks in [windowStart, windowEnd)
	int flipsInWindow = 0;
};

template<typename Pacer>
static SimResult simulateWith(SimConfig cfg, const TimeType windowStart = -1, const TimeType windowEnd = -1)
{
	SimResult r{};
	Pacer pacer{};
	TimeType t = 1000000; // arbitrary non-zero start
	const TimeType start = t;
	const TimeType end = t + cfg.seconds * MICROSECONDS_PER_SECOND;
	pacer.Reset(t);

	TimeType lastTickStart = -1000000000;
	int backToBack = 0;

	while (t < end)
	{
		cfg.displayAt(t - start, cfg.display);

		if (pacer.IsFlipDue(t))
		{
			const TimeType flipStart = t;
			if (cfg.display.bVSync)
			{
				const TimeType period = MICROSECONDS_PER_SECOND / FramePacer::ValidRefreshRate(cfg.display.nRefreshRateHz);
				t = ((t / period) + 1) * period + 50; // wait for the next vblank
			}
			else
			{
				t += cfg.flipCostNoVSync;
			}
			pacer.OnFlipped(flipStart, t, cfg.display, cfg.options);
			++r.flips;
			if (t - start >= windowStart && t - start < windowEnd) ++r.flipsInWindow;
			t += cfg.renderCost;
		}

		if (pacer.IsLogicTickDue(t))
		{
			r.maxLogicLate = std::max(r.maxLogicLate, pacer.LogicTickLateBy(t));
			backToBack = (t - lastTickStart < 1000 + cfg.logicCost) ? backToBack + 1 : 0;
			r.maxBackToBackTicks = std::max(r.maxBackToBackTicks, backToBack);
			lastTickStart = t;
			if (t - start >= windowStart && t - start < windowEnd) ++r.ticksInWindow;
			pacer.OnLogicTickStarted(t, cfg.logicTicksPerSecond);
			++r.ticks;
			t += cfg.logicCost + cfg.extraLogicCost(t - start);
		}

		const TimeType sleep = pacer.SleepBudget(t, cfg.options);
		r.minSleep = std::min(r.minSleep, sleep);
		if (sleep > 0)
		{
			t += sleep + cfg.oversleep;
			r.sleptTotal += sleep;
		}
		else
		{
			t += cfg.spinCost;
		}
	}
	return r;
}

static SimResult simulate(SimConfig cfg, const TimeType windowStart = -1, const TimeType windowEnd = -1)
{
	return simulateWith<FramePacer>(cfg, windowStart, windowEnd);
}

static void compare(const char* name, const SimConfig& cfg, const char* metric, double (*get)(const SimResult&),
	const TimeType windowStart = -1, const TimeType windowEnd = -1)
{
	const double before = get(simulateWith<UpstreamPacer>(cfg, windowStart, windowEnd));
	const double after = get(simulateWith<FramePacer>(cfg, windowStart, windowEnd));
	std::printf("  %-44s %-30s upstream %8.1f   EEexx %8.1f\n", name, metric, before, after);
}

static void comparisons()
{
	std::puts("\nUpstream v1.3.1 pacing vs EEexx (same simulated loop)");
	SimConfig c{};

	c = SimConfig{}; c.display.bVSync = false; c.options.bFPSLimitEnabled = true; c.options.nFPSLimit = 100; c.oversleep = 400;
	compare("FPS limit 100, VSync off, sleeps 0.4 ms long", c, "frames per second", [](const SimResult& r) { return r.flips / 10.0; });

	c = SimConfig{}; c.display.bVSync = false; c.options.bFPSLimitEnabled = true; c.options.nFPSLimit = 141;
	compare("FPS limit 141, VSync off", c, "frames per second", [](const SimResult& r) { return r.flips / 10.0; });

	c = SimConfig{}; c.display.nRefreshRateHz = 60; c.logicCost = 25000;
	compare("60 Hz VSync, 25 ms logic ticks", c, "logic ticks per second", [](const SimResult& r) { return r.ticks / 10.0; });

	c = SimConfig{}; c.display.nRefreshRateHz = 144;
	{
		bool stalled = false;
		c.extraLogicCost = [&stalled](TimeType t) { if (!stalled && t >= 5 * MICROSECONDS_PER_SECOND) { stalled = true; return TimeType{3000000}; } return TimeType{0}; };
		compare("3 s stall at 5 s (144 Hz)", c, "ticks/s just after the stall", [](const SimResult& r) { return r.ticksInWindow / 0.5; },
			8 * MICROSECONDS_PER_SECOND, 8 * MICROSECONDS_PER_SECOND + 500000);
	}

	c = SimConfig{}; c.display.bVSync = false; c.display.bBackgrounded = true;
	compare("Alt-tabbed, VSync off, no limit", c, "frames per second", [](const SimResult& r) { return r.flips / 10.0; });

	c = SimConfig{}; c.display.nRefreshRateHz = 1;
	compare("Display reports 1 Hz, VSync on", c, "frames per second", [](const SimResult& r) { return r.flips / 10.0; });
}

int main()
{
	std::puts("FramePacer tests");

	{
		std::puts("144 Hz, VSync on (defaults)");
		SimConfig c{}; c.display.nRefreshRateHz = 144;
		const SimResult r = simulate(c);
		expectRange("logic ticks in 10 s", r.ticks, 299, 301);
		expectRange("frames in 10 s", r.flips, 1420, 1441);
		expectRange("never asks for a negative sleep", static_cast<double>(r.minSleep), 0, 0);
	}
	{
		std::puts("60 Hz, VSync on, slow 25 ms logic ticks");
		SimConfig c{}; c.display.nRefreshRateHz = 60; c.logicCost = 25000;
		const SimResult r = simulate(c);
		expectRange("logic ticks in 10 s (still 30/s)", r.ticks, 297, 301);
	}
	{
		std::puts("VSync off, FPS limit 100");
		SimConfig c{}; c.display.bVSync = false; c.options.bFPSLimitEnabled = true; c.options.nFPSLimit = 100;
		c.oversleep = 400; // imprecise sleeps must not lower the rate
		const SimResult r = simulate(c);
		expectRange("frames in 10 s (exact limit despite oversleep)", r.flips, 995, 1001);
		expectRange("logic ticks in 10 s", r.ticks, 299, 301);
	}
	{
		std::puts("144 Hz, VSync on, FPS limit 60");
		SimConfig c{}; c.display.nRefreshRateHz = 144; c.options.bFPSLimitEnabled = true; c.options.nFPSLimit = 60;
		const SimResult r = simulate(c);
		// Flips land on 144 Hz vblanks, so the achievable rate is close to but not above the limit
		expectRange("frames in 10 s", r.flips, 560, 601);
	}
	{
		std::puts("144 Hz fullscreen with VRR option");
		SimConfig c{}; c.display.nRefreshRateHz = 144; c.display.bFullscreen = true; c.options.bFullscreenVRR = true;
		const FramePacer::FlipRate rate = FramePacer::TargetFlipRate(c.display, c.options);
		expectRange("target rate (refresh - 3)", rate.nHz, 141, 141);
		c.display.bFullscreen = false;
		expectRange("windowed: VRR margin not applied", FramePacer::TargetFlipRate(c.display, c.options).nHz, 144, 144);
	}
	{
		std::puts("Reported refresh rate 0 Hz / 1 Hz");
		SimConfig c{}; c.display.nRefreshRateHz = 0;
		expectRange("0 Hz treated as 60", FramePacer::TargetFlipRate(c.display, c.options).nHz, 60, 60);
		c.display.nRefreshRateHz = 1; c.display.bFullscreen = true; c.options.bFullscreenVRR = true;
		expectRange("1 Hz + VRR stays positive", FramePacer::TargetFlipRate(c.display, c.options).nHz, 24, 60);
		c = SimConfig{}; c.display.nRefreshRateHz = 0;
		const SimResult r = simulate(c);
		expectRange("frames in 10 s at fallback 60 Hz", r.flips, 590, 601);
	}
	{
		std::puts("Background (alt-tabbed), VSync off, no limit");
		SimConfig c{}; c.display.bVSync = false; c.display.bBackgrounded = true;
		const SimResult r = simulate(c);
		expectRange("frames in 10 s (background limit 30)", r.flips, 297, 301);
		expectRange("CPU time spent sleeping (%)", 100.0 * r.sleptTotal / (10.0 * MICROSECONDS_PER_SECOND), 50, 100);
	}
	{
		std::puts("Foreground, VSync off, no limit (unlimited by design)");
		SimConfig c{}; c.display.bVSync = false;
		const SimResult r = simulate(c);
		expectRange("frames in 10 s (as fast as possible)", r.flips, 4000, 1e9);
	}
	{
		std::puts("Window goes to the background after 5 s, VSync off");
		SimConfig c{}; c.display.bVSync = false;
		c.displayAt = [](TimeType t, FramePacer::Display& d) { d.bBackgrounded = t >= 5 * MICROSECONDS_PER_SECOND; };
		const SimResult r = simulate(c, 6 * MICROSECONDS_PER_SECOND, 10 * MICROSECONDS_PER_SECOND);
		expectRange("frames in the last 4 s", r.flipsInWindow, 118, 121);
	}
	{
		std::puts("3 s stall in one logic tick (area load) at t = 5 s");
		SimConfig c{}; c.display.nRefreshRateHz = 144;
		bool stalled = false;
		c.extraLogicCost = [&](TimeType t) { if (!stalled && t >= 5 * MICROSECONDS_PER_SECOND) { stalled = true; return TimeType{3000000}; } return TimeType{0}; };
		const SimResult r = simulate(c, 8 * MICROSECONDS_PER_SECOND, 8 * MICROSECONDS_PER_SECOND + 200000);
		expectRange("ticks in the 200 ms after the stall (no fast-forward)", r.ticksInWindow, 5, 8);
		expectRange("most logic ticks back to back", r.maxBackToBackTicks, 0, 1);
		expectRange("total ticks in 10 s (stall time is skipped)", r.ticks, 205, 215);
	}
	{
		std::puts("Logic ticks costing 40 ms each (slower than 30/s)");
		SimConfig c{}; c.display.nRefreshRateHz = 60; c.logicCost = 40000;
		const SimResult r = simulate(c);
		// Each loop is a 40 ms tick + render + waiting for a 60 Hz vblank, so about 20 ticks/s
		expectRange("ticks in 10 s (as many as fit)", r.ticks, 190, 250);
		expectRange("worst lateness stays bounded (ms)", r.maxLogicLate / 1000.0, 0, 200);
	}
	{
		std::puts("Forced logic ticks (manual frame control) from 1 s to 3 s, one every 5 ms");
		FramePacer pacer{};
		TimeType t = 0;
		pacer.Reset(t);
		int ticksAfter = 0;
		for (; t < 6 * MICROSECONDS_PER_SECOND; t += 5000)
		{
			const bool forced = t >= 1 * MICROSECONDS_PER_SECOND && t < 3 * MICROSECONDS_PER_SECOND;
			if (forced || pacer.IsLogicTickDue(t))
			{
				pacer.OnLogicTickStarted(t, 30);
				if (t >= 3 * MICROSECONDS_PER_SECOND) ++ticksAfter;
			}
		}
		expectRange("scheduled ticks in the 3 s after forced ticks end", ticksAfter, 88, 91);
	}
	{
		std::puts("Busy-wait threshold 0 means never sleep");
		SimConfig c{}; c.options.nBusyWaitThresholdMs = 0;
		const SimResult r = simulate(c);
		expectRange("time slept", static_cast<double>(r.sleptTotal), 0, 0);
		expectRange("logic ticks still exact", r.ticks, 299, 301);
	}

	comparisons();

	std::printf("\n%s (%d failure%s)\n", failures ? "FAILED" : "PASSED", failures, failures == 1 ? "" : "s");
	return failures ? 1 : 0;
}
