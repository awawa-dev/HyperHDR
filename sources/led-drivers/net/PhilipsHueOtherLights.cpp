/* PhilipsHueOtherLights.cpp
*
*  MIT License
*
*  Copyright (c) 2020-2026 awawa-dev
*
*  Project homesite: https://github.com/awawa-dev/HyperHDR
*
*  Permission is hereby granted, free of charge, to any person obtaining a copy
*  of this software and associated documentation files (the "Software"), to deal
*  in the Software without restriction, including without limitation the rights
*  to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
*  copies of the Software, and to permit persons to whom the Software is
*  furnished to do so, subject to the following conditions:
*
*  The above copyright notice and this permission notice shall be included in all
*  copies or substantial portions of the Software.

*  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
*  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
*  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
*  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
*  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
*  OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
*  SOFTWARE.
 */

#include <led-drivers/net/PhilipsHueOtherLights.h>
#include <led-drivers/net/ProviderRestApi.h>

#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <set>

namespace
{
	// The bridge handles roughly 10 light commands per second; stay below that.
	constexpr std::chrono::milliseconds SEND_INTERVAL{ 125 };
	constexpr std::chrono::milliseconds MIN_FADE{ 200 };
	constexpr std::chrono::milliseconds MAX_FADE{ 2000 };
	// how often to ask the bridge which lights are reachable (uses one request slot)
	constexpr std::chrono::seconds REACHABLE_CHECK{ 30 };

	// quantization, so tiny changes don't use up the command budget
	constexpr int XY_STEPS = 200;	// 0.005
	constexpr int BRI_STEP = 4;
}

PhilipsHueOtherLights::PhilipsHueOtherLights(const LoggerName& log, const QString& host, int port, const QString& username,
	float brightnessFactor, bool fullBrightness) :
	_log(log),
	_host(host),
	_port(port),
	_username(username),
	_brightnessFactor(brightnessFactor),
	_fullBrightness(fullBrightness),
	_manager(nullptr),
	_inFlight(false),
	_lastSend(std::chrono::steady_clock::now()),
	_lastReachableCheck(_lastSend)
{
}

QNetworkAccessManager* PhilipsHueOtherLights::manager()
{
	if (_manager == nullptr)
	{
		_manager = new QNetworkAccessManager();
		QObject::connect(_manager, &QNetworkAccessManager::sslErrors, _manager, [](QNetworkReply* reply, const QList<QSslError>& errors) {
			reply->ignoreSslErrors(errors);
		});
	}
	return _manager;
}

QUrl PhilipsHueOtherLights::lightsUrl(const QString& path) const
{
	QUrl url;
	url.setScheme(_port == 80 ? "http" : "https");
	url.setHost(_host);
	if (_port != 80 && _port != 443)
		url.setPort(_port);
	url.setPath(QString("/api/%1/lights%2").arg(_username, path));
	return url;
}

PhilipsHueOtherLights::~PhilipsHueOtherLights()
{
	reset();
}

void PhilipsHueOtherLights::reset()
{
	if (_manager != nullptr)
	{
		// detach pending requests first: their handlers refer to this object
		for (QNetworkReply* reply : _manager->findChildren<QNetworkReply*>())
		{
			reply->disconnect();
			reply->abort();
		}
		_manager->deleteLater();
		_manager = nullptr;
	}
	_inFlight = false;

	// the bridge state is unknown after a reconnection: send everything again
	for (auto& light : _lights)
		light.sentOn = false;
}

int PhilipsHueOtherLights::discover(int entertainmentGroupV1, const QStringList& onlyIds)
{
	_lights.clear();

	ProviderRestApi api(_host, _port);
	api.setBasePath(QString("/api/%1/").arg(_username));
	api.setPath("");
	const httpResponse response = api.get();
	const QJsonObject root = response.getBody().object();
	const QJsonObject lights = root["lights"].toObject();

	if (response.error() || lights.isEmpty())
	{
		Error(_log, "Other lights: could not read the lights of the bridge {:s}", (response.getErrorReason()));
		return 0;
	}

	std::set<QString> entertainment;
	if (entertainmentGroupV1 > 0)
	{
		const QJsonObject group = root["groups"].toObject()[QString::number(entertainmentGroupV1)].toObject();
		for (const auto& id : group["lights"].toArray())
			entertainment.insert(id.toString());
	}

	for (auto it = lights.begin(); it != lights.end(); ++it)
	{
		const QString id = it.key();
		const QJsonObject light = it.value().toObject();
		const QJsonObject state = light["state"].toObject();
		const QString name = light["name"].toString();

		if (!onlyIds.isEmpty() && !onlyIds.contains(id))
			continue;

		if (entertainment.count(id) > 0)
			continue;

		// plugs and other on/off-only devices are left alone: switching them to the music is not what anyone wants
		if (!state.contains("bri"))
		{
			Info(_log, "Other lights: skipping [{:s}] \"{:s}\", it can't be dimmed", (id), (name));
			continue;
		}

		Light entry;
		entry.id = id;
		entry.name = name;
		entry.hasColor = state.contains("xy");
		entry.reachable = state["reachable"].toBool(true);
		entry.changedAt = std::chrono::steady_clock::now();
		_lights.push_back(entry);

		Info(_log, "Other lights: driving [{:s}] \"{:s}\"{:s}{:s}", (id), (name),
			(entry.hasColor ? "" : " (brightness only)"),
			(entry.reachable ? "" : " - unreachable, skipped until it comes back"));
	}

	for (const auto& id : onlyIds)
		if (!lights.contains(id))
			Warning(_log, "Other lights: light [{:s}] doesn't exist on this bridge", (id));

	const int reachable = (int)std::count_if(_lights.begin(), _lights.end(), [](const Light& l) { return l.reachable; });
	Info(_log, "Other lights: {:d} light(s) outside the entertainment area will follow the colors ({:d} reachable now), about {:d} update(s) per second in total{:s}",
		(int)_lights.size(), reachable, (int)(1000 / SEND_INTERVAL.count()), (_fullBrightness ? ", always at full brightness" : ""));

	return static_cast<int>(_lights.size());
}

