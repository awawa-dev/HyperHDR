/* Animation4Music_PrismatikSpectrum.cpp
*
*  The per-LED spectrum follows the default sound visualizer of Prismatik
*  (Lightpack project, SoundVisualizer.cpp, GPL v2 or later).
*
*  Project homesite: https://github.com/awawa-dev/HyperHDR
*/

#ifndef PCH_ENABLED
	#include <algorithm>
	#include <cmath>
#endif

#include <effects/Animation4Music_PrismatikSpectrum.h>

namespace
{
	constexpr int    SPEC_HEIGHT = 1000;			// Prismatik's internal scale of a band's level
	constexpr double PEAK_FALL_PER_SECOND = 8.0;	// Prismatik: 1 step every 5 frames of 25 ms
	constexpr int    BEAT_BINS = SOUNDCAP_SPECTRUM_BINS / 2;	// 0..5.5 kHz: kicks, bass and vocals
	constexpr double BEAT_PEAK_HALF_LIFE = 8.0;		// seconds
	constexpr double BEAT_NOISE_FLOOR = 0.02;		// keeps near silence from being blown up to full level
}

Animation4Music_PrismatikSpectrum::Animation4Music_PrismatikSpectrum() :
	AnimationBaseMusic(),
	_internalIndex(0),
	_oldMulti(0),
	_spectrum{},
	_newData(false),
	_elapsed(0),
	_started(false),
	_levelPeak(0)
{

};

EffectDefinition Animation4Music_PrismatikSpectrum::getDefinition()
{
	EffectDefinition ed(true, EffectFactory<Animation4Music_PrismatikSpectrum>);
	ed.name = AMUSIC_PRISMATIKSPECTRUM;
	return ed;
}

bool Animation4Music_PrismatikSpectrum::Play(HyperImage& /*painter*/)
{
	if (hasResult == nullptr)
		return false;

	auto r = hasResult(this, _internalIndex, nullptr, nullptr, nullptr, &_oldMulti);

	// only a new FFT frame counts (2); the in-between smoothing steps (1, 0) carry no new spectrum
	if (r == nullptr || _oldMulti != 2)
		return false;

	r->GetSpectrum(_spectrum, SOUNDCAP_SPECTRUM_BINS);

	const auto now = std::chrono::steady_clock::now();
	_elapsed = _started ? std::min(std::chrono::duration<double>(now - _lastData).count(), 0.5) : 0.0;
	_lastData = now;
	_started = true;
	_newData = true;

	return true;
}

// Loudness 0..255 relative to the song's recent peak, for the beat detection of the color wheel
int Animation4Music_PrismatikSpectrum::beatLevel(double elapsed)
{
	double energy = 0;
	for (int i = 1; i < BEAT_BINS; i++)
		energy += _spectrum[i];

	_levelPeak = std::max(energy, _levelPeak * std::pow(0.5, elapsed / BEAT_PEAK_HALF_LIFE));

	return static_cast<int>(std::min(255.0, 255.0 * energy / std::max(_levelPeak, BEAT_NOISE_FLOOR)));
}

// Called after every Play(); without new sound data the last colors are simply sent again.
bool Animation4Music_PrismatikSpectrum::hasLedData(QVector<ColorRgb>& buffer)
{
	const int count = static_cast<int>(buffer.size());
	if (count == 0)
		return false;

	if (_colors.size() != count)
	{
		_colors.fill(ColorRgb(0, 0, 0), count);
		_peaks.assign(count, 0.0);
	}

	if (_newData)
	{
		_newData = false;

		const double hue = _wheel.update(beatLevel(_elapsed));
		uint8_t maxRed, maxGreen, maxBlue;
		ColorRgb::hsv2rgb(static_cast<uint16_t>(hue), 255, 255, maxRed, maxGreen, maxBlue);

		const int maxBin = SOUNDCAP_SPECTRUM_BINS - 1;	// the spectrum is read at [1 + b0], so b0 stays below maxBin
		const double ledDenom = (count > 1) ? static_cast<double>(count - 1) : 1.0;
		const double peakFall = PEAK_FALL_PER_SECOND * _elapsed;

		int b0 = 0;
		for (int i = 0; i < count; i++)
		{
			// LED i covers the FFT bins up to 2^(9 * i / (count - 1)): 9 octaves, the bass on the first LED
			float peak = 0;
			int b1 = static_cast<int>(std::pow(2.0, i * 9.0 / ledDenom));
			if (b0 >= maxBin) b0 = maxBin - 1;
			if (b1 <= b0) b1 = b0 + 1;	// at least one bin per LED
			if (b1 > maxBin) b1 = maxBin;
			for (; b0 < b1; b0++)
				peak = std::max(peak, _spectrum[1 + b0]);

			int val = static_cast<int>(std::sqrt(peak) * SPEC_HEIGHT) - 4;	// sqrt makes low values more visible
			val = std::min(std::max(val, 0), SPEC_HEIGHT);

			// each band is scaled against its own slowly falling peak, so quiet bands light up as well
			_peaks[i] = std::max(_peaks[i] - peakFall, 0.0);
			if (val > _peaks[i])
				_peaks[i] = val;
			if (_peaks[i] > 0 && val < _peaks[i] - 5)
				val = static_cast<int>((val * SPEC_HEIGHT) / _peaks[i]);

			// from black to the color of the wheel
			_colors[i] = ColorRgb(
				static_cast<uint8_t>(maxRed * val / SPEC_HEIGHT),
				static_cast<uint8_t>(maxGreen * val / SPEC_HEIGHT),
				static_cast<uint8_t>(maxBlue * val / SPEC_HEIGHT));
		}
	}

	for (int i = 0; i < count; i++)
		buffer[i] = _colors[i];

	return true;
}

bool Animation4Music_PrismatikSpectrum::isRegistered = hyperhdr::effects::REGISTER_EFFECT(Animation4Music_PrismatikSpectrum::getDefinition());
