#pragma once

#ifndef PCH_ENABLED
	#include <QString>
	#include <memory>
	#include <vector>
#endif

#include <led-drivers/LedDevice.h>

// Ambiglow, the LEDs on the back of Philips Evnia monitors. They are driven by an ENE controller connected to the monitor's internal USB hub.
// A frame is a single vendor control transfer that writes the RGB colors into the color buffer of the controller.
// The Ambiglow menu of the monitor must be set to "Static Mode", otherwise its own effects overwrite the colors.
class DriverUsbEvnia : public LedDevice
{
public:
	explicit DriverUsbEvnia(const QJsonObject& deviceConfig);
	~DriverUsbEvnia() override;
	static LedDevice* construct(const QJsonObject& deviceConfig);

	QJsonObject discover(const QJsonObject& params) override;

protected:
	void setInError(const QString& errorMsg) override;

private:
	class UsbDevice; // the USB access (Windows: WinUSB, Linux: usbfs), knows nothing about the LEDs

	bool init(QJsonObject deviceConfig) override;
	int open() override;
	int close() override;
	int writeFiniteColors(const std::vector<ColorRgb>& ledValues) override;

	QString _output; // path of the chosen monitor or "auto"
	std::unique_ptr<UsbDevice> _usb;

	static bool isRegistered;
};
