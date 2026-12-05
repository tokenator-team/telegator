/*
This file is part of Telegator, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "telegator/telegator_crash.h"

#include "core/version.h"
#include "settings.h"
#include "telegator/telegator_journal_store.h"
#include "telegator/telegator_update.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSaveFile>

namespace Telegator {
namespace {

constexpr auto kMarkName = "telegator_running.json";

bool Started = false;

[[nodiscard]] QString MarkPath() {
	return cWorkingDir() + QString::fromLatin1(kMarkName);
}

[[nodiscard]] QJsonObject ReadMark() {
	auto file = QFile(MarkPath());
	if (!file.open(QIODevice::ReadOnly)) {
		return {};
	}
	return QJsonDocument::fromJson(file.readAll()).object();
}

[[nodiscard]] QString Pid() {
	return QString::number(QCoreApplication::applicationPid());
}

} // namespace

void CrashMarkStart() {
	if (Started) {
		return;
	}
	Started = true;
	const auto previous = ReadMark();
	if (QFile::exists(MarkPath())) {
		auto details = QJsonObject();
		details.insert(u"previous_app"_q, previous.value(u"app"_q).toString());
		details.insert(
			u"previous_started_at"_q,
			previous.value(u"started_at"_q).toString());
		auto record = QJsonObject();
		// WHY: the journal server takes only numeric accounts; 0 is
		// the computer itself, not a Telegram account.
		record.insert(u"account_id"_q, u"0"_q);
		record.insert(u"action"_q, u"unclean_exit"_q);
		record.insert(
			u"text"_q,
			u"Прошлый запуск закрылся нештатно: сбой, принудительное "
			"закрытие или выключение питания"_q);
		record.insert(u"details"_q, details);
		JournalStoreWrite(std::move(record));
		LOG(("Telegator: previous run ended without a normal exit."));
	}
	auto mark = QJsonObject();
	mark.insert(
		u"app"_q,
		u"%1 #%2"_q.arg(QString::fromLatin1(AppVersionStr)).arg(UpdateBuild()));
	mark.insert(
		u"started_at"_q,
		QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
	mark.insert(u"pid"_q, Pid());
	auto file = QSaveFile(MarkPath());
	const auto data = QJsonDocument(mark).toJson(QJsonDocument::Compact);
	if (!file.open(QIODevice::WriteOnly)
		|| file.write(data) != data.size()
		|| !file.commit()) {
		LOG(("Telegator: could not save the run mark: %1"
			).arg(file.errorString()));
	}
}

void CrashMarkFinish() {
	// WHY: a second launch that only wakes the running Telegator exits
	// normally too; it must not remove the mark of the running one.
	if (!Started || ReadMark().value(u"pid"_q).toString() != Pid()) {
		return;
	}
	if (!QFile::remove(MarkPath())) {
		LOG(("Telegator: could not remove the run mark."));
	}
}

} // namespace Telegator
