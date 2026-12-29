#ifndef PCH_ENABLED
	#include <QJsonObject>
	#include <QHostAddress>
	#include <QJsonDocument>
#endif

#include <utils/NetOrigin.h>

namespace
{
	// the servers listen on QHostAddress::Any, so the address of an IPv4 client is mapped to IPv6: ::ffff:192.168.0.1
	QHostAddress unmapIPv4(const QHostAddress& address)
	{
		bool isIPv4 = false;
		const quint32 ipv4 = address.toIPv4Address(&isIPv4);
		return (isIPv4) ? QHostAddress(ipv4) : address;
	}
}

NetOrigin::NetOrigin(QObject* parent, const LoggerName& log)
	: QObject(parent)
	, _log(log)
	, _internetAccessAllowed(false)
	, _ipWhitelist()
{
}

bool NetOrigin::accessAllowed(const QHostAddress& address, const QHostAddress& local)
{
	QMutexLocker locker(&_mutex);

	if (_internetAccessAllowed)
		return true;

	if (_ipWhitelist.contains(unmapIPv4(address))) // v4 and v6
		return true;

	if (!isLocalAddress(address, local))
	{
		Warning(_log, "Client connection with IP address '{:s}' has been rejected! It's not whitelisted, access denied.", (unmapIPv4(address).toString()));
		return false;
	}
	return true;
}

bool NetOrigin::isLocalAddress(const QHostAddress& clientAddress, const QHostAddress& localAddress)
{
	const QHostAddress address = unmapIPv4(clientAddress);
	const QHostAddress local = unmapIPv4(localAddress);

	if (address.protocol() == QAbstractSocket::IPv4Protocol)
	{
		if (!address.isInSubnet(local, 24)) // 255.255.255.xxx; IPv4 0-32
		{
			return false;
		}
	}
	else if (address.protocol() == QAbstractSocket::IPv6Protocol)
	{
		if (!address.isInSubnet(local, 64)) // 2001:db8:abcd:0012:XXXX:XXXX:XXXX:XXXX; IPv6 0-128
		{
			return false;
		}
	}
	return true;
}

void NetOrigin::handleSettingsUpdate(settings::type type, const QJsonDocument& config)
{
	if (type == settings::type::NETWORK)
	{
		QMutexLocker locker(&_mutex);

		const QJsonObject& obj = config.object();
		// when the access is restricted, only the local network and the whitelist are allowed
		_internetAccessAllowed = obj["internetAccessAPI"].toBool(false) && !obj["restirctedInternetAccessAPI"].toBool(false);

		const QJsonArray& arr = obj["ipWhitelist"].toArray();
		_ipWhitelist.clear();

		for (auto&& e : arr)
		{
			const QString& entry = e.toString("");
			if (entry.isEmpty())
				continue;

			QHostAddress host(entry);
			if (host.isNull())
			{
				Warning(_log, "The whitelisted IP address '{:s}' isn't valid! Skipped", (entry));
				continue;
			}
			_ipWhitelist << unmapIPv4(host);
		}
	}
}
