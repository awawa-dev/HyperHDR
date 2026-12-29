/* ConfigUpgrade.cpp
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

#ifndef PCH_ENABLED
	#include <QJsonArray>
	#include <QJsonDocument>
	#include <QJsonObject>
#endif

#include <base/ConfigUpgrade.h>
#include <base/InstanceConfig.h>
#include <db/InstanceTable.h>
#include <db/SettingsTable.h>
#include <utils/Logger.h>

// the settings of a single instance
static bool upgradeInstance(quint8 index, int version)
{
	const LoggerName log(QString("CONFIG_UPGRADE%1").arg(index));
	SettingsTable table(index);

	QJsonObject dbConfig;
	dbConfig["color"] = table.getSettingsRecord("color").object();
	dbConfig["device"] = table.getSettingsRecord("device").object();

	// HyperHDR v20 update
	if (version < 2)
	{
		auto colorObject = dbConfig["color"].toObject();
		if (colorObject.contains("channelAdjustment"))
		{
			QJsonArray adjUpdate = colorObject["channelAdjustment"].toArray(), newArray;
			for (auto iter = adjUpdate.begin(); iter != adjUpdate.end(); ++iter)
			{
				QJsonObject newObject = (iter)->toObject();
				int threshold = newObject["backlightThreshold"].toInt(0);
				if (threshold > 1)
				{
					newObject["backlightThreshold"] = threshold - 1;
				}
				newArray.append(newObject);
			}
			colorObject["channelAdjustment"] = newArray;
			dbConfig["color"] = colorObject;
			///////////////////////////////////////////////////////////
			version = 2;
			Info(log, "DB has been upgraded to version: {:d}", version);
		}
	}

	if (version < 3)
	{
		if (table.recordExist("boblightServer"))
		{
			table.deleteSettingsRecordString("boblightServer");
		}
		version = 3;
	}

	if (version < 4)
	{
		auto deviceObject = dbConfig["device"].toObject();
		if (deviceObject["type"] == "awa_spi")
		{
			deviceObject["type"] = "hyperspi";
			dbConfig["device"] = deviceObject;
		}
		version = 4;
	}

	if (version < 5)
	{
		auto colorObject = dbConfig["color"].toObject();
		if (colorObject.contains("channelAdjustment"))
		{
			QJsonArray adjUpdate = colorObject["channelAdjustment"].toArray(), newArray;
			for (auto iter = adjUpdate.begin(); iter != adjUpdate.end(); ++iter)
			{
				QJsonObject newObject = (iter)->toObject();
				double threshold = newObject["backlightThreshold"].toDouble(0);
				if (threshold > 0)
				{
					newObject["backlightThreshold"] = 0.0039;
				}
				else
				{
					newObject["backlightThreshold"] = 0.0;
				}
				newArray.append(newObject);
			}
			colorObject["channelAdjustment"] = newArray;
			dbConfig["color"] = colorObject;
			///////////////////////////////////////////////////////////
			version = 5;
		}
	}

	// the upgrades above used to be applied only to the first instance, repair the other ones
	if (version < 7)
	{
		auto deviceObject = dbConfig["device"].toObject();
		if (deviceObject["type"] == "awa_spi")
		{
			deviceObject["type"] = "hyperspi";
			dbConfig["device"] = deviceObject;
		}

		auto colorObject = dbConfig["color"].toObject();
		if (colorObject.contains("channelAdjustment"))
		{
			QJsonArray adjUpdate = colorObject["channelAdjustment"].toArray(), newArray;
			for (auto iter = adjUpdate.begin(); iter != adjUpdate.end(); ++iter)
			{
				QJsonObject newObject = (iter)->toObject();
				if (newObject["backlightThreshold"].toDouble(0) >= 1.0)
				{
					newObject["backlightThreshold"] = 0.0039;
				}
				newArray.append(newObject);
			}
			colorObject["channelAdjustment"] = newArray;
			dbConfig["color"] = colorObject;
		}
		version = 7;
	}

	Info(log, "The instance has been upgraded to version: {:d}", version);

	return table.createSettingsRecord("color", QJsonDocument(dbConfig["color"].toObject()).toJson(QJsonDocument::Compact)) &&
		table.createSettingsRecord("device", QJsonDocument(dbConfig["device"].toObject()).toJson(QJsonDocument::Compact));
}

// the settings shared by all instances
static void upgradeGlobal(QJsonObject& generalObject, int version)
{
	const LoggerName log("CONFIG_UPGRADE");

	if (version < 6)
	{
		if (!generalObject["disableOnLocked"].toBool())
		{
			Info(log, "Enabling disableOnLocked for better compatibility with software grabbers");
			generalObject["disableOnLocked"] = true;
		}
		version = 6;
		Info(log, "DB has been upgraded to version: {:d}", version);
	}
}

void ConfigUpgrade::run()
{
	const LoggerName log("CONFIG_UPGRADE");
	SettingsTable table(0);

	// a new database gets the current version from the schema
	if (!table.recordExist("general"))
		return;

	auto generalObject = table.getSettingsRecord("general").object();
	int version = generalObject["version"].toInt(1);

	if (version >= CURRENT_VERSION)
		return;

	InstanceConfig::createBackupOnce(table, log);

	for (const auto& instance : InstanceTable().getAllInstances())
	{
		if (!upgradeInstance(instance["instance"].toInt(), version))
		{
			Error(log, "Could not upgrade the instance {:d}, the next attempt will be made at the next start", instance["instance"].toInt());
			return;
		}
	}

	upgradeGlobal(generalObject, version);

	// the version goes last: an interrupted upgrade is repeated at the next start
	generalObject["version"] = CURRENT_VERSION;
	if (table.createSettingsRecord("general", QJsonDocument(generalObject).toJson(QJsonDocument::Compact)))
		Info(log, "DB has been upgraded to version: {:d}", CURRENT_VERSION);
}
