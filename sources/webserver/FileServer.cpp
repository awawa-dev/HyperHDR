/* FileServer.cpp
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

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QList>
#include <QPair>
#include <QResource>
#include <QSslCertificate>
#include <QSslKey>
#include <QSslSocket>
#include <QStringBuilder>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrlQuery>
#include <exception>


#include <utils/Logger.h>

#include <webserver/QtHttpRequest.h>
#include <webserver/QtHttpReply.h>
#include <webserver/QtHttpHeader.h>

#include <webserver/FileServer.h>
#include "HyperhdrConfig.h"

QString         FileServer::_baseUrl;
QString         FileServer::_ssdpXmlDesc;

FileServer::FileServer():
	_log("WEBSERVER")
{
#if defined(USE_EMBEDDED_WEB_RESOURCES)
	Q_INIT_RESOURCE(web_resources);
#else
	#ifdef WEB_RESOURCES_FOLDER
		_resourcePath = QDir(QCoreApplication::applicationDirPath()).filePath(QString(WEB_RESOURCES_FOLDER) + "/web_resources.rcc");
		if (!QFile::exists(_resourcePath)) {
			QString binResPath = QDir(qApp->applicationDirPath()).filePath("../lib/web_resources.rcc");
			if (QFile::exists(binResPath)) {
				Warning(_log, "Could not initialize web server resources using: {:s}. Fallback to classic path: {:s}", _resourcePath, binResPath);
				_resourcePath = binResPath;
			}
		}
	#else
		_resourcePath = QDir(qApp->applicationDirPath()).filePath("../lib/web_resources.rcc");
	#endif
	if (!QResource::registerResource(_resourcePath))
	{		
		Error(_log, "Could not initialize web server resources: {:s}", (_resourcePath));
		_resourcePath = "";
	}
	else
	{
		Info(_log, "Web server resources initialized: {:s}", (_resourcePath));
	}
#endif

	_mimeDb["js"] = "application/javascript";
	_mimeDb["html"] = "text/html";
	_mimeDb["json"] = "application/json";
	_mimeDb["css"] = "text/css";
	_mimeDb["png"] = "image/png";
	_mimeDb["woff"] = "font/woff";
	_mimeDb["svg"] = "image/svg+xml";
	_mimeDb["jpg"] = "image/jpeg";
	_mimeDb["jpeg"] = "image/jpeg";
	_mimeDb["woff2"] = "font/woff2";
	_mimeDb["ttf"] = "font/ttf";
}

FileServer::~FileServer()
{
	#if !defined(USE_EMBEDDED_WEB_RESOURCES)
	if (!_resourcePath.isEmpty())
	{
		Info(_log, "Web server resources released: {:s}", (_resourcePath));
		QResource::unregisterResource(_resourcePath);
	}
	#endif
}

void FileServer::setBaseUrl(const QString& url)
{
	_baseUrl = url;
}

void FileServer::setSsdpXmlDesc(const QString& desc)
{
	if (desc.isEmpty())
	{
		_ssdpXmlDesc.clear();
	}
	else
	{
		_ssdpXmlDesc = desc;
	}
}

void FileServer::printErrorToReply(QtHttpReply* reply, QtHttpReply::StatusCode code, QString errorMessage)
{
	reply->setStatusCode(code);
	reply->addHeader("Content-Type", QByteArrayLiteral("text/html"));	
	reply->appendRawData(QString(QString::number(code) + " - " + errorMessage).toLocal8Bit());	
}

QString FileServer::getMimeName(QString filename)
{
	return _mimeDb.value(QFileInfo(filename).suffix().toLower(), QStringLiteral("application/octet-stream"));
}

void FileServer::onRequestNeedsReply(QtHttpRequest* request, QtHttpReply* reply)
{
	QString command = request->getCommand();
	if (command == QStringLiteral("GET"))
	{
		QString path = request->getUrl().path();
		QStringList uri_parts = path.split('/', Qt::SkipEmptyParts);
		// special uri handling for server commands
		if (!uri_parts.empty())
		{
			if (uri_parts.at(0) == "hyperhdr_heart_beat")
			{
				reply->addHeader("Content-Type", "text/plain");
				reply->appendRawData("alive");
				return;
			}
			else if (uri_parts.at(0) == "description.xml" && !_ssdpXmlDesc.isEmpty())
			{
				reply->addHeader("Content-Type", "text/xml");
				reply->appendRawData(_ssdpXmlDesc.toLocal8Bit());
				return;
			}
		}

		QFileInfo info(_baseUrl % "/" % path);
		if (path == "/" || path.isEmpty())
		{
			path = "index.html";
		}
		else if (info.isDir() && path.endsWith("/"))
		{
			path += "index.html";
		}
		else if (info.isDir() && !path.endsWith("/"))
		{
			path += "/index.html";
		}

		// get static files, but only from the folder of the web page: the path can contain ".."
		QString root = QDir(_baseUrl).absolutePath();
		if (!root.endsWith("/"))
			root += "/";

		QFile file(QDir::cleanPath(root % path));
		if (file.fileName().startsWith(root) && file.exists())
		{
			QString mimeName = getMimeName(file.fileName());
			if (file.open(QFile::ReadOnly)) {
				QByteArray data = file.readAll();
				reply->addHeader("Content-Type", mimeName.toLocal8Bit());
				reply->addHeader(QtHttpHeader::AccessControlAllow, "*");
				reply->appendRawData(data);
				file.close();
			}
			else
			{
				printErrorToReply(reply, QtHttpReply::Forbidden, "Requested file: " % path.toHtmlEscaped());
			}
		}
		else
		{
			printErrorToReply(reply, QtHttpReply::NotFound, "Requested file: " % path.toHtmlEscaped());
		}
	}
	else
	{
		printErrorToReply(reply, QtHttpReply::MethodNotAllowed, "Unhandled HTTP/1.1 method " % command);
	}
}
