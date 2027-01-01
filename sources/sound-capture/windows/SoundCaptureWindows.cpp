/* SoundCaptureWindows.cpp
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

// Sound capture on Windows through WASAPI (shared mode).
// Lists both recording endpoints (microphones, line-in) and playback endpoints (speakers, headphones).
// Playback endpoints are captured in loopback mode, i.e. what is being played on them,
// so music effects can follow the music instead of the microphone.

#include <sound-capture/windows/SoundCaptureWindows.h>
#include <utils/Logger.h>

#include <algorithm>
#include <cmath>
#include <vector>

#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <mmreg.h>
#include <propsys.h>

#pragma comment(lib, "ole32.lib")

#define SOUNDCAPWINDOWS_BUF_LENP 10
#define SOUNDCAPWINDOWS_TARGET_RATE 22050

namespace
{
	// PKEY_Device_FriendlyName {a45c254e-df1c-4efd-8020-67d146a850e0}, 14
	const PROPERTYKEY kFriendlyName = { { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } }, 14 };

	const QString kLoopbackSuffix = QStringLiteral(" (loopback)");

	template <class T> void safeRelease(T*& p)
	{
		if (p != nullptr)
		{
			p->Release();
			p = nullptr;
		}
	}

	// Keeps COM initialized for the lifetime of the object, whatever the thread's apartment.
	struct ComScope
	{
		HRESULT hr;
		ComScope() : hr(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
		~ComScope() { if (SUCCEEDED(hr)) CoUninitialize(); }
		bool usable() const { return SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE; }
	};

	struct Endpoint
	{
		QString name;	// name shown to the user and stored in the configuration
		std::wstring id;
		bool loopback;
	};

	QString friendlyName(IMMDevice* device)
	{
		QString result;
		IPropertyStore* props = nullptr;
		if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &props)))
		{
			PROPVARIANT value;
			PropVariantInit(&value);
			if (SUCCEEDED(props->GetValue(kFriendlyName, &value)) && value.vt == VT_LPWSTR)
				result = QString::fromWCharArray(value.pwszVal);
			PropVariantClear(&value);
			safeRelease(props);
		}
		return result;
	}

	void appendEndpoints(IMMDeviceEnumerator* enumerator, EDataFlow flow, std::vector<Endpoint>& list)
	{
		IMMDeviceCollection* collection = nullptr;
		if (FAILED(enumerator->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &collection)))
			return;

		UINT count = 0;
		collection->GetCount(&count);
		for (UINT i = 0; i < count; i++)
		{
			IMMDevice* device = nullptr;
			if (FAILED(collection->Item(i, &device)))
				continue;

			LPWSTR id = nullptr;
			if (SUCCEEDED(device->GetId(&id)))
			{
				QString name = friendlyName(device);
				if (name.isEmpty())
					name = QString::fromWCharArray(id);
				if (flow == eRender)
					name += kLoopbackSuffix;

				list.push_back({ name, std::wstring(id), flow == eRender });
				CoTaskMemFree(id);
			}
			safeRelease(device);
		}
		safeRelease(collection);
	}

	std::vector<Endpoint> enumerateEndpoints()
	{
		std::vector<Endpoint> list;
		IMMDeviceEnumerator* enumerator = nullptr;
		if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&enumerator)))
		{
			appendEndpoints(enumerator, eRender, list);
			appendEndpoints(enumerator, eCapture, list);
			safeRelease(enumerator);
		}

		// one alphabetical list, playback and recording devices mixed
		std::sort(list.begin(), list.end(), [](const Endpoint& a, const Endpoint& b) {
			return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
		});
		return list;
	}

	// Exact match first. Older versions stored winmm names cut to 31 characters, so accept a prefix of a recording device too.
	const Endpoint* findEndpoint(const std::vector<Endpoint>& list, const QString& name)
	{
		for (const auto& e : list)
			if (e.name.compare(name, Qt::CaseInsensitive) == 0)
				return &e;

		if (!name.isEmpty())
			for (const auto& e : list)
				if (!e.loopback && e.name.startsWith(name, Qt::CaseInsensitive))
					return &e;

		return nullptr;
	}

	// Reads one frame of the mix format and returns the mono value in the range -1..1
	struct SampleReader
	{
		bool isFloat = false;
		int bits = 16;
		int channels = 1;
		int blockAlign = 2;

		bool init(const WAVEFORMATEX* fmt)
		{
			channels = fmt->nChannels;
			bits = fmt->wBitsPerSample;
			blockAlign = fmt->nBlockAlign;

			WORD tag = fmt->wFormatTag;
			if (tag == WAVE_FORMAT_EXTENSIBLE && fmt->cbSize >= 22)
			{
				// KSDATAFORMAT_SUBTYPE_xxx is {0000tttt-0000-0010-8000-00aa00389b71} with tttt the classic format tag
				const WAVEFORMATEXTENSIBLE* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(fmt);
				static const BYTE baseTail[8] = { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 };
				const GUID& sub = ext->SubFormat;
				if (sub.Data2 != 0x0000 || sub.Data3 != 0x0010 || memcmp(sub.Data4, baseTail, 8) != 0)
					return false;
				tag = (WORD)sub.Data1;
			}

			if (tag == WAVE_FORMAT_IEEE_FLOAT)
				isFloat = (bits == 32);
			else if (tag != WAVE_FORMAT_PCM || (bits != 16 && bits != 24 && bits != 32))
				return false;

			return channels > 0 && (isFloat || tag == WAVE_FORMAT_PCM);
		}

		float read(const BYTE* frame) const
		{
			float sum = 0;
			const int bytesPerSample = bits / 8;
			for (int c = 0; c < channels; c++)
			{
				const BYTE* s = frame + c * bytesPerSample;
				if (isFloat)
					sum += *reinterpret_cast<const float*>(s);
				else if (bits == 16)
					sum += *reinterpret_cast<const int16_t*>(s) / 32768.0f;
				else if (bits == 24)
					sum += ((int32_t)((uint32_t)s[0] << 8 | (uint32_t)s[1] << 16 | (uint32_t)s[2] << 24) >> 8) / 8388608.0f;
				else
					sum += *reinterpret_cast<const int32_t*>(s) / 2147483648.0f;
			}
			return sum / channels;
		}
	};
}

WindowsSoundThread::WindowsSoundThread(LoggerName logger, QString device, SoundCapture* parent) :
	_logger(logger),
	_device(device),
	_parent(parent)
{
}

void WindowsSoundThread::exitNow()
{
	_exitNow = true;
}

void WindowsSoundThread::run()
{
	ComScope com;
	if (!com.usable())
	{
		Error(_logger, "Could not initialize COM for sound capture. Error code: {:#x}", (unsigned)com.hr);
		return;
	}

	const std::vector<Endpoint> endpoints = enumerateEndpoints();
	const Endpoint* endpoint = findEndpoint(endpoints, _device);
	if (endpoint == nullptr)
	{
		Error(_logger, "Could not find '{:s}' device for open", (_device));
		return;
	}

	IMMDeviceEnumerator* enumerator = nullptr;
	IMMDevice* device = nullptr;
	IAudioClient* audioClient = nullptr;
	IAudioCaptureClient* captureClient = nullptr;
	WAVEFORMATEX* mixFormat = nullptr;

	auto cleanup = [&]() {
		if (mixFormat != nullptr)
			CoTaskMemFree(mixFormat);
		mixFormat = nullptr;
		safeRelease(captureClient);
		safeRelease(audioClient);
		safeRelease(device);
		safeRelease(enumerator);
	};

	HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&enumerator);
	if (SUCCEEDED(hr))
		hr = enumerator->GetDevice(endpoint->id.c_str(), &device);
	if (SUCCEEDED(hr))
		hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&audioClient);
	if (SUCCEEDED(hr))
		hr = audioClient->GetMixFormat(&mixFormat);
	if (FAILED(hr))
	{
		Error(_logger, "Error during opening sound device '{:s}'. Error code: {:#x}", (_device), (unsigned)hr);
		cleanup();
		return;
	}

	SampleReader reader;
	if (!reader.init(mixFormat))
	{
		Error(_logger, "Unsupported sound format of device '{:s}': {:d} bits, tag {:#x}", (_device), mixFormat->wBitsPerSample, mixFormat->wFormatTag);
		cleanup();
		return;
	}

	const REFERENCE_TIME bufferDuration = 2000000; // 200 ms, in 100 ns units
	hr = audioClient->Initialize(AUDCLNT_SHAREMODE_SHARED, endpoint->loopback ? AUDCLNT_STREAMFLAGS_LOOPBACK : 0, bufferDuration, 0, mixFormat, nullptr);
	if (SUCCEEDED(hr))
		hr = audioClient->GetService(__uuidof(IAudioCaptureClient), (void**)&captureClient);
	if (SUCCEEDED(hr))
		hr = audioClient->Start();
	if (FAILED(hr))
	{
		Error(_logger, "Error during starting sound device '{:s}'. Error code: {:#x}", (_device), (unsigned)hr);
		cleanup();
		return;
	}

	Info(_logger, "Capturing {:s} '{:s}': {:d} Hz, {:d} channel(s), {:d} bits{:s}",
		(endpoint->loopback ? "playback" : "recording"), (_device),
		(int)mixFormat->nSamplesPerSec, (int)mixFormat->nChannels, (int)mixFormat->wBitsPerSample, (reader.isFloat ? " float" : ""));

	// Downmix to mono and resample to the 22050 Hz the analyzer expects (box filter: average of the source frames per output sample)
	const int periodSize = (1 << SOUNDCAPWINDOWS_BUF_LENP);
	std::vector<int16_t> soundBuffer(periodSize);
	int filled = 0;
	const double step = (double)mixFormat->nSamplesPerSec / SOUNDCAPWINDOWS_TARGET_RATE;
	double position = 0;
	double accumulator = 0;
	int accumulated = 0;
	ULONGLONG lastData = GetTickCount64();

	auto pushSample = [&](double v) {
		v = std::clamp(v * 32767.0, -32768.0, 32767.0);
		soundBuffer[filled++] = (int16_t)std::lround(v);
		if (filled == periodSize)
		{
			_parent->analyzeSpectrum(soundBuffer.data(), SOUNDCAPWINDOWS_BUF_LENP);
			filled = 0;
		}
	};

	while (!_exitNow)
	{
		UINT32 packetSize = 0;
		hr = captureClient->GetNextPacketSize(&packetSize);
		if (FAILED(hr))
		{
			Error(_logger, "Sound device '{:s}' stopped working. Error code: {:#x}", (_device), (unsigned)hr);
			break;
		}

		if (packetSize == 0)
		{
			// loopback delivers nothing at all while nothing plays: after a real gap feed silence,
			// so the lamps calm down instead of freezing on the last colors
			if (endpoint->loopback && GetTickCount64() - lastData > 100)
			{
				for (int i = 0; i < SOUNDCAPWINDOWS_TARGET_RATE / 100; i++)
					pushSample(0);
				accumulator = 0;
				accumulated = 0;
				position = 0;
			}
			Sleep(10);
			continue;
		}

		BYTE* data = nullptr;
		UINT32 frames = 0;
		DWORD flags = 0;
		hr = captureClient->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
		if (FAILED(hr))
		{
			Error(_logger, "Error while reading sound device '{:s}'. Error code: {:#x}", (_device), (unsigned)hr);
			break;
		}

		lastData = GetTickCount64();
		const bool silent = (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0;
		for (UINT32 f = 0; f < frames; f++)
		{
			accumulator += silent ? 0.0f : reader.read(data + (size_t)f * reader.blockAlign);
			accumulated++;
			position += 1;

			if (position >= step)
			{
				position -= step;
				pushSample(accumulator / accumulated);
				accumulator = 0;
				accumulated = 0;
			}
		}

		captureClient->ReleaseBuffer(frames);
	}

	audioClient->Stop();
	cleanup();
};


SoundCaptureWindows::SoundCaptureWindows(const QJsonDocument& effectConfig, QObject* parent)
	: SoundCapture(effectConfig, parent)
{
	_thread = nullptr;
	listDevices();
}


void SoundCaptureWindows::listDevices()
{
	ComScope com;
	if (!com.usable())
	{
		Error(_logger, "Could not initialize COM to list sound devices. Error code: {:#x}", (unsigned)com.hr);
		return;
	}

	for (const auto& endpoint : enumerateEndpoints())
		if (!_availableDevices.contains(endpoint.name))
			_availableDevices.append(endpoint.name);
}

SoundCaptureWindows::~SoundCaptureWindows()
{
	stopDevice();
}

void SoundCaptureWindows::start()
{
	if (_isActive && !_isRunning)
	{
		QStringList deviceList = _selectedDevice.split('|');

		if (deviceList.size() == 0)
		{
			Error(_logger, "Invalid device name: {:s}", (_selectedDevice));
		}

		QString device = deviceList.at(0).trimmed();
		_normalizedName = device;
		Info(_logger, "Opening device: {:s}", (_normalizedName));

		_isRunning = true;

		_thread = new WindowsSoundThread(_logger, device, this);
		_thread->setObjectName("SoundCapturing");
		connect(_thread, &WindowsSoundThread::finished, this, [=]() {stop(); });
		_thread->start();
	}
}

void SoundCaptureWindows::stop()
{
	stopDevice();
}

void SoundCaptureWindows::stopDevice()
{
	if (!_isRunning)
		return;

	Info(_logger, "Closing hardware sound driver: '{:s}'", (_normalizedName));

	_isRunning = false;

	if (_thread != nullptr)
	{
		_thread->disconnect(this);
		_thread->exitNow();
		_thread->quit();
		_thread->wait();
		delete _thread;
		_thread = nullptr;
	}

	Info(_logger, "Hardware sound driver is closed");
};
