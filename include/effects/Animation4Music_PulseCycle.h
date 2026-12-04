#pragma once

#ifndef PCH_ENABLED
	#include <chrono>
#endif

#include <effects/AnimationBaseMusic.h>

#define AMUSIC_PULSECYCLE "Music: fullscreen pulse (COLOR CYCLE)"

// Brightness follows the beat like the single color pulses, while the color
// slowly travels around the color wheel and jumps ahead on strong beats.
class Animation4Music_PulseCycle : public AnimationBaseMusic
{
public:

	Animation4Music_PulseCycle();

	bool Play(HyperImage& painter) override;

	static EffectDefinition getDefinition();

	bool hasOwnImage() override;
	bool getImage(Image<ColorRgb>& image) override;

private:
	uint32_t _internalIndex;
	int 	 _oldMulti;

	double	 _hue;
	int		 _lastValue;
	std::chrono::steady_clock::time_point _lastUpdate;
	std::chrono::steady_clock::time_point _lastJump;

private:
	static bool isRegistered;

};
