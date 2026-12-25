#pragma once

#ifndef PCH_ENABLED
	#include <QJsonObject>
	#include <QNetworkAccessManager>
	#include <QString>
	#include <QStringList>
	#include <QUrl>

	#include <chrono>
	#include <vector>
#endif

#include <utils/Logger.h>
#include <linalg.h>

// Drives the lights of a Hue bridge that are NOT in the entertainment area (for example third
// party Zigbee bulbs, which can't join one) through the regular REST API, next to the stream.
//
// The bridge only accepts a handful of light commands per second, so at most one command is sent
// every SEND_INTERVAL, asynchronously, only for lights whose color changed, oldest change first.
// A light that missed intermediate colors jumps straight to the latest one and fades into it.
// Each light mirrors one of the stream's colors (light k gets color k modulo the color count).
class PhilipsHueOtherLights
{
public:
	using ColorXYB = linalg::vec<float, 3>;

	// fullBrightness: always send full brightness (colors only). Useful because at a few updates per
	// second per lamp the brightness pulses are hard to see anyway.
	PhilipsHueOtherLights(const LoggerName& log, const QString& host, int port, const QString& username,
		float brightnessFactor, bool fullBrightness);
	~PhilipsHueOtherLights();

	// Reads the bridge's lights (v1 API) and keeps the dimmable ones that are not in entertainment group
	// `entertainmentGroupV1` (0 = unknown). When `onlyIds` is not empty, only those lights are used.
	// Returns the number of lights that will be driven.
	int discover(int entertainmentGroupV1, const QStringList& onlyIds);

	// Called with every frame of the stream; cheap. Sends at most one command per call.
	void update(const std::vector<ColorXYB>& colors);

	// Drops the network connection; update() opens it again when needed.
	void reset();

private:
	struct Light
	{
		QString id;
		QString name;
		bool hasColor = false;
		bool reachable = true;	// unreachable lights are skipped, so they don't use up the command budget

		// desired / last sent state, quantized
		int x = -1, y = -1, bri = -1;
		int sentX = -2, sentY = -2, sentBri = -2;
		bool sentOn = false;
		std::chrono::steady_clock::time_point changedAt;
		bool errorLogged = false;

		bool pending() const { return x != sentX || y != sentY || bri != sentBri || !sentOn; }
	};

	void send(Light& light, int waiting);
	void checkReachable();
	QNetworkAccessManager* manager();
	QUrl lightsUrl(const QString& path) const;

	LoggerName _log;
	QString _host;
	int _port;
	QString _username;
	float _brightnessFactor;
	bool _fullBrightness;

	std::vector<Light> _lights;
	QNetworkAccessManager* _manager;
	bool _inFlight;
	std::chrono::steady_clock::time_point _lastSend;
	std::chrono::steady_clock::time_point _lastReachableCheck;
};
