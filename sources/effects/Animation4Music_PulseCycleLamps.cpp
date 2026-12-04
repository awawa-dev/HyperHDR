/* Animation4Music_PulseCycleLamps.cpp
*
*  MIT License
*
*  Copyright (c) 2020-2026 awawa-dev
*
*  Project homesite: https://github.com/awawa-dev/HyperHDR
*
*  Permission is hereby granted, free of charge, to any person obtaining a copy
*  of this software and associated documentation files (the "Software"), to deal
*  in the Software without restriction, including without limitation the rights
*  to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
*  copies of the Software, and to permit persons to whom the Software is
*  furnished to do so, subject to the following conditions:
*
*  The above copyright notice and this permission notice shall be included in all
*  copies or substantial portions of the Software.

*  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
*  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
*  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
*  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
*  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
*  OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
*  SOFTWARE.
 */

#include <effects/Animation4Music_PulseCycleLamps.h>

namespace
{
	constexpr double kDegreesPerSecond = 6.0;	// one full turn of the color wheel per minute
	constexpr double kBeatJump = 60.0;			// color step on a strong beat
	constexpr int    kBeatLevel = 150;			// a beat must reach at least this brightness...
	constexpr int    kBeatRise = 50;			// ...and rise at least this much since the previous sample
	constexpr auto   kBeatCooldown = std::chrono::milliseconds(400);
}

Animation4Music_PulseCycleLamps::Animation4Music_PulseCycleLamps() :
	AnimationBaseMusic(),
	_internalIndex(0),
	_oldMulti(0),
	_hue(0),
	_value(0),
	_lastValue(0),
	_lastUpdate(std::chrono::steady_clock::now()),
	_lastJump(_lastUpdate)
{

};

EffectDefinition Animation4Music_PulseCycleLamps::getDefinition()
{
	EffectDefinition ed(true, EffectFactory<Animation4Music_PulseCycleLamps>);
	ed.name = AMUSIC_PULSECYCLELAMPS;
	return ed;
}

bool Animation4Music_PulseCycleLamps::Play(HyperImage& /*painter*/)
{
	if (hasResult == nullptr)
		return false;

	bool newData = false;
	auto r = hasResult(this, _internalIndex, NULL, NULL, &newData, &_oldMulti);

	if (r == nullptr || !newData)
		return false;

	int value = r->getValue(_oldMulti);

	if (value < 0)
		return false;

	const auto now = std::chrono::steady_clock::now();
	const double elapsed = std::chrono::duration<double>(now - _lastUpdate).count();
	_lastUpdate = now;
	_hue += kDegreesPerSecond * elapsed;

	if (value >= kBeatLevel && value - _lastValue >= kBeatRise && now - _lastJump >= kBeatCooldown)
	{
		_hue += kBeatJump;
		_lastJump = now;
	}
	_lastValue = value;
	_value = std::min(value, 255);

	while (_hue >= 360.0)
		_hue -= 360.0;

	return true;
}

// Called after every Play(); without new sound data the last colors are simply sent again.
bool Animation4Music_PulseCycleLamps::hasLedData(QVector<ColorRgb>& buffer)
{
	const int count = static_cast<int>(buffer.size());

	for (int i = 0; i < count; i++)
	{
		double hue = _hue + (360.0 * i) / count;
		while (hue >= 360.0)
			hue -= 360.0;

		uint8_t red, green, blue;
		ColorRgb::hsv2rgb((uint16_t)hue, 255, (uint8_t)_value, red, green, blue);
		buffer[i] = ColorRgb(red, green, blue);
	}

	return true;
}

bool Animation4Music_PulseCycleLamps::isRegistered = hyperhdr::effects::REGISTER_EFFECT(Animation4Music_PulseCycleLamps::getDefinition());
