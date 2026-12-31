/* InfiniteColorEngineRgbw.cpp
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

#include <vector>
#include <QByteArray>
#include <array>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <linalg.h>
#include <limits>
#include <led-drivers/InfiniteColorEngineRgbw.h>
#include <infinite-color-engine/ColorSpace.h>
using namespace linalg::aliases;

namespace {
	constexpr float denom = 0.00001f;

	constexpr unsigned int PATTERN = 25, PATTERN_LED = 9, PATTERN_FRAME = 5;

	constexpr unsigned int STILL_TURNS = 5;

	constexpr float STILL_SHIFT = 0.07f;

	constexpr float FAST_TIME_MS = 130.0f;
	constexpr float SLOW_TIME_MS = 500.0f;
	constexpr float CALM_AFTER_CHANGE_MS = 600.0f;
	constexpr float CALM_AFTER_DRIFT_MS = 400.0f;
	constexpr float FREEZE_AFTER_MS = 2000.0f;

	constexpr float STANDING_LIMIT = 0.012f;
	constexpr float STANDING_TIME_MS = 150.0f;
	constexpr float CALM_SOURCE_LIMIT = 0.03f;
	constexpr float CALM_SOURCE_AFTER_CHANGE_MS = 250.0f;
	constexpr float CALM_SOURCE_FREEZE_MS = 200.0f;
	constexpr float JITTER_TIME_MS = 500.0f;
	constexpr float JITTER_RISE_TIME_MS = 2000.0f;
	constexpr int   DEFAULT_INTERVAL_MS = 25;

	constexpr float RED = 0.22f, GREEN = 0.62f, BLUE = 0.16f;
	constexpr float RED_GREEN = RED / GREEN, BLUE_GREEN = BLUE / GREEN;

	inline bool isDarker(const float3& color, const float3& than)
	{
		return linalg::dot(color - than, float3{ RED, GREEN, BLUE }) < 0.0f;
	}

	inline float floorPositive(float value)
	{
		return static_cast<float>(static_cast<int>(value));
	}

	constexpr float FULL_LEVEL = 0.01f;
	constexpr float FULL_LEVEL_STILL = 0.12f;

	inline float snapToLevel(const float value)
	{
		const float level = floorPositive(value + 0.5f);
		return (std::fabs(value - level) <= FULL_LEVEL) ? level : value;
	}

	inline float roundWithError(float& value, const float error, const float fullLevel, const float shift = 0.0f)
	{
		const float level = floorPositive(value + 0.5f);
		if (std::fabs(value - level) <= fullLevel)
		{
			value = level;
			return 0.0f;
		}

		const float wanted = value + error;
		value = std::min(floorPositive(std::max(wanted + 0.5f + shift, 0.0f)), 255.0f);
		return std::clamp(wanted - value, -1.0f, 1.0f);
	}
}

void InfiniteColorEngineRgbw::setDithering(Dithering newDithering)
{
	dithering = newDithering;
	classicStates.clear();
	states.clear();
}

void InfiniteColorEngineRgbw::renderRgbwFrame(const std::vector<float3>& infiniteColors, const int currentInterval, const float whiteMixerThreshold, const float whiteLedIntensity, const float3& whitePointRgb,
											std::vector<uint8_t>& output, size_t writeIndex, LedString::ColorOrder colorOrder)
{
	auto wanted = writeIndex + infiniteColors.size() * sizeof(byte4);
	if (output.size() < wanted)
		output.resize(wanted, 0x00);

	const float whiteMixerThreshold255 = whiteMixerThreshold * 255.0f;
	float invWhiteMixerMian255 = (255.0f - whiteMixerThreshold255);
	invWhiteMixerMian255 = (invWhiteMixerMian255 > denom) ? 1.0f / invWhiteMixerMian255 : 0.0f;

	if (dithering == Dithering::Classic)
		renderClassic(infiniteColors, currentInterval, whiteMixerThreshold255, invWhiteMixerMian255, whiteLedIntensity, whitePointRgb, output.data() + writeIndex, colorOrder);
	else
		renderSpatial(infiniteColors, currentInterval, whiteMixerThreshold255, invWhiteMixerMian255, whiteLedIntensity, whitePointRgb, output.data() + writeIndex, colorOrder);
}

void InfiniteColorEngineRgbw::renderClassic(const std::vector<float3>& infiniteColors, const int currentInterval, const float whiteMixerThreshold255, const float invWhiteMixerMian255, const float whiteLedIntensity, const float3& whitePointRgb, uint8_t* output, LedString::ColorOrder colorOrder)
{
	if (classicStates.size() != infiniteColors.size())
	{
		classicStates.assign(infiniteColors.size(), ClassicState{});
	}

	auto colorIt = infiniteColors.cbegin();
	auto stateIt = classicStates.begin();

	constexpr double motionThreshold = 0.01 / 255.0;

	float actualMotionThreshold = (currentInterval > 0 && currentInterval < 17) ? motionThreshold * (currentInterval / 17.0): motionThreshold;
	bool customWhite = linalg::minelem(whitePointRgb) < 0.99999f || linalg::maxelem(whitePointRgb) > 1.00001f;

	for (; colorIt != infiniteColors.cend(); ++colorIt, ++stateIt)
	{
		byte4 led = (customWhite) ? encodeClassic<true>(*colorIt, *stateIt, actualMotionThreshold, invWhiteMixerMian255, whiteMixerThreshold255, whiteLedIntensity, whitePointRgb, colorOrder):
									encodeClassic<false>(*colorIt, *stateIt, actualMotionThreshold, invWhiteMixerMian255, whiteMixerThreshold255, whiteLedIntensity, whitePointRgb, colorOrder);
		std::memcpy(output, &led, sizeof(led));
		output += sizeof(led);
	}
}

template<bool CustomWhiteTemp>
byte4 InfiniteColorEngineRgbw::encodeClassic(const float3& rgbCalibrated, ClassicState& state, const float motionThreshold, const float invWhiteMixerMian255, const float whiteMixerThreshold255, const float whiteLedIntensity, const float3& whitePointRgb, LedString::ColorOrder colorOrder)
{
	auto signFun = [](float x) noexcept {
		return (x > 0) - (x < 0);
	};

	if (state.last_input == rgbCalibrated) {
		state.error = float3{ 0.0f };
		return state.last_sent_bytes;
	}

	if (linalg::maxelem(rgbCalibrated) < 0.5f / 255.0f) {
		state = ClassicState{};
		state.last_input = rgbCalibrated;
		return state.last_sent_bytes;
	}	

	const float3 diff = rgbCalibrated - state.last_input;
	const float3 diffAbs = linalg::abs(diff);
	const int    diffMaxIndex = linalg::argmax(diffAbs);
	const int8_t newFlow = signFun(diff[diffMaxIndex]);	
	bool enableDithering = ((std::exchange(state.flow_control, newFlow) == newFlow) && diffAbs[diffMaxIndex] >= motionThreshold);

	const float3 input255 = (enableDithering) ? rgbCalibrated * 255.0f + state.error : rgbCalibrated * 255.0f;
	float4 target4;
	if (whiteLedIntensity > denom)
	{
		const float common = (CustomWhiteTemp) ? linalg::minelem(input255 * whitePointRgb) : linalg::minelem(input255);		
		const float w_factor = (invWhiteMixerMian255 > denom) ? std::clamp((common - whiteMixerThreshold255) * invWhiteMixerMian255, 0.0f, 1.0f) : 1.0f;
		const float base_w_amount = common * w_factor;
		const float w_output = std::round(base_w_amount / whiteLedIntensity);
		const float3 rgbSub = (CustomWhiteTemp) ? (whitePointRgb * w_output * whiteLedIntensity) : float3{ w_output * whiteLedIntensity };
		const float3 targetRgb = (w_output != 0.0f) ? input255 - rgbSub : input255;
		target4 = float4(targetRgb.x, targetRgb.y, targetRgb.z, w_output);
	}
	else {
		target4 = float4(input255.x, input255.y, input255.z, 0.0f);
	}

	const float4 target_rounded = linalg::clamp(linalg::round(target4), 0.0f, 255.0f);

	if (enableDithering){
		const float delta_motion = linalg::length2(diff);
		const float leak = linalg::lerp(0.96f, 0.80f, std::clamp(delta_motion * 50.0f, 0.0f, 1.0f));
		state.error.x = (target4.x - target_rounded.x) * leak;
		state.error.y = (target4.y - target_rounded.y) * leak;
		state.error.z = (target4.z - target_rounded.z) * leak;
	}
	else {
		state.error = float3{ 0.0f };
	}
	
	switch (const auto base = static_cast<byte4>(target_rounded);  colorOrder)
	{
		case LedString::ColorOrder::ORDER_BGR:
			state.last_sent_bytes = { base.z, base.y, base.x, base.w };
			break;
		case LedString::ColorOrder::ORDER_RBG:
			state.last_sent_bytes = { base.x, base.z, base.y, base.w };
			break;
		case LedString::ColorOrder::ORDER_GRB:
			state.last_sent_bytes = { base.y, base.x, base.z, base.w };
			break;
		case LedString::ColorOrder::ORDER_GBR:
			state.last_sent_bytes = { base.y, base.z, base.x, base.w };
			break;
		case LedString::ColorOrder::ORDER_BRG:
			state.last_sent_bytes = { base.z, base.x, base.y, base.w };
			break;
		default: [[likely]]
			state.last_sent_bytes = base;
	};

	state.last_input = rgbCalibrated;

	return state.last_sent_bytes;
}

void InfiniteColorEngineRgbw::renderSpatial(const std::vector<float3>& infiniteColors, const int currentInterval, const float whiteMixerThreshold255, const float invWhiteMixerMian255, const float whiteLedIntensity, const float3& whitePointRgb, uint8_t* output, LedString::ColorOrder colorOrder)
{
	const size_t ledCount = infiniteColors.size();

	if (states.size() != ledCount)
	{
		states.assign(ledCount, LEDState{});
		errors.assign(ledCount + 2, float3{ 0.0f });
	}
	nextErrors.assign(ledCount + 2, float3{ 0.0f });

	const float interval = static_cast<float>((currentInterval > 0) ? currentInterval : DEFAULT_INTERVAL_MS);
	const float fastSpeed = std::min(interval / FAST_TIME_MS, 1.0f);
	const float slowSpeed = std::min(interval / SLOW_TIME_MS, 1.0f);
	const float invWhiteLedIntensity = (whiteLedIntensity > denom) ? 1.0f / whiteLedIntensity : 0.0f;
	frameCounter = (frameCounter + 1) % PATTERN;
	unsigned int phase = 0;

	float3 neighbourError{ 0.0f };

	bool sameFrame = true;
	for (size_t i = 0; i < ledCount && sameFrame; ++i)
	{
		sameFrame = (linalg::clamp(infiniteColors[i] * 255.0f, 0.0f, 255.0f) == states[i].lastInput);
	}

	for (size_t i = 0; i < ledCount; ++i, output += sizeof(byte4), phase = (phase + PATTERN_LED < PATTERN) ? phase + PATTERN_LED : phase + PATTERN_LED - PATTERN)
	{
		LEDState& state = states[i];
		const float3 input255 = linalg::clamp(infiniteColors[i] * 255.0f, 0.0f, 255.0f);
		const bool sameInput = (input255 == state.lastInput);

		state.lastInput = input255;

		const bool settled = (sameFrame || (sameInput && !state.frozen));
		const bool turn = (settled && !state.frozen) || ((phase + frameCounter) % (sameInput ? PATTERN : STILL_TURNS) == 0);
		state.frozen = !followColor(input255, sameInput, settled, state, interval, fastSpeed, slowSpeed) && (state.frozen || turn);

		if (!state.frozen)
		{
			const float threshold = (((phase + frameCounter * PATTERN_FRAME) % PATTERN) + 0.5f) / PATTERN;
			float3 error = errors[i + 1] + neighbourError;
			state.last_sent_bytes = encodeSpatial(state.rendered, threshold, &error, (state.calm > 0.0f) ? FULL_LEVEL_STILL : FULL_LEVEL, 0.0f, whiteMixerThreshold255, invWhiteMixerMian255, whiteLedIntensity, invWhiteLedIntensity, whitePointRgb, colorOrder);
			neighbourError = error * (9.0f / 16.0f);
			nextErrors[i] += error * (2.0f / 16.0f);
			nextErrors[i + 1] += error * (4.0f / 16.0f);
			nextErrors[i + 2] += error * (1.0f / 16.0f);
		}
		else if (turn)
		{
			state.last_sent_bytes = encodeSpatial(state.rendered, (i & 1) ? 0.75f : 0.25f, nullptr, FULL_LEVEL, (state.falling) ? -STILL_SHIFT : 0.0f, whiteMixerThreshold255, invWhiteMixerMian255, whiteLedIntensity, invWhiteLedIntensity, whitePointRgb, colorOrder);
		}

		std::memcpy(output, &state.last_sent_bytes, sizeof(byte4));
	}

	std::swap(errors, nextErrors);
}

bool InfiniteColorEngineRgbw::followColor(const float3& input255, const bool sameInput, const bool settled, LEDState& state, const float interval, const float fastSpeed, const float slowSpeed) const
{
	if (state.fast.x < 0.0f)
	{
		state.fast = state.slow = state.rendered = input255;
		state.moving = CALM_AFTER_CHANGE_MS;
		return true;
	}

	const float3 root = float3{ std::sqrt(input255.x), std::sqrt(input255.y), std::sqrt(input255.z) } * 0.39f + 0.8f;
	const float3 fullBand = root * 0.27f + 0.02f;

	const float3 band = fullBand * std::clamp(state.usualJitter * 10.0f, 0.2f, 1.0f);

	state.fast += (input255 - state.fast) * fastSpeed;
	state.slow += (input255 - state.slow) * slowSpeed;
	state.moving = std::max(state.moving - interval, 0.0f);

	if (linalg::maxelem(linalg::abs(input255 - state.slow) - band * 0.7f) > 0.0f)
	{
		state.falling = isDarker(input255, state.slow);
		state.fast = state.slow = input255;
		state.moving = CALM_AFTER_CHANGE_MS;
	}
	else if (linalg::maxelem(linalg::abs(state.fast - state.slow) - band * 0.35f) > 0.0f)
	{
		state.falling = isDarker(state.fast, state.slow);
		state.moving = std::max(state.moving, CALM_AFTER_DRIFT_MS);
	}

	if (!sameInput && state.moving <= CALM_AFTER_DRIFT_MS)
	{
		const float3 steady = (state.fast - state.slow) * (FAST_TIME_MS / (SLOW_TIME_MS - FAST_TIME_MS));
		const float now = linalg::maxelem(linalg::abs(input255 - state.fast - steady) / fullBand);
		state.jitter += (now - state.jitter) * std::min(interval / JITTER_TIME_MS, 1.0f);
		state.usualJitter += (state.jitter - state.usualJitter) * std::min(interval / ((state.jitter > state.usualJitter) ? JITTER_RISE_TIME_MS : JITTER_TIME_MS), 1.0f);
	}

	const bool changes = (state.moving >= CALM_AFTER_CHANGE_MS);
	const bool stands = (!changes && linalg::maxelem(linalg::abs(input255 - state.fast) - fullBand * STANDING_LIMIT) < 0.0f);
	state.standing = (stands) ? state.standing + interval : 0.0f;

	if (settled)
	{
		state.fast = state.slow = input255;
	}

	if (settled || state.standing >= STANDING_TIME_MS)
	{
		state.rendered = input255;
		state.moving = 0.0f;
		state.calm = FREEZE_AFTER_MS;
	}

	const bool calmSource = (state.usualJitter < CALM_SOURCE_LIMIT && linalg::maxelem(linalg::abs(state.fast - state.slow) - fullBand * CALM_SOURCE_LIMIT) < 0.0f);

	if (calmSource && state.moving < CALM_AFTER_CHANGE_MS - CALM_SOURCE_AFTER_CHANGE_MS)
	{
		state.moving = 0.0f;
	}

	if (state.moving > 0.0f)
	{
		state.rendered = input255;
		state.calm = 0.0f;
		return true;
	}

	const float3 play = linalg::min(root * 0.02f + 0.02f, input255);
	state.rendered = linalg::clamp(state.rendered, state.slow - play, state.slow + play);
	state.calm = std::min(state.calm + ((calmSource) ? interval * (FREEZE_AFTER_MS / CALM_SOURCE_FREEZE_MS) : interval), FREEZE_AFTER_MS);
	return state.calm < FREEZE_AFTER_MS;
}

byte4 InfiniteColorEngineRgbw::encodeSpatial(const float3& color255, const float threshold, float3* error, const float fullLevel, const float stillShift, const float whiteMixerThreshold255, const float invWhiteMixerMian255, const float whiteLedIntensity, const float invWhiteLedIntensity, const float3& whitePointRgb, LedString::ColorOrder colorOrder) const
{
	float white = 0.0f;
	if (whiteLedIntensity > denom)
	{
		const float common = linalg::minelem(color255 * whitePointRgb);
		const float w_factor = (invWhiteMixerMian255 > denom) ? std::clamp((common - whiteMixerThreshold255) * invWhiteMixerMian255, 0.0f, 1.0f) : 1.0f;
		const float base_w_amount = common * w_factor * invWhiteLedIntensity;

		if (base_w_amount < 1.0f)
			white = (base_w_amount >= 1.0f - threshold * 0.5f) ? 1.0f : 0.0f;
		else
			white = floorPositive(snapToLevel(base_w_amount) + threshold);

		if (white * whiteLedIntensity > common * 1.01f)
			white -= 1.0f;
		white = std::clamp(white, 0.0f, 255.0f);
	}

	float3 rgb = linalg::max(color255 - whitePointRgb * (white * whiteLedIntensity), 0.0f);

	if (error != nullptr)
	{
		error->x = roundWithError(rgb.x, error->x, fullLevel);
		error->z = roundWithError(rgb.z, error->z, fullLevel);
		error->y = roundWithError(rgb.y, error->y, fullLevel, error->x * RED_GREEN + error->z * BLUE_GREEN);
	}
	else
	{
		rgb = { floorPositive(snapToLevel(rgb.x) + threshold + stillShift), floorPositive(snapToLevel(rgb.y) + 1.0f - threshold + stillShift), floorPositive(snapToLevel(rgb.z) + threshold + stillShift) };
	}

	switch (const auto base = static_cast<byte4>(linalg::clamp(float4(rgb.x, rgb.y, rgb.z, white), 0.0f, 255.0f));  colorOrder)
	{
		case LedString::ColorOrder::ORDER_BGR:
			return { base.z, base.y, base.x, base.w };
		case LedString::ColorOrder::ORDER_RBG:
			return { base.x, base.z, base.y, base.w };
		case LedString::ColorOrder::ORDER_GRB:
			return { base.y, base.x, base.z, base.w };
		case LedString::ColorOrder::ORDER_GBR:
			return { base.y, base.z, base.x, base.w };
		case LedString::ColorOrder::ORDER_BRG:
			return { base.z, base.x, base.y, base.w };
		default: [[likely]]
			return base;
	};
}
