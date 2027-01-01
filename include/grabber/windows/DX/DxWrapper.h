#pragma once

#include <base/SystemWrapper.h>
#include <grabber/windows/DX/DxGrabber.h>

class DxWrapper : public SystemWrapper
{
	Q_OBJECT

public:
	DxWrapper(const QString& device, const QString& configurationPath);
	QJsonObject getJsonInfo() override;

private:
	DxGrabber _grabber;
};
