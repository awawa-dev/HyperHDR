#pragma once

#include <QMap>
#include <QStringList>

namespace DxMonitor
{
	struct Monitor
	{
		QString device; // Current DXGI output name and adapter, never persisted as the monitor ID
		QString name;
		QString path; // Only valid for the current attachment
	};

	using Monitors = QMap<QString, Monitor>;

	// Maps a persistent selection to exactly one currently attached DXGI output.
	Monitors enumerate(const QStringList& devices);

	QString interfacePath(const QString& device, QString* driverName = nullptr);

	inline bool isMonitor(const QString& device)
	{
		return device.startsWith(QStringLiteral("dx11:"));
	}
}
