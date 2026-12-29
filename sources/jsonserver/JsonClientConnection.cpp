// project includes
#include <jsonserver/JsonClientConnection.h>
#include <api/HyperAPI.h>

// qt inc
#include <QTcpSocket>
#include <QHostAddress>

JsonClientConnection::JsonClientConnection(QTcpSocket* socket, bool localConnection)
	: QObject()
	, _socket(socket)
	, _receiveBuffer()
	, _log("JSONCLIENTCONNECTION")
{
	_socket->setParent(this);
	connect(_socket, &QTcpSocket::disconnected, this, &JsonClientConnection::disconnected);
	connect(_socket, &QTcpSocket::readyRead, this, &JsonClientConnection::readRequest);
	// create a new instance of JsonAPI
	_hyperAPI = new HyperAPI(socket->peerAddress().toString(), _log, localConnection, this);
	// get the callback messages from JsonAPI and send it to the client
	connect(_hyperAPI, &HyperAPI::SignalCallbackJsonMessage, this, &JsonClientConnection::sendMessage);
	connect(_hyperAPI, &HyperAPI::SignalPerformClientDisconnection, this, [&]() { _socket->close(); });

	_hyperAPI->initialize();
}

void JsonClientConnection::readRequest()
{
	_receiveBuffer += _socket->readAll();
	// raw socket data, handling as usual
	int bytes = _receiveBuffer.indexOf('\n') + 1;
	while (bytes > 0)
	{
		// create message string
		QString message(QByteArray(_receiveBuffer.data(), bytes));

		// remove message data from buffer
		_receiveBuffer = _receiveBuffer.mid(bytes);

		// only browsers send this HTTP header: a web page must not be able to hide commands in its request
		if (message.startsWith("Origin:", Qt::CaseInsensitive))
		{
			Warning(_log, "Refused a request of the web page '{:s}'", (message.mid(7).trimmed()));
			_receiveBuffer.clear();
			_socket->close();
			return;
		}

		// handle message
		_hyperAPI->handleMessage(message);

		// try too look up '\n' again
		bytes = _receiveBuffer.indexOf('\n') + 1;
	}

	// the rest is an incomplete message
	if (_receiveBuffer.size() > 30000000)
	{
		Error(_log, "The message is too large (> 30000000)");
		_receiveBuffer.clear();
		_socket->close();
	}
}

qint64 JsonClientConnection::sendMessage(QJsonObject message)
{
	QJsonDocument writer(message);
	QByteArray data = writer.toJson(QJsonDocument::Compact) + "\n";

	if (!_socket || (_socket->state() != QAbstractSocket::ConnectedState))
		return 0;
	else
		return _socket->write(data.data(), data.size());
}

void JsonClientConnection::forceClose()
{
	_socket->close();
}

void JsonClientConnection::disconnected()
{
	emit SignalClientConnectionClosed(this);
}
