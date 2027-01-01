#include <led-drivers/usb/DriverUsbEvnia.h>

#ifndef PCH_ENABLED
	#include <QFile>
	#include <QJsonArray>
	#include <QJsonDocument>
	#include <QJsonObject>
#endif

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <system_error>
#include <QDirIterator>

#if defined(_WIN32)
	#ifndef NOMINMAX
		#define NOMINMAX
	#endif
	#include <windows.h>
	#include <setupapi.h>
	#include <winusb.h>
#else
	#include <fcntl.h>
	#include <linux/usbdevice_fs.h>
	#include <sys/ioctl.h>
	#include <unistd.h>
#endif

namespace
{
	constexpr uint16_t EVNIA_VENDOR_ID = 0x0cf2;
	constexpr uint16_t EVNIA_PRODUCT_IDS[] = { 0xa201, 0xb201 }; // e.g. 34M2C8600, 49M2C8900L

	constexpr uint8_t REQUEST_TYPE_WRITE = 0x40; // host to device, vendor, device
	constexpr uint8_t REQUEST_WRITE = 0x80;
	constexpr uint16_t COLOR_BUFFER_ADDRESS = 0xc450;
	constexpr size_t MAX_LEDS = 50; // the most LEDs an Evnia model has, nothing may be written past them
	constexpr unsigned int TIMEOUT_MS = 1000;
	constexpr int RETRY_MS = 2500;

	struct UsbDeviceInfo
	{
		QString path; // Linux: sysfs directory (depends on the USB port only, unlike /dev/bus/usb/...), Windows: path of the WinUSB interface
		uint16_t vendorId = 0;
		uint16_t productId = 0;
	};

#if defined(_WIN32)
	// The controller reports this interface GUID in its Microsoft OS descriptor, Windows assigns WinUSB to it without any additional driver
	constexpr GUID EVNIA_INTERFACE_GUID = { 0x6987b675, 0x8cbc, 0x4bd3, { 0xa5, 0x57, 0xc6, 0x27, 0xce, 0xa2, 0x23, 0xdc } };
#else
	QString readText(const QString& path)
	{
		QFile file(path);
		return file.open(QIODevice::ReadOnly | QIODevice::Text) ? QString::fromUtf8(file.readAll()).trimmed() : QString();
	}
#endif

	QString errorText(int error)
	{
		return QString::fromStdString(std::system_category().message(error));
	}
}

class DriverUsbEvnia::UsbDevice
{
public:
	UsbDevice() = default;
	~UsbDevice();
	UsbDevice(const UsbDevice&) = delete;
	UsbDevice& operator=(const UsbDevice&) = delete;

	// every supported controller present in the system
	static std::vector<UsbDeviceInfo> enumerateDevices();

	// both return an empty string on success, otherwise the reason of the failure
	QString open(const UsbDeviceInfo& device);
	QString write(uint16_t address, const uint8_t* data, size_t size);

private:
#if defined(_WIN32)
	HANDLE _file = INVALID_HANDLE_VALUE;
	WINUSB_INTERFACE_HANDLE _handle = nullptr;
#else
	int _handle = -1;
#endif
};

DriverUsbEvnia::UsbDevice::~UsbDevice()
{
#if defined(_WIN32)
	if (_handle != nullptr)
		WinUsb_Free(_handle);
	if (_file != INVALID_HANDLE_VALUE)
		CloseHandle(_file);
#else
	if (_handle != -1)
		::close(_handle);
#endif
}

