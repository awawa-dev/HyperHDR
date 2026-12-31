/* DxGrabber.cpp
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
#define NOMINMAX

#include <algorithm>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <cstdio>
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <limits.h>
#include <DirectXMath.h>

#include <base/HyperHdrInstance.h>

#include <QDirIterator>
#include <QFileInfo>
#include <QCoreApplication>

#include <grabber/windows/DX/DxGrabber.h>
#include <grabber/windows/DX/DxMonitor.h>
#include <grabber/windows/DX/VertexShaderHyperHDR.h>
#include <grabber/windows/DX/PixelShaderHyperHDR.h>

#pragma comment (lib, "ole32.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3d11.lib")

#define CHECK(hr) SUCCEEDED(hr)
#define CLEAR(x) memset(&(x), 0, sizeof(x))

namespace
{
	enum class Selection { Output, Monitor, Primary, Pointer };

	Selection selectionFor(const QString& device)
	{
		if (device.compare(Grabber::AUTO_SETTING, Qt::CaseInsensitive) == 0)
			return Selection::Primary;
		if (device == QStringLiteral("dynamic"))
			return Selection::Pointer;
		return DxMonitor::isMonitor(device) ? Selection::Monitor : Selection::Output;
	}

	QString desktopSource(Selection selection)
	{
		// The Windows primary monitor contains the virtual desktop origin (0, 0).
		POINT point{};
		if (selection == Selection::Pointer && !GetCursorPos(&point))
			return {};

		const HMONITOR monitor = MonitorFromPoint(point, MONITOR_DEFAULTTONULL);
		MONITORINFOEXW info{};
		info.cbSize = sizeof(info);
		if (!monitor || !GetMonitorInfoW(monitor, &info))
			return {};
		if (selection == Selection::Primary && !(info.dwFlags & MONITORINFOF_PRIMARY))
			return {};
		return QString::fromWCharArray(info.szDevice);
	}

	QString outputForSource(const QStringList& devices, const QString& source)
	{
		for (const auto& device : devices)
			if (device.section('|', 0, 0) == source)
				return device;
		return {};
	}

	QString monitorIdForOutput(const DxMonitor::Monitors& monitors, const QString& output)
	{
		for (auto it = monitors.cbegin(); it != monitors.cend(); ++it)
			if (it->device == output)
				return it.key();
		return {};
	}
}

DxGrabber::DxGrabber(const QString& device, const QString& configurationPath)
	: Grabber(configurationPath, "DX11_SYSTEM:" + device.left(14))
	, _configurationPath(configurationPath)
	, _timer(new QTimer(this))
	, _retryTimer(new QTimer(this))
	, _monitorTimer(new QTimer(this))
	, _multiMonitor(false)

	, _dxRestartNow(false)
	, _d3dDevice(nullptr)
	, _d3dContext(nullptr)
{
	_timer->setTimerType(Qt::PreciseTimer);
	connect(_timer, &QTimer::timeout, this, &DxGrabber::grabFrame);

	_retryTimer->setSingleShot(true);
	connect(_retryTimer, &QTimer::timeout, this, &DxGrabber::restart);

	connect(_monitorTimer, &QTimer::timeout, this, &DxGrabber::checkMonitor);
}

QString DxGrabber::GetSharedLut()
{
	return QCoreApplication::applicationDirPath();
}

void DxGrabber::loadLutFile(PixelFormat color, bool silent)
{
	// load lut table
	QString fileName1 = QString("%1%2").arg(_configurationPath).arg("/lut_lin_tables.3d");
	QString fileName2 = QString("%1%2").arg(GetSharedLut()).arg("/lut_lin_tables.3d");

	Grabber::loadLutFile((!silent) ? _log : nullptr, color, QList<QString>{fileName1, fileName2});
}

void DxGrabber::setHdrToneMappingEnabled(int mode)
{
	if (_hdrToneMappingEnabled != mode || _lut.data() == nullptr)
	{
		_hdrToneMappingEnabled = mode;
		if (_lut.data() != nullptr || !mode)
			Debug(_log, "setHdrToneMappingMode to: {:s}", (mode == 0) ? "Disabled" : "Enabled");
		else
			Warning(_log, "setHdrToneMappingMode to: enable, but the LUT file is currently unloaded");


		loadLutFile(PixelFormat::RGB24);
	}
	else
		Debug(_log, "setHdrToneMappingMode nothing changed: {:s}", (mode == 0) ? "Disabled" : "Enabled");
}

DxGrabber::~DxGrabber()
{
	uninit();
}

void DxGrabber::uninit()
{
	// stop if the grabber was not stopped
	if (_initialized)
	{
		disconnect(this, &Grabber::SignalNewCapturedFrame, this, &DxGrabber::cacheHandler);
		_cacheImage = Image<ColorRgb>();

		stop();
		Debug(_log, "Uninit grabber: {:s}", (_deviceName));
	}

	_handles.clear();
	SafeRelease(&_d3dContext);
	SafeRelease(&_d3dDevice);

	_initialized = false;

	if (_dxRestartNow)
	{
		_dxRestartNow = false;
		_retryTimer->setInterval(1000);
		_retryTimer->start();
	}
}

void DxGrabber::newWorkerFrameHandler(unsigned int /*workerIndex*/, Image<ColorRgb> /*image*/, quint64 /*sourceCount*/, qint64 /*_frameBegin*/)
{
};

