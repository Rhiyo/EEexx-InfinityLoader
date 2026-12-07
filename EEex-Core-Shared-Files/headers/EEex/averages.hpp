#pragma once

#include <algorithm>
#include <deque>
#include <type_traits>

#include "time_type.hpp"

////////////////////
// RollingAverage //
////////////////////

// Average of the values pushed within the last `timeWindow` microseconds
template<typename T>
class RollingAverage
{
	struct Entry
	{
		TimeType timestamp;
		T value;
	};

	const TimeType timeWindow;
	T currentAverage = 0;
	std::deque<Entry> queue{};
	// Running total of the queue, so recalculate() doesn't re-sum the whole window every frame
	std::conditional_t<std::is_floating_point_v<T>, double, long long> runningSum = 0;

public:

	explicit RollingAverage(TimeType timeWindow) : timeWindow(timeWindow) {}

	T get() const { return currentAverage; }
	T getLast() const { return queue.empty() ? T{} : queue.back().value; }

	void push(TimeType currentTime, T value)
	{
		queue.push_back(Entry{ currentTime, value });
		runningSum += value;
	}

	void recalculate(TimeType currentTime)
	{
		const TimeType dropTime = currentTime - timeWindow;

		while (!queue.empty() && queue.front().timestamp < dropTime)
		{
			runningSum -= queue.front().value;
			queue.pop_front();
		}

		if (queue.empty())
		{
			runningSum = 0;
			currentAverage = 0;
			return;
		}

		currentAverage = static_cast<T>(runningSum / static_cast<decltype(runningSum)>(queue.size()));
	}
};

//////////////////////////////
// ExponentialMovingAverage //
//////////////////////////////

template<typename T>
class ExponentialMovingAverage
{
	double alpha = 0.15;
	double currentAverage = 0.0;
	bool initialized = false;

public:

	// alpha:
	//   0.0 = no response
	//   1.0 = instant response
	//
	// Recommended:
	//   0.10 - very smooth
	//   0.15 - good default
	//   0.20 - more reactive
	explicit ExponentialMovingAverage(double alpha = 0.15) : alpha(std::clamp(alpha, 0.0, 1.0)) {}

	T update(T sample)
	{
		if (!initialized)
		{
			currentAverage = static_cast<double>(sample);
			initialized = true;
		}
		else
		{
			currentAverage += alpha * (static_cast<double>(sample) - currentAverage);
		}
		return static_cast<T>(currentAverage);
	}

	T get() const { return static_cast<T>(currentAverage); }
	bool isInitialized() const { return initialized; }
	void Reset() { initialized = false; currentAverage = 0.0; }
	void Reset(T value) { initialized = true; currentAverage = static_cast<double>(value); }
	void setAlpha(double newAlpha) { alpha = std::clamp(newAlpha, 0.0, 1.0); }
	double getAlpha() const { return alpha; }
};