void PhilipsHueOtherLights::update(const std::vector<ColorXYB>& colors)
{
	if (_lights.empty() || colors.empty())
		return;

	const auto now = std::chrono::steady_clock::now();

	for (size_t i = 0; i < _lights.size(); i++)
	{
		Light& light = _lights[i];
		const ColorXYB& c = colors[i % colors.size()];

		const int bri = _fullBrightness ? 254 : std::clamp((int)std::lround(_brightnessFactor * c.z * 254.0f), 1, 254);
		int x = light.x, y = light.y;
		if (c.z > 0.001f)	// at black the color point is meaningless: keep the last one
		{
			x = (int)std::lround(c.x * XY_STEPS);
			y = (int)std::lround(c.y * XY_STEPS);
		}
		const int briQ = std::min(254, (bri / BRI_STEP) * BRI_STEP + 1);

		if (x != light.x || y != light.y || briQ != light.bri)
		{
			// keep the age of an unsent change, so a light that changes all the time can't starve the others
			if (!light.pending())
				light.changedAt = now;
			light.x = x;
			light.y = y;
			light.bri = briQ;
		}
	}

	if (_inFlight || now - _lastSend < SEND_INTERVAL)
		return;

	if (now - _lastReachableCheck >= REACHABLE_CHECK)
	{
		_lastReachableCheck = now;
		_lastSend = now;
		checkReachable();
		return;
	}

	Light* next = nullptr;
	int waiting = 0;
	for (auto& light : _lights)
		if (light.reachable && light.pending())
		{
			waiting++;
			if (next == nullptr || light.changedAt < next->changedAt)
				next = &light;
		}

	if (next != nullptr)
	{
		_lastSend = now;
		send(*next, waiting);
	}
}

void PhilipsHueOtherLights::checkReachable()
{
	QNetworkRequest request(lightsUrl(""));
	request.setTransferTimeout(3000);
	_inFlight = true;

	QNetworkReply* reply = manager()->get(request);
	QObject::connect(reply, &QNetworkReply::finished, _manager, [this, reply]() {
		_inFlight = false;

		const QJsonObject lights = QJsonDocument::fromJson(reply->readAll()).object();
		if (reply->error() == QNetworkReply::NoError && !lights.isEmpty())
		{
			for (auto& light : _lights)
			{
				if (!lights.contains(light.id))
					continue;

				const bool reachable = lights[light.id].toObject()["state"].toObject()["reachable"].toBool(true);
				if (reachable != light.reachable)
				{
					light.reachable = reachable;
					if (reachable)
					{
						light.sentOn = false;	// its state is unknown: send the current color
						light.changedAt = std::chrono::steady_clock::now();
					}
					Info(_log, "Other lights: [{:s}] \"{:s}\" is {:s}", (light.id), (light.name),
						(reachable ? "reachable again" : "unreachable, skipped until it comes back"));
				}
			}
		}

		reply->deleteLater();
	});
}

void PhilipsHueOtherLights::send(Light& light, int waiting)
{
	// fade over about the time until this light's next turn, so the changes look continuous
	const auto fade = std::clamp(SEND_INTERVAL * waiting, MIN_FADE, MAX_FADE);

	QString body = QString("{\"on\":true,\"bri\":%1,\"transitiontime\":%2").arg(light.bri).arg(fade.count() / 100);
	if (light.hasColor && light.x >= 0)
		body += QString(",\"xy\":[%1,%2]").arg(light.x / (double)XY_STEPS, 0, 'f', 4).arg(light.y / (double)XY_STEPS, 0, 'f', 4);
	body += "}";

	QNetworkRequest request(lightsUrl(QString("/%1/state").arg(light.id)));
	request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
	request.setTransferTimeout(2000);

	// marked as sent right away, even if it fails, so an unreachable light can't use up the whole budget
	light.sentX = light.x;
	light.sentY = light.y;
	light.sentBri = light.bri;
	light.sentOn = true;
	light.changedAt = std::chrono::steady_clock::now();
	_inFlight = true;

	QNetworkReply* reply = manager()->put(request, body.toUtf8());
	const QString id = light.id;
	QObject::connect(reply, &QNetworkReply::finished, _manager, [this, reply, id]() {
		_inFlight = false;

		QString problem;
		if (reply->error() != QNetworkReply::NoError)
			problem = reply->errorString();
		else
		{
			const QJsonArray result = QJsonDocument::fromJson(reply->readAll()).array();
			for (const auto& item : result)
				if (item.toObject().contains("error"))
					problem = item.toObject()["error"].toObject()["description"].toString();
		}

		for (auto& l : _lights)
			if (l.id == id)
			{
				if (!problem.isEmpty() && !l.errorLogged)
				{
					l.errorLogged = true;
					Warning(_log, "Other lights: could not update [{:s}] \"{:s}\": {:s}", (l.id), (l.name), (problem));
				}
				else if (problem.isEmpty())
					l.errorLogged = false;
				break;
			}

		reply->deleteLater();
	});
}