void DxGrabber::newWorkerFrameErrorHandler(unsigned int /*workerIndex*/, QString /*error*/, quint64 /*sourceCount*/)
{
};

void DxGrabber::restart()
{
	if (!_initialized)
	{
		start();
	}
}

void DxGrabber::checkMonitor()
{
	const auto selection = selectionFor(_deviceName);
	QString source;
	if (selection == Selection::Monitor)
	{
		// A display can be reassigned without a suspend event or DXGI_ERROR_ACCESS_LOST.
		// A replacement on the same connector may even reuse the interface path.
		getDevices();
		const auto current = DxMonitor::enumerate(getVideoDevices()).value(_deviceName);
		if (current.device == _actualDeviceName && current.path == _monitorPath)
			return;
		Info(_log, "Monitor attachment changed. Resolving the saved monitor again.");
	}
	else if (selection == Selection::Primary)
	{
		// A late-waking primary can replace the temporary primary without a DXGI error.
		source = desktopSource(selection);
		if (source.isEmpty())
			return;
		getDevices();
		const auto devices = getVideoDevices();
		const auto output = outputForSource(devices, source);
		if (output.isEmpty())
			return;
		if (output == _actualDeviceName)
		{
			// A reused output may hide a replacement. Missing metadata alone is not a change.
			const auto monitors = DxMonitor::enumerate(devices);
			const auto id = monitorIdForOutput(monitors, output);
			const auto path = id.isEmpty() ? DxMonitor::interfacePath(output) : monitors.value(id).path;
			if ((id.isEmpty() || id == _primaryId) && (path.isEmpty() || path == _monitorPath))
				return;
		}
	}
	else if (selection == Selection::Pointer)
	{
		source = desktopSource(selection);
		if (source.isEmpty() || source == _actualDeviceName.section('|', 0, 0))
		{
			_pendingSource.clear();
			return;
		}
		// Require two consecutive samples on the same monitor to ignore brief border crossings.
		if (_pendingSource != source)
		{
			_pendingSource = source;
			return;
		}
	}
	else
		return;

	uninit();
	// stop() clears pending samples. Forward the confirmed output to init().
	_pendingSource = source;
	start();
}

bool DxGrabber::init()
{
	Debug(_log, "init");

	if (!_initialized)
	{
		getDevices();
		QString foundDevice = _deviceName;
		const auto selection = selectionFor(_deviceName);
		const bool physical = selection == Selection::Monitor;

		if (selection == Selection::Primary || selection == Selection::Pointer)
		{
			const QString source = _pendingSource.isEmpty() ? desktopSource(selection) : _pendingSource;
			_pendingSource.clear();
			foundDevice = outputForSource(getVideoDevices(), source);
		}
		else if (physical)
		{
			// Never rewrite the saved preference or fall back to a reused DISPLAY number.
			const auto monitor = DxMonitor::enumerate(getVideoDevices()).value(_deviceName);
			foundDevice = monitor.device;
			_monitorPath = monitor.path;
			if (!foundDevice.isEmpty())
				Debug(_log, "Monitor '{:s}' resolved to '{:s}'", monitor.name, foundDevice);
		}

		if (!_deviceProperties.contains(foundDevice))
		{
			_retryTimer->start(5000);
			Error(_log, "Capture device '{:s}' unavailable. Retrying in 5 seconds.", _deviceName);
			return false;
		}


		Info(_log, "*************************************************************************************************");
		Info(_log, "Starting DX grabber. Selected: '{:s}' max width: {:d} ({:d}) @ {:d} fps", (foundDevice), _width, _height, _fps);
		Info(_log, "*************************************************************************************************");

		bool ready = initDirectX(foundDevice);
		QString label = _multiMonitor ? MULTI_MONITOR : QStringLiteral("DirectX 11");
		if (ready && !_multiMonitor)
		{
			// The topology may have changed between DXGI enumeration and DuplicateOutput1.
			const auto monitors = DxMonitor::enumerate(getVideoDevices());
			const auto id = monitorIdForOutput(monitors, foundDevice);
			const auto current = monitors.value(id);
			if ((physical && (id != _deviceName || current.path != _monitorPath)) ||
				(selection == Selection::Primary && desktopSource(selection) != foundDevice.section('|', 0, 0)))
			{
				Warning(_log, "Monitor changed during DX11 initialization. Retrying.");
				ready = false;
			}
			if (selection == Selection::Primary)
			{
				_primaryId = id;
				_monitorPath = id.isEmpty() ? DxMonitor::interfacePath(foundDevice) : current.path;
			}
			if (!current.name.isEmpty())
				label = current.name;
		}
		if (ready)
		{
			_retryTimer->stop();
			_actualDeviceName = foundDevice;
			emit SignalMonitorName(label);
			connect(this, &Grabber::SignalNewCapturedFrame, this, &DxGrabber::cacheHandler, Qt::UniqueConnection);
			_initialized = true;
		}
		else if (selection != Selection::Output)
		{
			uninit();
			_retryTimer->start(5000);
		}
	}

	return _initialized;
}


