#include <QTcpSocket>
#include <QSslCertificate>
#include <QSslKey>
#include <QSslSocket>
#include <QTcpServer>
#include <QtEndian>
#include <QCryptographicHash>
#include <QJsonObject>

#include <base/HyperHdrInstance.h>
#include <api/HyperAPI.h>
#include <utils/FrameDecoder.h>
#include <utils-image/utils-image.h>

#include <webserver/WebSocketClient.h>
#include <webserver/QtHttpRequest.h>
#include <webserver/QtHttpHeader.h>
#include <webserver/WebSocketUtils.h>


WebSocketClient::WebSocketClient(	
	QtHttpRequest* request, QTcpSocket* sock, bool localConnection, QObject* parent)
	: QObject(parent)
	, _socket(sock)
	, _log("WEBSOCKET")
{
	// connect socket; disconnect handled from QtHttpServer
	connect(_socket, &QTcpSocket::readyRead, this, &WebSocketClient::handleWebSocketFrame);

	// QtHttpRequest contains all headers for handshake
	QByteArray secWebSocketKey = request->getHeader(QtHttpHeader::SecWebSocketKey);
	const QString client = request->getClientInfo().clientAddress.toString();

	// Json processor
	_hyperAPI = new HyperAPI(client, _log, localConnection, this);
	connect(_hyperAPI, &HyperAPI::SignalCallbackJsonMessage, this, &WebSocketClient::sendMessage);
	connect(_hyperAPI, &HyperAPI::SignalCallbackBinaryImageMessage, this, &WebSocketClient::signalCallbackBinaryImageMessageHandler);
	connect(_hyperAPI, &HyperAPI::SignalPerformClientDisconnection, this, [this]() { this->sendClose(CLOSECODE::NORMAL); });

	Debug(_log, "New connection from {:s}", (client));

	// do handshake
	secWebSocketKey += "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
	QByteArray hash = QCryptographicHash::hash(secWebSocketKey, QCryptographicHash::Sha1).toBase64();

	QString data = QString("HTTP/1.1 101 Switching Protocols\r\n")
		+ QString("Upgrade: websocket\r\n")
		+ QString("Connection: Upgrade\r\n")
		+ QString("Sec-WebSocket-Accept: ") + QString(hash.data()) + "\r\n\r\n";

	QByteArray payload = data.toUtf8();
	_socket->write(payload);
	_socket->flush();

	// Init JsonAPI
	_hyperAPI->initialize();
}

void WebSocketClient::handleWebSocketFrame()
{
	while (_socket->bytesAvailable())
	{
		// we are on no continious reading from socket from call before
		if (!_notEnoughData && !getWsFrameHeader(&_wsh))
		{
			return;
		}

		if (_wsh.payloadLength > 30000000 || _wsReceiveBuffer.size() + _wsh.payloadLength > 30000000)
		{
			sendClose(CLOSECODE::BIG_MSG, "the message is too large (> 30000000)");
			return;
		}

		if (_socket->bytesAvailable() < (qint64)_wsh.payloadLength)
		{
			_notEnoughData = true;
			return;
		}
		_notEnoughData = false;

		QByteArray buf = _socket->read(_wsh.payloadLength);

		if (OPCODE::invalid((OPCODE::value)_wsh.opCode))
		{
			sendClose(CLOSECODE::INV_TYPE, "invalid opcode");
			return;
		}

		// check the type of data frame
		bool isContinuation = false;

		switch (_wsh.opCode)
		{
			case OPCODE::CONTINUATION:
				isContinuation = true;
				// no break here, just jump over to opcode text

			case OPCODE::BINARY:
			case OPCODE::TEXT:
				{
					// check for protocol violations
					if (_onContinuation && !isContinuation)
					{
						sendClose(CLOSECODE::VIOLATION, "protocol violation, somebody sends frames in between continued frames");
						return;
					}

					if (!_wsh.masked && _wsh.opCode == OPCODE::TEXT)
					{
						sendClose(CLOSECODE::VIOLATION, "protocol violation, unmasked text frames not allowed");
						return;
					}

					// unmask data
					for (int i = 0; i < buf.size(); i++)
					{
						buf[i] = buf[i] ^ _wsh.key[i % 4];
					}

					_onContinuation = !_wsh.fin || isContinuation;

					// only the first frame of a message contains its type
					if (!isContinuation)
						_messageOpCode = _wsh.opCode;

					// frame contains text, extract it, append data if this is a continuation
					if (_wsh.fin && !isContinuation) // one frame
					{
						_wsReceiveBuffer.clear();
					}
					_wsReceiveBuffer.append(buf);

					// this is the final frame, decode and handle data
					if (_wsh.fin)
					{
						_onContinuation = false;
						if (_messageOpCode == OPCODE::TEXT)
						{

							_hyperAPI->handleMessage(QString(_wsReceiveBuffer));
						}
						_wsReceiveBuffer.clear();

					}
				}
				break;

			case OPCODE::CLOSE:
				{
					sendClose(CLOSECODE::NORMAL);
				}
				break;

			case OPCODE::PING:
				{
					// ping received, send pong
					quint8 pong[] = { OPCODE::PONG, 0 };
					_socket->write((const char*)pong, 2);
					_socket->flush();
				}
				break;

			case OPCODE::PONG:
				{
					Error(_log, "Pong received, protocol violation!");
				}
				break;

			default:				
					Warning(_log, "Unexpected {:d}\n{:s}\n", _wsh.opCode, (QString(buf)));
		}
	}
}

