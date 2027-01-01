// SPDX-License-Identifier: MIT
#define NOMINMAX
#include <windows.h>
#include <roapi.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Devices.Display.h>
#include <winrt/Windows.Devices.Display.Core.h>

#include <QCryptographicHash>
#include <QScopeGuard>
#include <QSet>
#include <grabber/windows/DX/DxMonitor.h>

#pragma comment(lib, "windowsapp.lib")

namespace
{
	using namespace winrt::Windows::Devices::Display::Core;

	struct Target
	{
		QString id;
		QString name;
	};

	// StableMonitorId is opaque. Keep the hardware identifier out of the API and logs.
	QMap<QString, Target> getTargets()
	{
		QMap<QString, Target> targets;
		const HRESULT hr = RoInitialize(RO_INIT_MULTITHREADED);
		if (FAILED(hr) && hr != RPC_E_CHANGED_MODE)
			return targets;
		const auto cleanup = qScopeGuard([hr] {
			if (SUCCEEDED(hr))
				RoUninitialize();
		});

		try
		{
			// Don't retain a cached WinRT factory across RoUninitialize and subsequent retries.
			auto factory = winrt::try_get_activation_factory<DisplayManager, IDisplayManagerStatics>();
			if (!factory)
				return targets;
			auto manager = factory.Create(DisplayManagerOptions::None);
			for (const auto& target : manager.GetCurrentTargets())
			{
				if (target.IsStale())
				{
					targets.clear();
					break;
				}
				const auto path = target.DeviceInterfacePath();
				if (path.empty())
					continue;

				const auto id = target.StableMonitorId();
				if (id.empty())
					continue;

				const auto key = QString::fromWCharArray(path.c_str()).toUpper();
				if (targets.contains(key))
				{
					targets[key] = {};
					continue;
				}
				const auto hash = QCryptographicHash::hash(QString::fromWCharArray(id.c_str()).toUtf8(), QCryptographicHash::Sha256);
				Target& entry = targets[key];
				entry.id = "dx11:" + QString::fromLatin1(hash.toHex());
				if (const auto monitor = target.TryGetMonitor())
					entry.name = QString::fromWCharArray(monitor.DisplayName().c_str()).trimmed();
			}
			manager.Close();
		}
		catch (const winrt::hresult_error&)
		{
			// Older Windows versions and desktop switches can leave only logical outputs available.
			targets.clear();
		}

		return targets;
	}
}

QString DxMonitor::interfacePath(const QString& device, QString* driverName)
{
	const auto source = device.section('|', 0, 0).toStdWString();
	if (!source.starts_with(L"\\\\.\\DISPLAY"))
		return {};

	// EDD connects a DXGI GDI name to the current monitor interface. Skip cloned sources.
	DISPLAY_DEVICEW display{};
	display.cb = sizeof(display);
	QString path;
	for (DWORD i = 0; EnumDisplayDevicesW(source.c_str(), i, &display, EDD_GET_DEVICE_INTERFACE_NAME); ++i)
	{
		if (!(display.StateFlags & DISPLAY_DEVICE_ACTIVE))
			continue;
		if (!path.isEmpty() || !display.DeviceID[0])
			return {};
		path = QString::fromWCharArray(display.DeviceID).toUpper();
		if (driverName)
			*driverName = QString::fromWCharArray(display.DeviceString).trimmed();
	}
	return path;
}

DxMonitor::Monitors DxMonitor::enumerate(const QStringList& devices)
{
	Monitors monitors;
	const auto targets = getTargets();
	QSet<QString> seen;

	for (const auto& device : devices)
	{
		QString driverName;
		const auto path = interfacePath(device, &driverName);
		auto match = targets.value(path);
		if (match.id.isEmpty())
			continue;
		if (seen.contains(match.id))
		{
			monitors.remove(match.id);
			continue;
		}
		seen.insert(match.id);
		if (!driverName.isEmpty() && !driverName.contains("PnP", Qt::CaseInsensitive))
			match.name = driverName;
		monitors.insert(match.id, { device, match.name, path });
	}
	return monitors;
}
