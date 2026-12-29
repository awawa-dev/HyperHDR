#ifndef PCH_ENABLED
	#include <QMutexLocker>
#endif

#include <base/InstanceConfig.h>
#include <json-utils/JsonUtils.h>
#include <db/SettingsTable.h>
#include <json-utils/jsonschema/QJsonUtils.h>
#include <json-utils/jsonschema/QJsonSchemaChecker.h>

QJsonObject	InstanceConfig::_schemaJson;
QMutex		InstanceConfig::_lockerSettingsManager;
std::atomic<bool> InstanceConfig::_backupMade(false);

InstanceConfig::InstanceConfig(bool master, quint8 instanceIndex, QObject* parent)
	: QObject(parent)
	, _log(QString("INSTANCE_CFG%1").arg((master) ? QString() : QString::number(instanceIndex)))
{
	QMutexLocker locker(&_lockerSettingsManager);

	Info(_log, "Loading instance configuration");

	_sTable = std::make_unique<SettingsTable>(instanceIndex);

	// get schema
	if (_schemaJson.isEmpty())
	{
		Q_INIT_RESOURCE(resource);
		try
		{
			_schemaJson = QJsonUtils::readSchema(":/hyperhdr-schema");
		}
		catch (const std::runtime_error& error)
		{
			throw std::runtime_error(error.what());
		}
	}

	// get default config
	QJsonObject defaultConfig;
	for (settings::type selector = settings::type::SNDEFFECT; selector != settings::type::INVALID; selector = settings::type(((int)selector) + 1))
	{
		if (selector != settings::type::LEDS)
			defaultConfig.insert(typeToString(selector), QJsonObject());
		else
			defaultConfig.insert(typeToString(selector), QJsonArray());
	}

	// transform json to string lists
	QStringList keyList = defaultConfig.keys();
	QStringList defValueList;
	for (const auto& key : keyList)
	{
		if (defaultConfig[key].isObject())
		{
			defValueList << QString(QJsonDocument(defaultConfig[key].toObject()).toJson(QJsonDocument::Compact));
		}
		else if (defaultConfig[key].isArray())
		{
			defValueList << QString(QJsonDocument(defaultConfig[key].toArray()).toJson(QJsonDocument::Compact));
		}
	}

	// fill database with default data if required
	bool hasData = false;
	for (const auto& key : keyList)
	{
		QString val = defValueList.takeFirst();
		// prevent overwrite
		if (!_sTable->recordExist(key))
			_sTable->createSettingsRecord(key, val);
		else
			hasData = true;
	}
	if (!hasData && !_backupMade)
		_backupMade = true;

	// need to validate all data in database constuct the entire data object
	// TODO refactor schemaChecker to accept QJsonArray in validate(); QJsonDocument container? To validate them per entry...
	QJsonObject dbConfig;
	for (const auto& key : keyList)
	{
		QJsonDocument doc = _sTable->getSettingsRecord(key);

		if (key == typeToString(settings::type::LEDS) && doc.isArray())
		{
			QJsonArray entries = doc.array();

			for (int i = 0; i < entries.count(); i++)
			{
				QJsonObject ledItem = entries[i].toObject();
				if (!ledItem.contains("group")) {
					ledItem["group"] = 0;
					entries[i] = ledItem;
				}
			}

			dbConfig[key] = entries;
		}
		else if (doc.isArray())
			dbConfig[key] = doc.array();
		else
			dbConfig[key] = doc.object();
	}

	// validate full dbconfig against schema, on error we need to rewrite entire table
	QJsonSchemaChecker schemaChecker;
	schemaChecker.setSchema(_schemaJson);
	QPair<bool, bool> valid = schemaChecker.validate(dbConfig);

	if (!valid.second)
	{
		for (auto& schemaError : schemaChecker.getMessages())
			Error(_log, "Schema Syntax Error: {:s}", (schemaError));
		throw std::runtime_error("The config schema has invalid syntax. This should never happen! Go fix it!");
	}
	if (!valid.first)
	{
		Info(_log, "The settings need to be corrected to match the schema...");
		createBackupOnce(*_sTable, _log);
		dbConfig = schemaChecker.getAutoCorrectedConfig(dbConfig);

		for (auto& schemaError : schemaChecker.getMessages())
			Warning(_log, "Config Fix: {:s}", (schemaError));

		saveSettings(dbConfig, true);
	}
	else
		_qconfig = dbConfig;

	Info(_log, "Settings database initialized");
}

