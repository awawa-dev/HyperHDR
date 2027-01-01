#pragma once

#ifndef PCH_ENABLED
	#include <algorithm>
	#include <chrono>
#endif

// Shared color logic of the COLOR CYCLE music effects.
//
// The hue drifts around the color wheel (faster when the music is louder) and jumps ahead on beats.
// A beat is detected relative to the song itself: a sample clearly above the recent average loudness
// that is rising. So quiet or heavily compressed songs change color as well as loud, punchy ones.
// If no beat is found for a while, the color steps anyway, so it never stays on one color.
class MusicColorWheel
{
public:
	// value: the current sound level 0..255. Returns the hue in degrees, 0..360.
	double update(int value)
	{
		using namespace std::chrono;

		const auto now = steady_clock::now();
		if (!_started)
		{
			_started = true;
			_lastUpdate = now;
			_lastJump = now;
			_average = value;
		}

		const double elapsed = std::min(duration<double>(now - _lastUpdate).count(), 0.5);
		_lastUpdate = now;

		// recent average loudness (about 1.5 s memory)
		const double alpha = std::min(1.0, elapsed / AVERAGE_SECONDS);
		_average += (value - _average) * alpha;

		// drift: slow in quiet parts, faster when loud
		_hue += (DRIFT_MIN + (DRIFT_MAX - DRIFT_MIN) * (value / 255.0)) * elapsed;

		const bool rising = value > _lastValue;
		const bool aboveAverage = value >= MIN_LEVEL && value >= _average * BEAT_RATIO + BEAT_MARGIN;
		const auto sinceJump = now - _lastJump;

		if ((rising && aboveAverage && sinceJump >= BEAT_COOLDOWN) || (value >= MIN_LEVEL && sinceJump >= MAX_WITHOUT_JUMP))
		{
			_hue += BEAT_JUMP;
			_lastJump = now;
		}
		_lastValue = value;

		while (_hue >= 360.0)
			_hue -= 360.0;

		return _hue;
	}

private:
	static constexpr double DRIFT_MIN = 6.0;		// degrees per second in silence (one turn per minute)
	static constexpr double DRIFT_MAX = 30.0;		// degrees per second at full level
	static constexpr double BEAT_JUMP = 60.0;		// color step on a beat
	static constexpr double AVERAGE_SECONDS = 1.5;
	static constexpr double BEAT_RATIO = 1.25;		// a beat is 25% above the recent average...
	static constexpr double BEAT_MARGIN = 8.0;		// ...plus a little, so noise doesn't count
	static constexpr int    MIN_LEVEL = 25;			// ignore near silence
	static constexpr std::chrono::milliseconds BEAT_COOLDOWN{ 300 };
	static constexpr std::chrono::milliseconds MAX_WITHOUT_JUMP{ 2000 };

	bool	_started = false;
	double	_hue = 0;
	double	_average = 0;
	int		_lastValue = 0;
	std::chrono::steady_clock::time_point _lastUpdate;
	std::chrono::steady_clock::time_point _lastJump;
};