void DxGrabber::getDevices()
{
	IDXGIFactory1* pFactory = NULL;

	_deviceProperties.clear();

	if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&pFactory))))
	{
		Error(_log, "Can't enumerate devices");
		return;
	}

	IDXGIAdapter1* pAdapter;
	for (UINT i = 0; SUCCEEDED(pFactory->EnumAdapters1(i, &pAdapter)); i++)
	{
		DeviceProperties properties;
		DXGI_ADAPTER_DESC1 pDesc;

		if (FAILED(pAdapter->GetDesc1(&pDesc)))
		{
			SafeRelease(&pAdapter);
			continue;
		}

		IDXGIOutput* pOutput;
		UINT attached = 0;
		for (UINT j = 0; SUCCEEDED(pAdapter->EnumOutputs(j, &pOutput)); j++)
		{
			DXGI_OUTPUT_DESC oDesc;
			if (SUCCEEDED(pOutput->GetDesc(&oDesc)) && oDesc.AttachedToDesktop)
			{
				++attached;
				QString dev = QString::fromWCharArray(oDesc.DeviceName) + "|" + QString::fromWCharArray(pDesc.Description);
				_deviceProperties.insert(dev, properties);
			}

			SafeRelease(&pOutput);
		}

		if (attached > 1)
		{
			_deviceProperties.insert(MULTI_MONITOR + "|" + QString::fromWCharArray(pDesc.Description), properties);
		}

		SafeRelease(&pAdapter);
	}
	SafeRelease(&pFactory);
}

bool DxGrabber::start()
{
	try
	{
		// stop() pauses the frame timer but keeps the duplication handle across sleep.
		const auto selection = selectionFor(_deviceName);
		if (_initialized && !_timer->isActive() && selection != Selection::Output)
			uninit();

		if (init())
		{
			for (auto&& display : _handles)
			{
				display->resetStats();
			}

			_timer->setInterval(1000 / _fps);
			_timer->start();
			if (selection != Selection::Output)
				_monitorTimer->start(selection == Selection::Pointer ? 120 : 1000);
			Info(_log, "Started");
			return true;
		}
	}
	catch (std::exception& e)
	{
		Error(_log, "start failed ({:s})", e.what());
	}

	return false;
}

void DxGrabber::stop()
{
	_monitorTimer->stop();
	_pendingSource.clear();

	if (_initialized)
	{
		_timer->stop();
		Info(_log, "Stopped");
	}

	_retryTimer->stop();
}