std::vector<UsbDeviceInfo> DriverUsbEvnia::UsbDevice::enumerateDevices()
{
	std::vector<UsbDeviceInfo> devices;

#if defined(_WIN32)
	const HDEVINFO set = SetupDiGetClassDevsW(&EVNIA_INTERFACE_GUID, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
	if (set == INVALID_HANDLE_VALUE)
		return devices;

	SP_DEVICE_INTERFACE_DATA iface{};
	iface.cbSize = sizeof(iface);

	for (DWORD index = 0; SetupDiEnumDeviceInterfaces(set, nullptr, &EVNIA_INTERFACE_GUID, index, &iface); ++index)
	{
		DWORD size = 0;
		SetupDiGetDeviceInterfaceDetailW(set, &iface, nullptr, 0, &size, nullptr);
		if (size == 0)
			continue;

		std::vector<uint8_t> buffer(size);
		auto* detail = reinterpret_cast<PSP_DEVICE_INTERFACE_DETAIL_DATA_W>(buffer.data());
		detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
		if (!SetupDiGetDeviceInterfaceDetailW(set, &iface, detail, size, nullptr, nullptr))
			continue;

		const QString path = QString::fromWCharArray(detail->DevicePath);
		for (const uint16_t productId : EVNIA_PRODUCT_IDS)
		{
			const QString id = QString("vid_%1&pid_%2").arg(EVNIA_VENDOR_ID, 4, 16, QLatin1Char('0')).arg(productId, 4, 16, QLatin1Char('0'));
			if (path.contains(id, Qt::CaseInsensitive))
				devices.push_back({ path, EVNIA_VENDOR_ID, productId });
		}
	}
	SetupDiDestroyDeviceInfoList(set);
#else
	QDirIterator it("/sys/bus/usb/devices", QDir::Dirs | QDir::NoDotAndDotDot | QDir::System);
	while (it.hasNext())
	{
		const QString path = it.next();
		const uint vendorId = readText(path + "/idVendor").toUInt(nullptr, 16);
		const uint productId = readText(path + "/idProduct").toUInt(nullptr, 16);

		if (vendorId == EVNIA_VENDOR_ID && std::find(std::begin(EVNIA_PRODUCT_IDS), std::end(EVNIA_PRODUCT_IDS), productId) != std::end(EVNIA_PRODUCT_IDS))
			devices.push_back({ path, static_cast<uint16_t>(vendorId), static_cast<uint16_t>(productId) });
	}
#endif

	std::sort(devices.begin(), devices.end(), [](const UsbDeviceInfo& left, const UsbDeviceInfo& right) { return left.path < right.path; });
	return devices;
}

QString DriverUsbEvnia::UsbDevice::open(const UsbDeviceInfo& device)
{
#if defined(_WIN32)
	_file = CreateFileW(reinterpret_cast<const wchar_t*>(device.path.utf16()),
		GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
	if (_file == INVALID_HANDLE_VALUE)
		return errorText(static_cast<int>(GetLastError()));

	if (!WinUsb_Initialize(_file, &_handle))
	{
		const int error = static_cast<int>(GetLastError());
		_handle = nullptr;
		return errorText(error);
	}

	ULONG timeout = TIMEOUT_MS;
	WinUsb_SetPipePolicy(_handle, 0, PIPE_TRANSFER_TIMEOUT, sizeof(timeout), &timeout);
#else
	const QString node = QString("/dev/bus/usb/%1/%2")
		.arg(readText(device.path + "/busnum").toInt(), 3, 10, QLatin1Char('0'))
		.arg(readText(device.path + "/devnum").toInt(), 3, 10, QLatin1Char('0'));

	_handle = ::open(node.toUtf8().constData(), O_RDWR | O_CLOEXEC);
	if (_handle == -1)
	{
		const int error = errno;
		return QString("%1: %2").arg(node, errorText(error));
	}
#endif

	return QString();
}

QString DriverUsbEvnia::UsbDevice::write(uint16_t address, const uint8_t* data, size_t size)
{
#if defined(_WIN32)
	WINUSB_SETUP_PACKET setup{};
	setup.RequestType = REQUEST_TYPE_WRITE;
	setup.Request = REQUEST_WRITE;
	setup.Value = 0; // upper half of the address
	setup.Index = address;
	setup.Length = static_cast<USHORT>(size);

	ULONG written = 0;
	const bool ok = WinUsb_ControlTransfer(_handle, setup, const_cast<PUCHAR>(data), static_cast<ULONG>(size), &written, nullptr) != FALSE;
	const int error = ok ? 0 : static_cast<int>(GetLastError());
#else
	usbdevfs_ctrltransfer transfer{};
	transfer.bRequestType = REQUEST_TYPE_WRITE;
	transfer.bRequest = REQUEST_WRITE;
	transfer.wValue = 0; // upper half of the address
	transfer.wIndex = address;
	transfer.wLength = static_cast<uint16_t>(size);
	transfer.timeout = TIMEOUT_MS;
	transfer.data = const_cast<uint8_t*>(data);

	int written = -1;
	do
	{
		written = ::ioctl(_handle, USBDEVFS_CONTROL, &transfer);
	} while (written < 0 && errno == EINTR);

	const bool ok = written >= 0;
	const int error = ok ? 0 : errno;
#endif

	if (!ok)
		return errorText(error);

	return (static_cast<size_t>(written) == size) ? QString() : QString("only %1 of %2 bytes were written").arg(written).arg(size);
}

DriverUsbEvnia::DriverUsbEvnia(const QJsonObject& deviceConfig)
	: LedDevice(deviceConfig)
{
}

DriverUsbEvnia::~DriverUsbEvnia() = default;

bool DriverUsbEvnia::init(QJsonObject deviceConfig)
{
	if (!LedDevice::init(deviceConfig))
		return false;

	_output = deviceConfig["output"].toString("auto").trimmed();

	Debug(_log, "DeviceType: {:s}, LedCount: {:d}, USB output: {:s}", this->getActiveDeviceType(), this->getLedCount(), _output);

	return true;
}

int DriverUsbEvnia::open()
{
	_isDeviceReady = false;

	if (_ledCount > MAX_LEDS)
	{
		setInError(QString("Configured for %1 LEDs, but Evnia monitors have at most %2").arg(_ledCount).arg(MAX_LEDS));
		return -1;
	}

	if (_usb == nullptr)
	{
		const std::vector<UsbDeviceInfo> devices = UsbDevice::enumerateDevices();
		if (devices.empty())
		{
			setInError("No supported Evnia monitor found. Is its USB upstream cable connected to this computer?");
			setupRetry(RETRY_MS);
			return -1;
		}

		const auto chosen = std::find_if(devices.begin(), devices.end(), [this](const UsbDeviceInfo& d) { return d.path == _output; });
		const UsbDeviceInfo& device = (chosen == devices.end()) ? devices.front() : *chosen;

		_usb = std::make_unique<UsbDevice>();
		const QString error = _usb->open(device);
		if (!error.isEmpty())
		{
			setInError(QString("Failed to open the Evnia monitor %1: %2").arg(device.path, error));
			setupRetry(RETRY_MS);
			return -1;
		}

		Info(_log, "Opened Evnia monitor {:s} VID=0x{:04x} PID=0x{:04x}", device.path, device.vendorId, device.productId);
		Info(_log, "The Ambiglow menu of the monitor must be set to 'Static Mode', otherwise its own effects overwrite the colors");
	}

	_isDeviceReady = true;
	return 0;
}

int DriverUsbEvnia::close()
{
	_isDeviceReady = false;
	_usb.reset();
	return 0;
}

void DriverUsbEvnia::setInError(const QString& errorMsg)
{
	close();
	LedDevice::setInError(errorMsg);
}

int DriverUsbEvnia::writeFiniteColors(const std::vector<ColorRgb>& ledValues)
{
	if (_usb == nullptr)
		return -1;

	if (ledValues.size() > MAX_LEDS)
	{
		setInError(QString("Received %1 LED colors, but Evnia monitors have at most %2").arg(ledValues.size()).arg(MAX_LEDS));
		return -1;
	}

	const QString error = _usb->write(COLOR_BUFFER_ADDRESS, reinterpret_cast<const uint8_t*>(ledValues.data()), ledValues.size() * sizeof(ColorRgb));
	if (!error.isEmpty())
	{
		const bool reconnect = _isEnabled; // not when the final black frame fails: the device is being switched off
		setInError(QString("Could not write to the Evnia monitor: %1").arg(error));
		if (reconnect)
			setupRetry(RETRY_MS);
		return -1;
	}

	return 0;
}

QJsonObject DriverUsbEvnia::discover(const QJsonObject& /*params*/)
{
	QJsonArray deviceList{ QJsonObject{ { "value", "auto" }, { "name", "Auto" } } };

	for (const UsbDeviceInfo& d : UsbDevice::enumerateDevices())
	{
		const QString vid = QString("0x%1").arg(d.vendorId, 4, 16, QLatin1Char('0'));
		const QString pid = QString("0x%1").arg(d.productId, 4, 16, QLatin1Char('0'));

		deviceList.push_back(QJsonObject{
			{ "value", d.path },
			{ "name", QString("Philips Evnia (%1:%2)").arg(vid, pid) },
			{ "vid", vid },
			{ "pid", pid },
			{ "path", d.path } });
	}

	QJsonObject discovered{ { "ledDeviceType", _activeDeviceType }, { "devices", deviceList } };
	Debug(_log, "Evnia monitors discovered: [{:s}]", QString(QJsonDocument(discovered).toJson(QJsonDocument::Compact)).toUtf8().constData());
	return discovered;
}

LedDevice* DriverUsbEvnia::construct(const QJsonObject& deviceConfig)
{
	return new DriverUsbEvnia(deviceConfig);
}

bool DriverUsbEvnia::isRegistered = hyperhdr::leds::REGISTER_LED_DEVICE("evnia", "leds_group_3_serial", DriverUsbEvnia::construct);
