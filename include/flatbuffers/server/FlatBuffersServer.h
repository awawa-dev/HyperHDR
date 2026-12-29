#pragma once

#ifndef PCH_ENABLED
	#include <QVector>
#endif

#include <image/MemoryBuffer.h>
#include <utils/Logger.h>
#include <utils/settings.h>
#include <utils/TerminateInterface.h>
#include <image/Image.h>
#include <utils/Components.h>
#include <utils/LutLoader.h>

class BonjourServiceRegister;
class QTcpServer;
class QLocalServer;
class FlatBuffersServerConnection;
class NetOrigin;

namespace FlatBuffersParser
{
	struct FlatbuffersTransientImage;
};

#define HYPERHDR_DOMAIN_SERVER QStringLiteral("hyperhdr-domain")
#define BASEAPI_FLATBUFFER_USER_LUT_FILE QStringLiteral("BASEAPI_user_lut_file")

class FlatBuffersServer : public QObject, public TerminateInterface, protected LutLoader
{
	Q_OBJECT

	#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
		Q_MOC_INCLUDE(<flatbuffers/server/FlatBuffersServerConnection.h>)
	#endif

public:
	FlatBuffersServer(std::shared_ptr<NetOrigin> netOrigin, const QJsonDocument& config, const QString& configurationPath, QObject* parent = nullptr);
	~FlatBuffersServer() override;

	void onSignalTerminate() override;

signals:
	void SignalSetNewComponentStateToAllInstances(hyperhdr::Components component, bool enable);
	void SignalImportFromProto(int priority, int duration, const Image<ColorRgb>& image, QString clientDescription);

public slots:
	void handleRequestComponent(hyperhdr::Components component, int hyperHdrInd, bool listen);
	void signalSetLutHandler(MemoryBuffer<uint8_t>* lut);
	void handleSettingsUpdate(settings::type type, const QJsonDocument& config);
	void initServer();
	int getHdrToneMappingEnabled();
	void handlerImportFromProto(int priority, int duration, const Image<ColorRgb>& image, QString clientDescription);
	void handlerImageReceived(int priority, FlatBuffersParser::FlatbuffersTransientImage* flatImage, int timeout_ms, hyperhdr::Components origin, QString clientDescription);
	void signalRequestSourceHandler(hyperhdr::Components component, int instanceIndex, bool listen);

private slots:
	void handlerNewConnection();
	void handlerClientDisconnected(FlatBuffersServerConnection* client);

private:
	void startServer();
	void stopServer();
	QString GetSharedLut();
	void loadLutFile();
	void setupClient(FlatBuffersServerConnection* client);
	void requestLUT();

	QTcpServer*		_server;
	QLocalServer*	_domain;
	std::shared_ptr<NetOrigin> _netOrigin;
	LoggerName		_log;
	int				_timeout;
	quint16			_port;

	const QJsonDocument		_config;
	BonjourServiceRegister* _serviceRegister = nullptr;
	QVector<FlatBuffersServerConnection*> _openConnections;

	QString		_configurationPath;
	QString		_userLutFile;
	PixelFormat	_currentLutPixelFormat;
	int			_flatbufferToneMappingMode;
	bool		_quarterOfFrameMode;
	bool		_active;
};