bool DxGrabber::initDirectX(QString selectedDeviceName)
{
	bool result = false, exitNow = false;
	IDXGIFactory2* pFactory = NULL;

	if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory2), (void**)&pFactory)))
	{
		Error(_log, "Could not create IDXGIFactory2");
		return result;
	}

	IDXGIAdapter1* pAdapter;
	for (UINT i = 0; !exitNow && SUCCEEDED(pFactory->EnumAdapters1(i, &pAdapter)); i++)
	{
		DXGI_ADAPTER_DESC1 pDesc{};

		if (FAILED(pAdapter->GetDesc1(&pDesc)))
		{
			SafeRelease(&pAdapter);
			continue;
		}

		QString multiName = MULTI_MONITOR + "|" + QString::fromWCharArray(pDesc.Description);

		_multiMonitor = (selectedDeviceName == multiName);

		IDXGIOutput* pOutput;


		for (UINT j = 0; (!exitNow || (_multiMonitor && result)) && SUCCEEDED(pAdapter->EnumOutputs(j, &pOutput)); j++)
		{
			DXGI_OUTPUT_DESC oDesc{};
			if (FAILED(pOutput->GetDesc(&oDesc)) || !oDesc.AttachedToDesktop)
			{
				SafeRelease(&pOutput);
				continue;
			}

			QString currentName = (QString::fromWCharArray(oDesc.DeviceName) + "|" + QString::fromWCharArray(pDesc.Description));

			exitNow = (currentName == selectedDeviceName) || _multiMonitor;

			if (exitNow)
			{
				IDXGIOutput6* pOutput6 = nullptr;

				if (CHECK(pOutput->QueryInterface(__uuidof(IDXGIOutput6), reinterpret_cast<void**>(&pOutput6))))
				{
					if (_d3dDevice == nullptr)
					{
						HRESULT findDriver = E_FAIL;
						D3D_FEATURE_LEVEL featureLevel;
						std::vector<D3D_DRIVER_TYPE> driverTypes{
							D3D_DRIVER_TYPE_HARDWARE,
							D3D_DRIVER_TYPE_WARP,
							D3D_DRIVER_TYPE_REFERENCE,
							D3D_DRIVER_TYPE_UNKNOWN
						};

						CLEAR(featureLevel);

						for (auto& driverType : driverTypes)
						{
							findDriver = D3D11CreateDevice(pAdapter, driverType,
								nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
								D3D11_SDK_VERSION, &_d3dDevice, &featureLevel, &_d3dContext);

							if (SUCCEEDED(findDriver))
							{
								switch (driverType)
								{
									case D3D_DRIVER_TYPE_HARDWARE: Info(_log, "Selected D3D_DRIVER_TYPE_HARDWARE"); break;
									case D3D_DRIVER_TYPE_WARP: Info(_log, "Selected D3D_DRIVER_TYPE_WARP"); break;
									case D3D_DRIVER_TYPE_REFERENCE: Info(_log, "Selected D3D_DRIVER_TYPE_REFERENCE"); break;
									case D3D_DRIVER_TYPE_UNKNOWN: Info(_log, "Selected D3D_DRIVER_TYPE_UNKNOWN"); break;
								}

								break;
							}
						}

						if (!SUCCEEDED(findDriver))
						{
							_d3dContext = nullptr;
						}
					}
					
					if (_d3dDevice != nullptr)
					{
						HRESULT status = E_FAIL;
						DXGI_OUTPUT_DESC1 descGamut;

						std::unique_ptr<DisplayHandle> display = std::make_unique<DisplayHandle>();
						display->name = currentName;
						display->targetMonitorNits = _targetMonitorNits;

						pOutput6->GetDesc1(&descGamut);

						display->wideGamut = descGamut.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
						Info(_log, "Gamut: {:s}, min nits: {:0.2f}, max nits: {:0.2f}, max frame nits: {:0.2f}, white point: [{:0.2f}, {:0.2f}]",
									std::string_view((display->wideGamut) ? "HDR" : "SDR"), descGamut.MinLuminance, descGamut.MaxLuminance, descGamut.MaxFullFrameLuminance,
									descGamut.WhitePoint[0], descGamut.WhitePoint[1]);

						if (display->wideGamut && display->targetMonitorNits == 0)
						{
							Warning(_log, "Target SDR brightness is set to {:d} nits. Disabling wide gamut.", display->targetMonitorNits);
							display->wideGamut = false;
						}

						if (_hardware && display->wideGamut)
						{
							Info(_log, "Using wide gamut for HDR. Target SDR brightness: {:d} nits", display->targetMonitorNits);

							std::vector<DXGI_FORMAT> wideFormat({ DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R10G10B10A2_UNORM });
							status = pOutput6->DuplicateOutput1(_d3dDevice, 0, static_cast<UINT>(wideFormat.size()), wideFormat.data(), &display->d3dDuplicate);

							if (!CHECK(status))
							{
								Warning(_log, "No support for DXGI_FORMAT_R16G16B16A16_FLOAT/DXGI_FORMAT_R10G10B10A2_UNORM. Fallback to BGRA");
								display->wideGamut = false;
							}
						}

						if (!CHECK(status))
						{
							Info(_log, "Using BGRA format");

							DXGI_FORMAT rgbFormat = DXGI_FORMAT_B8G8R8A8_UNORM;
							status = pOutput6->DuplicateOutput1(_d3dDevice, 0, 1, &rgbFormat, &display->d3dDuplicate);
						}

						if (CHECK(status))
						{
							CLEAR(display->surfaceProperties);
							display->d3dDuplicate->GetDesc(&display->surfaceProperties);

							Info(_log, "Surface format: {:d}", static_cast<int>(display->surfaceProperties.ModeDesc.Format));

							int targetSizeX = display->surfaceProperties.ModeDesc.Width, targetSizeY = display->surfaceProperties.ModeDesc.Height;

							if (display->surfaceProperties.Rotation == DXGI_MODE_ROTATION::DXGI_MODE_ROTATION_ROTATE90 ||
								display->surfaceProperties.Rotation == DXGI_MODE_ROTATION::DXGI_MODE_ROTATION_ROTATE270)
							{
								std::swap(targetSizeX, targetSizeY);
							}

							if (_hardware)
							{								
								display->actualWidth = targetSizeX;
								display->actualHeight = targetSizeY;

								if (!display->wideGamut)
								{
									int maxSize = std::max(display->actualWidth, display->actualHeight);

									display->actualDivide = 0;
									while (maxSize > _width)
									{
										display->actualDivide++;
										maxSize >>= 1;
									}

									targetSizeX >>= display->actualDivide;
									targetSizeY >>= display->actualDivide;
								}
								else
								{
									display->actualDivide = -1;
									getTargetSystemFrameDimension(display->actualWidth, display->actualHeight, targetSizeX, targetSizeY);
								}
							}

							D3D11_TEXTURE2D_DESC sourceTextureDesc{};
							CLEAR(sourceTextureDesc);
							sourceTextureDesc.Width = targetSizeX;
							sourceTextureDesc.Height = targetSizeY;
							sourceTextureDesc.ArraySize = 1;
							sourceTextureDesc.MipLevels = 1;
							sourceTextureDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
							sourceTextureDesc.SampleDesc.Count = 1;
							sourceTextureDesc.SampleDesc.Quality = 0;
							sourceTextureDesc.Usage = D3D11_USAGE_STAGING;
							sourceTextureDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
							sourceTextureDesc.MiscFlags = 0;
							sourceTextureDesc.BindFlags = 0;
							if (CHECK(_d3dDevice->CreateTexture2D(&sourceTextureDesc, NULL, &display->d3dSourceTexture)))
							{
								_actualVideoFormat = PixelFormat::XRGB;
								display->actualWidth = _actualWidth = sourceTextureDesc.Width;
								display->actualHeight = _actualHeight = sourceTextureDesc.Height;

								loadLutFile(PixelFormat::RGB24);
								_frameByteSize = display->actualWidth * display->actualHeight * 4;
								_lineLength = display->actualWidth * 4;

								if (_hardware)
								{
									result = initShaders(*display);
									if (result)
									{										
										Info(_log, "The DX11 device has been initialized. Hardware acceleration is enabled");
										_handles.emplace_back(std::move(display));
									}
									else
									{
										Error(_log, "CreateShaders failed");
										uninit();
									}	
								}
								else
								{
									result = true;
									_handles.emplace_back(std::move(display));
									Info(_log, "The DX11 device has been initialized. Hardware acceleration is disabled");
								}
							}
							else
							{
								Error(_log, "CreateTexture2D failed");
								uninit();
							}
						}
						else
						{
							uninit();

							if (status == E_ACCESSDENIED)
							{
								Error(_log, "The device is temporarily unavailable. Will try in 5 seconds again.");
								_retryTimer->setInterval(5000);
								_retryTimer->start();
							}
							else
								Error(_log, "Could not create a mirror for d3d device (busy resources?). Code: {:d}", status);
						}
					}
					else
						Error(_log, "Could not found any d3d device");

					SafeRelease(&pOutput6);
				}
				else
					Error(_log, "Cast to IDXGIOutput1 failed");
			}
			SafeRelease(&pOutput);
		}
		SafeRelease(&pAdapter);
	}

	SafeRelease(&pFactory);

	if (!result && _handles.size() > 0)
	{
		uninit();
	}

	return result;
}

