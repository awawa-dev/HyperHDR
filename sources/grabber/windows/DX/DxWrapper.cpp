/* DxWrapper.cpp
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

#include <QMetaType>
#include <grabber/windows/DX/DxMonitor.h>
#include <grabber/windows/DX/DxWrapper.h>


DxWrapper::DxWrapper(const QString& device,
	const QString& configurationPath)
	: SystemWrapper("DX11_SYSTEM:" + device.left(14), &_grabber)
	, _grabber(device, configurationPath)
{
	qRegisterMetaType<Image<ColorRgb>>("Image<ColorRgb>");
	// The active source can change independently of the original setting.
	connect(&_grabber, &DxGrabber::SignalMonitorName, this, [this](const QString& name) { _grabberName = name; });
	connect(&_grabber, &Grabber::SignalNewCapturedFrame, this, &SystemWrapper::newCapturedFrameHandler, Qt::DirectConnection);
    connect(&_grabber, &Grabber::SignalCapturingException, this, &SystemWrapper::capturingExceptionHandler, Qt::DirectConnection);
}

QJsonObject DxWrapper::getJsonInfo()
{
	// Refresh on request even if capture is disabled. Preserve the legacy modes array for API clients.
	_grabber.getDevices();
	auto info = SystemWrapper::getJsonInfo();
	const auto monitors = DxMonitor::enumerate(_grabber.getVideoDevices());
	QJsonObject choices;
	for (auto it = monitors.cbegin(); it != monitors.cend(); ++it)
		choices.insert(it->device, QJsonObject{ { "id", it.key() }, { "name", it->name } });
	info["monitors"] = choices;
	info["dynamicMode"] = true;
	return info;
}