void InstanceConfig::createBackupOnce(SettingsTable& settingsTable, const LoggerName& log)
{
	if (!_backupMade.exchange(true))
	{
		Info(log, "Creating DB backup first.");
		QString resultFile = settingsTable.createLocalBackup();
		if (!resultFile.isEmpty())
			Info(log, "The backup is saved as: {:s}", (resultFile));
		else
			Warning(log, "Could not create a backup");
	}
}

InstanceConfig::~InstanceConfig()
{
	Debug(_log, "InstanceConfig has been deleted");
}

QJsonDocument InstanceConfig::getSetting(settings::type type) const
{
	return _sTable->getSettingsRecord(settings::typeToString(type));
}

QJsonObject InstanceConfig::getSettings() const
{
	QJsonObject dbConfig;
	for (const auto& key : _qconfig.keys())
	{
		QJsonDocument doc = _sTable->getSettingsRecord(key);
		if (doc.isArray())
			dbConfig[key] = doc.array();
		else
			dbConfig[key] = doc.object();
	}
	return dbConfig;
}

bool InstanceConfig::isReadOnlyMode()
{
	return _sTable->isReadOnlyMode();
}

bool InstanceConfig::saveSettings(QJsonObject config, bool correct)
{
	QJsonSchemaChecker schemaChecker;
	schemaChecker.setSchema(_schemaJson);
	if (!schemaChecker.validate(config).first)
	{
		if (!correct)
		{
			Error(_log, "Failed to save configuration, errors during validation");
			return false;
		}
		Warning(_log, "Fixing json data!");
		config = schemaChecker.getAutoCorrectedConfig(config);

		for (const auto& schemaError : schemaChecker.getMessages())
			Warning(_log, "Config Fix: {:s}", (schemaError));
	}

	// store the new config
	_qconfig = config;

	// extract keys and data
	QStringList keyList = config.keys();
	QStringList newValueList;
	for (const auto& key : keyList)
	{
		if (config[key].isObject())
		{
			newValueList << QString(QJsonDocument(config[key].toObject()).toJson(QJsonDocument::Compact));
		}
		else if (config[key].isArray())
		{
			newValueList << QString(QJsonDocument(config[key].toArray()).toJson(QJsonDocument::Compact));
		}
	}

	int rc = true;
	// compare database data with new data to emit/save changes accordingly
	for (const auto& key : keyList)
	{
		QString data = newValueList.takeFirst();
		QString recordData = _sTable->getSettingsRecordString(key);
		if ((recordData != data) &&
			(settings::stringToType(key) != settings::type::VIDEODETECTION || recordData.length() < 8))
		{
			if (!_sTable->createSettingsRecord(key, data))
			{
				rc = false;
			}
			else
			{
				emit SignalInstanceSettingsChanged(settings::stringToType(key), QJsonDocument::fromJson(data.toUtf8()));
			}
		}
	}
	return rc;
}

void InstanceConfig::saveSetting(settings::type key, QString saveData)
{
	if (!_sTable->createSettingsRecord(settings::typeToString(key), saveData))
	{
		Error(_log, "Could not save the config: {:s} = {:s}", (settings::typeToString(key)), (saveData));
	}
	else
	{
		emit SignalInstanceSettingsChanged(key, QJsonDocument::fromJson(saveData.toUtf8()));
	}
}
