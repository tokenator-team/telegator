/*
This file is part of Telegator, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "telegator/telegator_config.h"

#include "main/main_session.h"
#include "settings.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSaveFile>

namespace Telegator {
namespace {

struct Config {
	PanelConfig panel;
	JournalConfig journal;
	UpdateConfig update;
};

[[nodiscard]] QJsonObject ReadObject(const QString &path) {
	auto file = QFile(path);
	if (!file.open(QIODevice::ReadOnly)) {
		return {};
	}
	auto error = QJsonParseError();
	const auto document = QJsonDocument::fromJson(file.readAll(), &error);
	if (error.error != QJsonParseError::NoError) {
		LOG(("Telegator: bad %1: %2").arg(path, error.errorString()));
		return {};
	}
	return document.object();
}

// Defaults put into the package by the installer build, next to the
// program: the panel settings shared by everyone who gets this package.
[[nodiscard]] QString PackagedPath() {
	const auto dir = QCoreApplication::applicationDirPath();
#ifdef Q_OS_MACOS
	return dir + u"/../Resources/telegator.json"_q;
#else // Q_OS_MACOS
	return dir + u"/telegator.package.json"_q;
#endif // Q_OS_MACOS
}

[[nodiscard]] Config ReadConfig() {
	const auto local = ReadObject(cWorkingDir() + u"telegator.json"_q);
	const auto packaged = ReadObject(PackagedPath());
	const auto section = [&](const QString &name) {
		return (packaged.contains(name) ? packaged : local).value(
			name).toObject();
	};
	auto result = Config();
	const auto panel = section(u"panel"_q);
	for (const auto &value : panel.value(u"accounts"_q).toArray()) {
		const auto id = value.toVariant().toULongLong();
		if (id) {
			result.panel.accounts.push_back(id);
		}
	}
	result.panel.url = panel.value(u"url"_q).toString().trimmed();
	const auto journal = local.value(u"journal"_q).toObject();
	result.journal.url = journal.value(u"url"_q).toString().trimmed();
	result.journal.key = journal.value(u"key"_q).toString().trimmed().toUtf8();
	result.update.url = section(u"update"_q).value(
		u"url"_q).toString().trimmed();
	if (result.update.url.isEmpty()) {
		result.update.url = local.value(u"update"_q).toObject().value(
			u"url"_q).toString().trimmed();
	}
	return result;
}

[[nodiscard]] Config &Read() {
	static auto result = ReadConfig();
	return result;
}

} // namespace

const PanelConfig &Panel() {
	return Read().panel;
}

const JournalConfig &Journal() {
	return Read().journal;
}

const UpdateConfig &Updates() {
	return Read().update;
}

void SetJournal(const QString &url, const QByteArray &key) {
	const auto path = cWorkingDir() + u"telegator.json"_q;
	auto local = ReadObject(path);
	auto journal = QJsonObject();
	journal.insert(u"url"_q, url);
	journal.insert(u"key"_q, QString::fromUtf8(key));
	local.insert(u"journal"_q, journal);
	WriteJsonFile(path, local);
	QFile(path).setPermissions(QFile::ReadOwner | QFile::WriteOwner);
	Read().journal = { .url = url, .key = key };
}

bool PanelAllowed(not_null<Main::Session*> session) {
	const auto &accounts = Panel().accounts;
	return ranges::contains(accounts, session->userId().bare);
}

void WriteJsonFile(const QString &path, const QJsonObject &object) {
	auto file = QSaveFile(path);
	const auto data = QJsonDocument(object).toJson(QJsonDocument::Compact);
	if (!file.open(QIODevice::WriteOnly)
		|| file.write(data) != data.size()
		|| !file.commit()) {
		LOG(("Telegator: could not save %1: %2").arg(path, file.errorString()));
	}
}

} // namespace Telegator