void WebSocketClient::sendClose(int status, QString reason)
{
	Debug(_log, "send close: {:d} {:s}", status, (reason));
	ErrorIf(!reason.isEmpty(), _log, "{:s}", (reason));
	_receiveBuffer.clear();
	QByteArray sendBuffer;

	sendBuffer.append(136 + (status - 1000));
	int length = reason.size();
	if (length >= 126)
	{
		sendBuffer.append((length > 0xffff) ? 127 : 126);
		int num_bytes = (length > 0xffff) ? 8 : 2;

		for (int c = num_bytes - 1; c != -1; c--)
		{
			sendBuffer.append(quint8((static_cast<unsigned long long>(length) >> (8 * c)) % 256));
		}
	}
	else
	{
		sendBuffer.append(quint8(length));
	}

	sendBuffer.append(reason.toUtf8());

	_socket->write(sendBuffer);
	_socket->flush();
	_socket->close();
}

qint64 WebSocketClient::sendMessage(const QJsonObject& obj)
{
	QJsonDocument writer(obj);
	QByteArray data = writer.toJson(QJsonDocument::Compact) + "\n";

	if (!_socket || (_socket->state() != QAbstractSocket::ConnectedState))
		return 0;

	qint64 payloadWritten = 0;
	quint32 payloadSize = data.size();
	const char* payload = data.data();

	qint32 numFrames = payloadSize / FRAME_SIZE_IN_BYTES + ((quint64(payloadSize) % FRAME_SIZE_IN_BYTES) > 0 ? 1 : 0);

	for (int i = 0; i < numFrames; i++)
	{
		const bool isLastFrame = (i == (numFrames - 1));

		quint64 position = i * FRAME_SIZE_IN_BYTES;
		quint32 frameSize = (payloadSize - position >= FRAME_SIZE_IN_BYTES) ? FRAME_SIZE_IN_BYTES : (payloadSize - position);
		quint8 headerType = (i) ? OPCODE::CONTINUATION : OPCODE::TEXT;
		QByteArray buf = makeFrameHeader(headerType, frameSize, isLastFrame);
		sendMessage_Raw(buf);

		qint64 written = sendMessage_Raw(payload + position, frameSize);
		if (written > 0)
		{
			payloadWritten += written;
		}
		else
		{
			_socket->flush();
			Error(_log, "Error writing bytes to socket: {:s}", (_socket->errorString()));
			break;
		}
	}

	if (payloadSize != payloadWritten)
	{
		Error(_log, "Error writing bytes to socket {:d} bytes from {:d} written", payloadWritten, payloadSize);
		return -1;
	}

	return payloadWritten;
}