bool DxGrabber::initShaders(DisplayHandle& display)
{
	HRESULT status;

	std::unique_ptr<CD3D11_TEXTURE2D_DESC> descConvert;

	if (display.actualDivide < 0)
		descConvert = std::make_unique<CD3D11_TEXTURE2D_DESC>(
						DXGI_FORMAT_B8G8R8A8_UNORM,
						display.actualWidth, display.actualHeight,
						1,
						1,
						D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE,
						D3D11_USAGE_DEFAULT,
						0,
						1);
	else
		descConvert = std::make_unique<CD3D11_TEXTURE2D_DESC>(
						DXGI_FORMAT_B8G8R8A8_UNORM,
						display.surfaceProperties.ModeDesc.Width, display.surfaceProperties.ModeDesc.Height,
						1,
						display.actualDivide + 1,
						D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE,
						D3D11_USAGE_DEFAULT,
						0,
						1,
						0,
						D3D11_RESOURCE_MISC_GENERATE_MIPS);

	if (display.surfaceProperties.Rotation == DXGI_MODE_ROTATION::DXGI_MODE_ROTATION_ROTATE90 ||
		display.surfaceProperties.Rotation == DXGI_MODE_ROTATION::DXGI_MODE_ROTATION_ROTATE270)
	{
		std::swap(descConvert->Width, descConvert->Height);
	}

	status = _d3dDevice->CreateTexture2D(descConvert.get(), nullptr, &display.d3dConvertTexture);
	if (CHECK(status))
	{
		if (display.actualDivide < 0)
		{
			CD3D11_RENDER_TARGET_VIEW_DESC rtvDesc(
				D3D11_RTV_DIMENSION_TEXTURE2D,
				DXGI_FORMAT_B8G8R8A8_UNORM);

			status = _d3dDevice->CreateRenderTargetView(display.d3dConvertTexture, &rtvDesc, &display.d3dRenderTargetView);
			if (CHECK(status))
			{
				_d3dContext->OMSetRenderTargets(1, &display.d3dRenderTargetView, NULL);
			}
			else
				Error(_log, "CreateRenderTargetView failed. Reason: {:x}", status);
		}
		else
		{
			D3D11_SHADER_RESOURCE_VIEW_DESC shaderDesc = {};

			CLEAR(shaderDesc);
			shaderDesc.Format = descConvert->Format;
			shaderDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
			shaderDesc.Texture2D.MipLevels = descConvert->MipLevels;;
			
			status = _d3dDevice->CreateShaderResourceView(display.d3dConvertTexture, &shaderDesc, &display.d3dConvertTextureView);
			return CHECK(status);
		}
	}
	else
		Error(_log, "CreateConvertTexture2D failed. Reason: {:x}", status);

	if (CHECK(status))
	{
		status = _d3dDevice->CreateVertexShader(g_VertexShaderHyperHDR, sizeof(g_VertexShaderHyperHDR), nullptr, &display.d3dVertexShader);
		if (CHECK(status))
		{
			_d3dContext->VSSetShader(display.d3dVertexShader, NULL, 0);
			_d3dContext->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
		}
		else
			Error(_log, "Could not create vertex shaders. Reason: {:x}", status);
	}

	if (CHECK(status))
	{
		status = _d3dDevice->CreatePixelShader(g_PixelShaderHyperHDR, sizeof(g_PixelShaderHyperHDR), nullptr, &display.d3dPixelShader);
		if (CHECK(status))
		{
			_d3dContext->PSSetShader(display.d3dPixelShader, NULL, 0);
		}
		else
			Error(_log, "Could not create pixel shaders. Reason: {:x}", status);
	}

	if (CHECK(status))
	{
		D3D11_INPUT_ELEMENT_DESC layout[] = { {"SV_Position", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0}, };
		UINT numElements = ARRAYSIZE(layout);

		status = _d3dDevice->CreateInputLayout(layout, numElements, g_VertexShaderHyperHDR, sizeof(g_VertexShaderHyperHDR), &display.d3dVertexLayout);
		if (CHECK(status))
			_d3dContext->IASetInputLayout(display.d3dVertexLayout);
		else
			Error(_log, "Could not create vertex layout. Reason: {:x}", status);
	}

	if (CHECK(status))
	{
		D3D11_SAMPLER_DESC sDesc{};
		CLEAR(sDesc);

		sDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		sDesc.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
		sDesc.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
		sDesc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
		sDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
		sDesc.MinLOD = 0;
		sDesc.MaxLOD = D3D11_FLOAT32_MAX;
		status = _d3dDevice->CreateSamplerState(&sDesc, &display.d3dSampler);
		if (CHECK(status))
			_d3dContext->PSSetSamplers(0, 1, &display.d3dSampler);
		else
			Error(_log, "Could not create the sampler. Reason: {:x}", status);
	}

	if (CHECK(status))
	{
		DirectX::XMFLOAT4 params = { static_cast<float>(display.targetMonitorNits), 18.8515625f - 18.6875f * display.targetMonitorNits, 0.0, 0.0 };

		D3D11_BUFFER_DESC cbDesc;
		CLEAR(cbDesc);
		cbDesc.ByteWidth = sizeof(params);
		cbDesc.Usage = D3D11_USAGE_DYNAMIC;
		cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

		D3D11_SUBRESOURCE_DATA initData;
		CLEAR(initData);
		initData.pSysMem = &params;

		status = _d3dDevice->CreateBuffer(&cbDesc, &initData, &display.d3dBuffer);

		if (CHECK(status))
		{
			_d3dContext->VSSetConstantBuffers(0, 1, &display.d3dBuffer);
		}
		else
			Error(_log, "Could not create constant buffer. Reason: {:x}", status);
	}


	if (CHECK(status))
	{
		D3D11_VIEWPORT vp{};
		CLEAR(vp);

		vp.Width = static_cast<FLOAT>(descConvert->Width);
		vp.Height = static_cast<FLOAT>(descConvert->Height);
		vp.MinDepth = 0.0f;
		vp.MaxDepth = 1.0f;
		vp.TopLeftX = 0;
		vp.TopLeftY = 0;

		_d3dContext->RSSetViewports(1, &vp);

		return true;
	}

	return false;
}

