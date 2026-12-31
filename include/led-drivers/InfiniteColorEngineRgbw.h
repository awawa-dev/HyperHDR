#pragma once

#include <vector>
#include <linalg.h>
#include <base/LedString.h>

class InfiniteColorEngineRgbw
{
	struct ClassicState {
		linalg::aliases::float3 error = linalg::aliases::float3{ 0.0f };
		linalg::aliases::float3 last_input = linalg::aliases::float3{ -1.0f };
		linalg::aliases::byte4 last_sent_bytes = linalg::aliases::byte4{ uint8_t(0) };
		int8_t flow_control = 0;
	};

	struct LEDState {
		linalg::aliases::float3 fast = linalg::aliases::float3{ -1.0f };
		linalg::aliases::float3 slow = linalg::aliases::float3{ -1.0f };
		linalg::aliases::float3 rendered = linalg::aliases::float3{ -1.0f };
		linalg::aliases::float3 lastInput = linalg::aliases::float3{ -1.0f };
		linalg::aliases::byte4 last_sent_bytes = linalg::aliases::byte4{ uint8_t(0) };
		float moving = 0.0f;
		float jitter = 0.1f;
		float usualJitter = 0.1f;
		float standing = 0.0f;
		float calm = 0.0f;
		bool falling = false;
		bool frozen = false;
	};

public:
	enum class Dithering {
		Classic,
		Spatial
	};

	void setDithering(Dithering newDithering);
	void renderRgbwFrame(const std::vector<linalg::aliases::float3>& infiniteColors, const int currentInterval, const float whiteMixerThreshold, const float whiteLedIntensity, const linalg::aliases::float3& whitePointRgb, std::vector<uint8_t>& output, size_t writeIndex, LedString::ColorOrder colorOrder);

private:
	template<bool CustomWhiteTemp>
	static linalg::aliases::byte4 encodeClassic(const linalg::aliases::float3& rgbCalibrated, ClassicState& state, const float motionThreshold, const float invWhiteMixerMian255, const float whiteMixerThreshold255, const float whiteLedIntensity, const linalg::aliases::float3& whitePointRgb, LedString::ColorOrder colorOrder);
	void renderClassic(const std::vector<linalg::aliases::float3>& infiniteColors, const int currentInterval, const float whiteMixerThreshold255, const float invWhiteMixerMian255, const float whiteLedIntensity, const linalg::aliases::float3& whitePointRgb, uint8_t* output, LedString::ColorOrder colorOrder);
	void renderSpatial(const std::vector<linalg::aliases::float3>& infiniteColors, const int currentInterval, const float whiteMixerThreshold255, const float invWhiteMixerMian255, const float whiteLedIntensity, const linalg::aliases::float3& whitePointRgb, uint8_t* output, LedString::ColorOrder colorOrder);
	bool followColor(const linalg::aliases::float3& input255, const bool sameInput, const bool sameFrame, LEDState& state, const float interval, const float fastSpeed, const float slowSpeed) const;
	linalg::aliases::byte4 encodeSpatial(const linalg::aliases::float3& color255, const float threshold, linalg::aliases::float3* error, const float fullLevel, const float stillShift, const float whiteMixerThreshold255, const float invWhiteMixerMian255, const float whiteLedIntensity, const float invWhiteLedIntensity, const linalg::aliases::float3& whitePointRgb, LedString::ColorOrder colorOrder) const;

	Dithering dithering = Dithering::Classic;
	std::vector<ClassicState> classicStates;
	std::vector<LEDState> states;
	std::vector<linalg::aliases::float3> errors, nextErrors;
	unsigned int frameCounter = 0;
};
