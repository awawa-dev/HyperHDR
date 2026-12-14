#pragma once

#ifndef PCH_ENABLED
	#include <chrono>
	#include <vector>
	#include <QVector>
#endif

#include <effects/AnimationBaseMusic.h>
#include <effects/MusicColorWheel.h>

#define AMUSIC_PRISMATIKSPECTRUM "Music: Prismatik spectrum (COLOR CYCLE)"

// Port of Prismatik's default sound visualizer with its "Shift color at a high beat" option.
// Every LED shows its own frequency band (log-spaced, from the bass on the first LED to about
// 11 kHz on the last one): black when the band is quiet, full color at its recent peak.
// The color travels around the color wheel and jumps ahead on strong beats (see MusicColorWheel).
// Colors are set per LED, so it follows the order of the strip, not the screen layout.
class Animation4Music_PrismatikSpectrum : public AnimationBaseMusic
{
public:

	Animation4Music_PrismatikSpectrum();

	bool Play(HyperImage& painter) override;
	bool hasLedData(QVector<ColorRgb>& buffer) override;

	static EffectDefinition getDefinition();

private:
	int beatLevel(double elapsed);

	uint32_t _internalIndex;
	int 	 _oldMulti;

	MusicColorWheel _wheel;
	float	 _spectrum[SOUNDCAP_SPECTRUM_BINS];
	bool	 _newData;
	double	 _elapsed;
	std::chrono::steady_clock::time_point _lastData;
	bool	 _started;

	std::vector<double>	_peaks;
	double	 _levelPeak;
	QVector<ColorRgb> _colors;

private:
	static bool isRegistered;

};