HRESULT DxGrabber::deepScaledCopy(DisplayHandle& display, ID3D11Texture2D* source)
{
	HRESULT status = S_OK;	
	
	if (display.actualDivide >= 0)
	{		
		_d3dContext->CopySubresourceRegion(display.d3dConvertTexture, 0, 0, 0, 0, source, 0, NULL);
		_d3dContext->GenerateMips(display.d3dConvertTextureView);
		_d3dContext->CopySubresourceRegion(display.d3dSourceTexture, 0, 0, 0, 0, display.d3dConvertTexture, display.actualDivide, NULL);
	}
	else
	{
		D3D11_TEXTURE2D_DESC sourceDesc;
		D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};

		CLEAR(srvDesc);
		CLEAR(sourceDesc);

		source->GetDesc(&sourceDesc);

		if (sourceDesc.Format != DXGI_FORMAT_R16G16B16A16_FLOAT && sourceDesc.Format != DXGI_FORMAT_R10G10B10A2_UNORM)
			return E_INVALIDARG;

		srvDesc.Format = sourceDesc.Format;
		srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
		srvDesc.Texture2D.MostDetailedMip = 0;
		srvDesc.Texture2D.MipLevels = 1;

		ID3D11ShaderResourceView* rv = nullptr;
		status = _d3dDevice->CreateShaderResourceView(source, &srvDesc, &rv);

		if (!CHECK(status))
		{
			if (display.warningCounter > 0)
			{
				Error(_log, "CreateShaderResourceView failed ({:d}). Reason: {:d}", display.warningCounter--, status);
			}
			return status;
		}
		else
			_d3dContext->PSSetShaderResources(0, 1, &rv);

		_d3dContext->Draw(4, 0);
		_d3dContext->CopyResource(display.d3dSourceTexture, display.d3dConvertTexture);
		SafeRelease(&rv);
	}

	return status;
}

