#pragma once

#ifndef PCH_ENABLED
	#include <chrono>
	#include <QVector>
#endif

#include <effects/AnimationBaseMusic.h>

#define AMUSIC_PULSECYCLELAMPS "Music: fullscreen pulse (COLOR CYCLE, EACH LAMP)"

// Like COLOR CYCLE, but every lamp gets its own color: the colors are spread evenly
// around the color wheel and rotate together. Colors are set per lamp (not painted
// into an image), so lamps that share the same screen area still differ.
class Animation4Music_PulseCycleLamps : public AnimationBaseMusic
{
public:

	Animation4Music_PulseCycleLamps();

	bool Play(HyperImage& painter) override;
	bool hasLedData(QVector<ColorRgb>& buffer) override;

	static EffectDefinition getDefinition();

private:
	uint32_t _internalIndex;
	int 	 _oldMulti;

	double	 _hue;
	int		 _value;
	int		 _lastValue;
	std::chrono::steady_clock::time_point _lastUpdate;
	std::chrono::steady_clock::time_point _lastJump;

private:
	static bool isRegistered;

};