bool WebSocketClient::getWsFrameHeader(WebSocketHeader* header)
{
	// the header can arrive in parts: do not read anything until it is complete
	const QByteArray start = _socket->peek(2);
	if (start.size() < 2)
		return false;

	const uint8_t sizeCode = start.at(1) & BHB1_PAYLOAD;
	const qint64 headerSize = 2 + ((sizeCode == payload_size_code_16bit) ? 2 : (sizeCode == payload_size_code_64bit) ? 8 : 0) +
								((start.at(1) & BHB1_MASK) ? 4 : 0);
	if (_socket->bytesAvailable() < headerSize)
		return false;

	char fin_rsv_opcode, mask_length;
	_socket->getChar(&fin_rsv_opcode);
	_socket->getChar(&mask_length);

	header->fin = (fin_rsv_opcode & BHB0_FIN) == BHB0_FIN;
	header->opCode = fin_rsv_opcode & BHB0_OPCODE;
	header->masked = (mask_length & BHB1_MASK) == BHB1_MASK;
	header->payloadLength = mask_length & BHB1_PAYLOAD;

	// get size of payload
	switch (header->payloadLength)
	{
		case payload_size_code_16bit:
		{
			QByteArray buf = _socket->read(2);
			header->payloadLength = ((buf.at(0) << 8) & 0xFF00) | (buf.at(1) & 0xFF);
		}
		break;

		case payload_size_code_64bit:
		{
			QByteArray buf = _socket->read(8);
			header->payloadLength = 0;
			for (uint i = 0; i < 8; i++)
			{
				header->payloadLength |= ((quint64)(buf.at(i) & 0xFF)) << (8 * (7 - i));
			}
		}
		break;
	}

	// if the data is masked we need to get the key for unmasking
	if (header->masked)
	{
		_socket->read(header->key, 4);
	}

	return true;
}

qint64 WebSocketClient::signalCallbackBinaryImageMessageHandler(Image<ColorRgb> image)
{
	if (!_socket || (_socket->state() != QAbstractSocket::ConnectedState))
		return 0;

	std::vector<uint8_t> mb;
	utils_image::encodeJpeg(mb, image, (image.width() > 800));
	
	qint64 payloadWritten = 0;
	quint32 payloadSize = static_cast<quint32>(mb.size());
	char* payload = reinterpret_cast<char*>(mb.data());

	qint32 numFrames = payloadSize / FRAME_SIZE_IN_BYTES + ((quint64(payloadSize) % FRAME_SIZE_IN_BYTES) > 0 ? 1 : 0);

	for (int i = 0; i < numFrames; i++)
	{
		const bool isLastFrame = (i == (numFrames - 1));

		quint64 position = i * FRAME_SIZE_IN_BYTES;
		quint32 frameSize = (payloadSize - position >= FRAME_SIZE_IN_BYTES) ? FRAME_SIZE_IN_BYTES : (payloadSize - position);
		quint8 headerType = (i) ? OPCODE::CONTINUATION : OPCODE::BINARY;
		QByteArray buf = makeFrameHeader(headerType, frameSize, isLastFrame);
		sendMessage_Raw(buf);

		qint64 written = sendMessage_Raw(payload + position, frameSize);
		if (written > 0)
		{
			payloadWritten += written;
		}
		else
		{
			_socket->flush();
			Error(_log, "Error writing bytes to socket: {:s}", (_socket->errorString()));
			break;
		}
	}

	if (payloadSize != payloadWritten)
	{		
		Error(_log, "Error writing bytes to socket {:d} bytes from {:d} written", payloadWritten, payloadSize);
		return -1;
	}

	return payloadWritten;
}

qint64 WebSocketClient::sendMessage_Raw(const char* data, quint64 size)
{
	return _socket->write(data, size);
}

qint64 WebSocketClient::sendMessage_Raw(QByteArray& data)
{
	return _socket->write(data.data(), data.size());
}


QByteArray WebSocketClient::makeFrameHeader(quint8 opCode, quint64 payloadLength, bool lastFrame)
{
	QByteArray header;

	if (payloadLength <= 0x7FFFFFFFFFFFFFFFULL)
	{
		//FIN, RSV1-3, opcode (RSV-1, RSV-2 and RSV-3 are zero)
		quint8 byte = static_cast<quint8>((opCode & 0x0F) | (lastFrame ? 0x80 : 0x00));
		header.append(static_cast<char>(byte));

		byte = 0x00;
		if (payloadLength <= 125)
		{
			byte |= static_cast<quint8>(payloadLength);
			header.append(static_cast<char>(byte));
		}
		else if (payloadLength <= 0xFFFFU)
		{
			byte |= 126;
			header.append(static_cast<char>(byte));
			quint16 swapped = qToBigEndian<quint16>(static_cast<quint16>(payloadLength));
			header.append(static_cast<const char*>(static_cast<const void*>(&swapped)), 2);
		}
		else
		{
			byte |= 127;
			header.append(static_cast<char>(byte));
			quint64 swapped = qToBigEndian<quint64>(payloadLength);
			header.append(static_cast<const char*>(static_cast<const void*>(&swapped)), 8);
		}
	}
	else
	{
		Error(_log, "Payload too big!");
	}

	return header;
}