void DxGrabber::grabFrame()
{
	if (_handles.size() == 0)
		return;
	
	if (_multiMonitor)
	{
		int width = 0;
		int height = 0;
		bool useCache = false;
		std::list<std::pair<int, Image<ColorRgb>>> images;

		for (auto&& display : _handles)
		{
			Image<ColorRgb> image;
			auto result = captureFrame(*display, image);

			if (result < 0)
				return;
			else if (result == 0)
			{
				useCache = true;
			}
			else
			{
				images.push_back(std::pair<int, Image<ColorRgb>>(width, image));
			}

			int targetSizeX = 0, targetSizeY = 0;
			getTargetSystemFrameDimension(display->actualWidth, display->actualHeight, targetSizeX, targetSizeY);

			if (_reorderDisplays > 0 && result == 0)
			{
				images.push_back(std::pair<int, Image<ColorRgb>>(width, Image<ColorRgb>(targetSizeX, 1)));
			}

			width += targetSizeX;
			height = std::max(targetSizeY, height);
		}

		if (useCache && (static_cast<int>(_cacheImage.width()) != width || static_cast<int>(_cacheImage.height()) != height))
		{
			Warning(_log, "Invalid cached image size. Cached: {:d} x {:d} vs new: {:d} x {:d}", _cacheImage.width(), _cacheImage.height(), width, height);
			return;
		}

		Image<ColorRgb> image(width, height);

		if (useCache)
		{
			memcpy(image.rawMem(), _cacheImage.rawMem(), image.size());
		}
		else
		{
			memset(image.rawMem(), 0, image.size());
		}

		if (_reorderDisplays > 0)
		{
			for (int permutation = 0;
					permutation < _reorderDisplays &&
					std::next_permutation(images.begin(), images.end(),
						[=](const std::pair<int, Image<ColorRgb>>& a, const std::pair<int, Image<ColorRgb>>& b)
							{
								return a.first < b.first;
							});
					permutation++);

			int targetX = 0;
			for (auto it = images.begin(); it != images.end(); ++it)
			{
				it->first = targetX;
				targetX += it->second.width();
			}
		}

		for (auto&& source : images)
			if (_reorderDisplays == 0 || source.second.height() > 1)
			{
				image.insertHorizontal(source.first, source.second);
			}

		if (_signalDetectionEnabled)
		{
			if (checkSignalDetectionManual(image))
				emit SignalNewCapturedFrame(image);
		}
		else
			emit SignalNewCapturedFrame(image);
	}
	else
	{
		captureFrame(*_handles.front());
	}
}

void DxGrabber::captureFrame(DisplayHandle& display)
{
	DXGI_OUTDUPL_FRAME_INFO infoFrame{};
	IDXGIResource* resourceDesktop = nullptr;

	auto status = display.d3dDuplicate->AcquireNextFrame(0, &infoFrame, &resourceDesktop);

	if (CHECK(status))
	{
		D3D11_MAPPED_SUBRESOURCE internalMap{};
		ID3D11Texture2D* texDesktop = nullptr;

		CLEAR(internalMap);

		status = resourceDesktop->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&texDesktop);

		if (CHECK(status) && texDesktop != nullptr)
		{
			if (_hardware)
			{
				status = deepScaledCopy(display, texDesktop);

				if (!CHECK(status))
				{
					Error(_log, "DeepScaledCopy failed. Reason: {:d}", status);
				}
			}
			else
			{
				_d3dContext->CopyResource(display.d3dSourceTexture, texDesktop);
			}

			if (CHECK(status) && CHECK(_d3dContext->Map(display.d3dSourceTexture, 0, D3D11_MAP_READ, 0, &internalMap)))
			{
				bool useLut = !(_hardware && display.wideGamut);
				if (_hdrToneMappingEnabled && !_lutBufferInit && useLut)
				{
					loadLutFile(PixelFormat::RGB24, true);
					pleaseWaitForLut(false);
				}
				else
				{
					processSystemFrameBGRA((uint8_t*)internalMap.pData, (int)internalMap.RowPitch, _hdrToneMappingEnabled && useLut);
				}
				_d3dContext->Unmap(display.d3dSourceTexture, 0);
			}
			else
			{
				Error(_log, "Cannot copy or map texture. Reason: {:d}. Restarting...", status);
				_dxRestartNow = true;
			}

			SafeRelease(&texDesktop);
		}
		else
		{
			Error(_log, "ResourceDesktop->QueryInterface failed. Reason: {:d}", status);
			_dxRestartNow = true;
		}
	}
	else if (status == DXGI_ERROR_WAIT_TIMEOUT)
	{
		if (display.warningCounter > 0)
		{
			Debug(_log, "AcquireNextFrame didn't return the frame. Just warning: the screen has not changed?");
			display.warningCounter--;
		}

		if (_cacheImage.width() > 1)
		{
			emit SignalNewCapturedFrame(_cacheImage);
		}
	}
	else if (status == DXGI_ERROR_ACCESS_LOST)
	{
		Error(_log, "Lost DirectX capture context. Stopping.");
		_dxRestartNow = true;
	}
	else if (status == DXGI_ERROR_INVALID_CALL)
	{
		Error(_log, "DirectX invalid call. Stopping.");
		_dxRestartNow = true;
	}
	else
	{
		Error(_log, "AcquireNextFrame failed. Reason: {:d}", status);
	}

	SafeRelease(&resourceDesktop);

	display.d3dDuplicate->ReleaseFrame();

	if (_dxRestartNow)
	{
		uninit();
	}
}

int DxGrabber::captureFrame(DisplayHandle& display, Image<ColorRgb>& image)
{
	int result = -1;
	DXGI_OUTDUPL_FRAME_INFO infoFrame{};
	IDXGIResource* resourceDesktop = nullptr;

	auto status = display.d3dDuplicate->AcquireNextFrame(0, &infoFrame, &resourceDesktop);

	if (CHECK(status))
	{
		D3D11_MAPPED_SUBRESOURCE internalMap{};
		ID3D11Texture2D* texDesktop = nullptr;

		CLEAR(internalMap);

		status = resourceDesktop->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&texDesktop);

		if (CHECK(status) && texDesktop != nullptr)
		{
			if (_hardware)
			{
				status = deepScaledCopy(display, texDesktop);

				if (!CHECK(status))
				{
					Error(_log, "DeepScaledCopy failed. Reason: {:d}", status);
				}
			}
			else
			{
				_d3dContext->CopyResource(display.d3dSourceTexture, texDesktop);
			}

			if (CHECK(status) && CHECK(_d3dContext->Map(display.d3dSourceTexture, 0, D3D11_MAP_READ, 0, &internalMap)))
			{
				int lineSize = (int)internalMap.RowPitch;
				bool useLut = !(_hardware && display.wideGamut);
				int targetSizeX, targetSizeY;
				int divide = getTargetSystemFrameDimension(display.actualWidth, display.actualHeight, targetSizeX, targetSizeY);

				image = Image<ColorRgb>(targetSizeX, targetSizeY);

				if (_hdrToneMappingEnabled && !_lutBufferInit && useLut)
				{
					loadLutFile(PixelFormat::RGB24, true);
					pleaseWaitForLut(false);
				}
				else
				{
					FrameDecoder::processSystemImageBGRA(image, targetSizeX, targetSizeY, 0, 0, (uint8_t*)internalMap.pData, display.actualWidth, display.actualHeight, divide, (_hdrToneMappingEnabled == 0 || !_lutBufferInit || !useLut) ? nullptr : _lut.data(), lineSize);
				}

				result = 1;
				_d3dContext->Unmap(display.d3dSourceTexture, 0);
			}
			else
			{
				Error(_log, "Cannot copy or map texture. Reason: {:d}. Restarting...", status);
				_dxRestartNow = true;
			}

			SafeRelease(&texDesktop);
		}
		else if (display.warningCounter > 0)
		{
			Error(_log, "ResourceDesktop->QueryInterface failed. Reason: {:d}", status);
			display.warningCounter--;
		}
	}
	else if (status == DXGI_ERROR_WAIT_TIMEOUT)
	{
		if (display.warningCounter > 0)
		{
			Debug(_log, "AcquireNextFrame didn't return the frame. Just warning: the screen has not changed?");
			display.warningCounter--;
		}

		if (_cacheImage.width() > 1)
		{
			result = 0;
		}
	}
	else if (status == DXGI_ERROR_ACCESS_LOST)
	{
		Error(_log, "Lost DirectX capture context. Stopping.");
		_dxRestartNow = true;
	}
	else if (status == DXGI_ERROR_INVALID_CALL)
	{
		Error(_log, "DirectX invalid call. Stopping.");
		_dxRestartNow = true;
	}
	else if (display.warningCounter > 0)
	{
		Error(_log, "AcquireNextFrame failed. Reason: {:d}", status);
		display.warningCounter--;
	}

	SafeRelease(&resourceDesktop);

	display.d3dDuplicate->ReleaseFrame();

	if (_dxRestartNow)
	{
		uninit();
	}

	return result;
}


void DxGrabber::setCropping(unsigned cropLeft, unsigned cropRight, unsigned cropTop, unsigned cropBottom)
{
	_cropLeft = cropLeft;
	_cropRight = cropRight;
	_cropTop = cropTop;
	_cropBottom = cropBottom;
}

void DxGrabber::cacheHandler(const Image<ColorRgb>& image)
{
	_cacheImage = image;
}
