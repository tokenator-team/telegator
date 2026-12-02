/*
This file is part of Telegator, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "telegator/telegator_journal_store.h"

#include "base/timer.h"
#include "core/version.h"
#include "settings.h"
#include "telegator/telegator_config.h"
#include "telegator/telegator_update.h"

#include <QtCore/QDir>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QSaveFile>
#include <QtCore/QSysInfo>
#include <QtCore/QUuid>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

namespace Telegator {
namespace {

constexpr auto kFileLimit = qint64(4 * 1024 * 1024);
constexpr auto kKeepFiles = 20;
constexpr auto kBatchRecords = 200;
constexpr auto kUploadDelay = crl::time(3000);
constexpr auto kRetryDelay = crl::time(60000);
constexpr auto kSendTimeout = crl::time(60000);
constexpr auto kCurrentName = "current.jsonl";
constexpr auto kDeviceName = "telegator_device.json";

[[nodiscard]] QString Folder() {
	return cWorkingDir() + u"telegator_journal/"_q;
}

#ifndef Q_OS_WIN
constexpr auto kPrivateFile = QFileDevice::ReadOwner | QFileDevice::WriteOwner;
constexpr auto kPrivateFolder = kPrivateFile | QFileDevice::ExeOwner;

void ProtectExistingFile(const QString &path) {
	if (QFile::exists(path) && !QFile::setPermissions(path, kPrivateFile)) {
		LOG(("Telegator: journal file permissions not set: %1").arg(path));
	}
}
#endif // !Q_OS_WIN

[[nodiscard]] bool PrepareFolder() {
#ifndef Q_OS_WIN
	ProtectExistingFile(cWorkingDir() + kDeviceName);
#endif // !Q_OS_WIN
	const auto path = Folder();
	if (!QDir().mkpath(path)) {
		LOG(("Telegator: could not create journal folder: %1").arg(path));
		return false;
	}
#ifndef Q_OS_WIN
	if (!QFile::setPermissions(path, kPrivateFolder)) {
		LOG(("Telegator: journal folder permissions not set: %1").arg(path));
		return false;
	}
	for (const auto &name : QDir(path).entryList(QDir::Files | QDir::NoSymLinks)) {
		ProtectExistingFile(path + name);
	}
#endif // !Q_OS_WIN
	return true;
}

bool WritePrivateJson(const QString &path, const QJsonObject &object) {
	auto file = QSaveFile(path);
	const auto data = QJsonDocument(object).toJson(QJsonDocument::Compact);
	if (!file.open(QIODevice::WriteOnly)
#ifndef Q_OS_WIN
		|| !file.setPermissions(kPrivateFile)
#endif // !Q_OS_WIN
		|| file.write(data) != data.size()
		|| !file.commit()) {
		LOG(("Telegator: could not save %1: %2").arg(path, file.errorString()));
		return false;
	}
	return true;
}

struct Device {
	QString id;
	QString name;
	QString os;
};

// Random id kept next to telegator.json: copied data keeps it, the name tells.
[[nodiscard]] Device ReadDevice() {
	auto result = Device{
		.name = QSysInfo::machineHostName(),
		.os = QSysInfo::prettyProductName(),
	};
	auto file = QFile(cWorkingDir() + kDeviceName);
	if (file.open(QIODevice::ReadOnly)) {
		result.id = QJsonDocument::fromJson(file.readAll()).object().value(
			u"id"_q).toString();
		file.close();
	}
	if (result.id.isEmpty()) {
		result.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
		WritePrivateJson(file.fileName(), { { u"id"_q, result.id } });
	}
	return result;
}

[[nodiscard]] const Device &CurrentDevice() {
	static const auto result = ReadDevice();
	return result;
}

class Store final {
public:
	Store();

	void write(QJsonObject record);
	void kick();

private:
	struct Cursor {
		QString file;
		qint64 offset = 0;
	};

	void rotate();
	void dropOld();
	[[nodiscard]] QStringList files() const;
	[[nodiscard]] Cursor readCursor() const;
	void saveCursor(const Cursor &cursor);
	void upload();
	void uploaded(Cursor next);
	[[nodiscard]] bool lost(int count, const QString &reason);

	base::Timer _timer;
	std::unique_ptr<QNetworkAccessManager> _network;
	QString _rotatedWhileSending;
	int _batchLimit = kBatchRecords;
	const bool _ready;
	bool _sending = false;

};

Store::Store()
: _timer([this] { upload(); })
, _ready(PrepareFolder()) {
	if (_ready) {
		_timer.callOnce(kUploadDelay);
	}
}

void Store::write(QJsonObject record) {
	if (!_ready) {
		return;
	}
	const auto &device = CurrentDevice();
	record.insert(u"id"_q, QUuid::createUuid().toString(QUuid::WithoutBraces));
	record.insert(
		u"at"_q,
		QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
	record.insert(u"device_id"_q, device.id);
	record.insert(u"device_name"_q, device.name);
	record.insert(u"os"_q, device.os);
	record.insert(
		u"app"_q,
		u"%1 #%2"_q.arg(QString::fromLatin1(AppVersionStr)).arg(UpdateBuild()));

	auto file = QFile(Folder() + kCurrentName);
#ifndef Q_OS_WIN
	const auto opened = file.open(QIODevice::Append, kPrivateFile)
		&& file.setPermissions(kPrivateFile);
#else // Q_OS_WIN
	const auto opened = file.open(QIODevice::Append);
#endif // Q_OS_WIN
	if (!opened) {
		LOG(("Telegator: journal not writable: %1").arg(file.errorString()));
		return;
	}
	file.write(QJsonDocument(record).toJson(QJsonDocument::Compact) + '\n');
	const auto size = file.size();
	file.close();
	if (size >= kFileLimit) {
		rotate();
	}
	if (!_sending && !_timer.isActive()) {
		_timer.callOnce(kUploadDelay);
	}
}

void Store::kick() {
	if (_ready && !_sending) {
		_timer.callOnce(0);
	}
}

// Closed files are named by time, so the name order is the write order.
void Store::rotate() {
	const auto name = u"%1.jsonl"_q.arg(
		QDateTime::currentDateTimeUtc().toString(u"yyyyMMdd-HHmmss-zzz"_q));
	if (!QFile::rename(Folder() + kCurrentName, Folder() + name)) {
		return;
	}
	auto cursor = readCursor();
	if (cursor.file == kCurrentName) {
		cursor.file = name;
		saveCursor(cursor);
	}
	if (_sending && _rotatedWhileSending.isEmpty()) {
		_rotatedWhileSending = name;
	}
	dropOld();
}

void Store::dropOld() {
	auto closed = files();
	closed.removeAll(kCurrentName);
	const auto cursor = readCursor();
	while (closed.size() > kKeepFiles) {
		const auto name = closed.takeFirst();
		if (!Journal().url.isEmpty()
			&& (cursor.file.isEmpty() || name >= cursor.file)) {
			LOG(("Telegator: journal file %1 dropped before upload").arg(name));
		}
		QFile::remove(Folder() + name);
	}
}

QStringList Store::files() const {
	auto result = QDir(Folder()).entryList(
		{ u"*.jsonl"_q },
		QDir::Files,
		QDir::Name);
	if (result.removeAll(kCurrentName)) {
		result.push_back(kCurrentName);
	}
	return result;
}

Store::Cursor Store::readCursor() const {
	auto file = QFile(Folder() + u"cursor.json"_q);
	if (!file.open(QIODevice::ReadOnly)) {
		return {};
	}
	const auto object = QJsonDocument::fromJson(file.readAll()).object();
	return {
		.file = object.value(u"file"_q).toString(),
		.offset = qint64(object.value(u"offset"_q).toDouble()),
	};
}

void Store::saveCursor(const Cursor &cursor) {
	auto object = QJsonObject();
	object.insert(u"file"_q, cursor.file);
	object.insert(u"offset"_q, double(cursor.offset));
	WritePrivateJson(Folder() + u"cursor.json"_q, object);
}

bool Store::lost(int count, const QString &reason) {
	const auto path = Folder() + u"lost.json"_q;
	auto file = QFile(path);
	auto object = QJsonObject();
	if (file.open(QIODevice::ReadOnly)) {
		object = QJsonDocument::fromJson(file.readAll()).object();
		file.close();
	}
	const auto total = object.value(u"count"_q).toInteger() + count;
	object.insert(u"count"_q, total);
	object.insert(
		u"last_at"_q,
		QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
	object.insert(u"last_reason"_q, reason);
	if (!WritePrivateJson(path, object)) {
		_timer.callOnce(kRetryDelay);
		return false;
	}
	LOG(("Telegator: journal lost %1 record(s), %2 in total: %3"
		).arg(count
		).arg(total
		).arg(reason));
	return true;
}

void Store::upload() {
	const auto &config = Journal();
	if (config.url.isEmpty() || config.key.isEmpty() || _sending) {
		return;
	}
	auto cursor = readCursor();
	const auto all = files();
	auto index = int(all.indexOf(cursor.file));
	if (index < 0) {
		// WHY: the cursor file was dropped: continue from the next kept one.
		index = 0;
		while (index < all.size()
			&& all[index] != kCurrentName
			&& all[index] < cursor.file) {
			++index;
		}
		cursor = { .file = all.value(index), .offset = 0 };
	}
	auto records = QJsonArray();
	auto next = Cursor();
	for (; index >= 0 && index < all.size(); ++index) {
		const auto name = all[index];
		auto file = QFile(Folder() + name);
		if (!file.open(QIODevice::ReadOnly)) {
			break;
		}
		auto offset = (name == cursor.file) ? cursor.offset : qint64(0);
		file.seek(offset);
		while (records.size() < _batchLimit) {
			const auto line = file.readLine();
			if (line.isEmpty() || !line.endsWith('\n')) {
				break;
			}
			offset += line.size();
			const auto record = QJsonDocument::fromJson(line);
			if (record.isObject()) {
				records.push_back(record.object());
			}
		}
		next = { .file = name, .offset = offset };
		if (records.size() >= _batchLimit || name == kCurrentName) {
			break;
		}
	}
	if (records.isEmpty()) {
		if (!next.file.isEmpty()
			&& (next.file != cursor.file || next.offset != cursor.offset)) {
			saveCursor(next);
		}
		return;
	}
	if (!_network) {
		_network = std::make_unique<QNetworkAccessManager>();
	}
	auto request = QNetworkRequest(QUrl(config.url));
	request.setHeader(
		QNetworkRequest::ContentTypeHeader,
		u"application/json"_q);
	request.setRawHeader("Authorization", "Bearer " + config.key);
	request.setTransferTimeout(kSendTimeout);
	auto body = QJsonObject();
	body.insert(u"records"_q, records);
	_sending = true;
	const auto sent = int(records.size());
	const auto reply = _network->post(
		request,
		QJsonDocument(body).toJson(QJsonDocument::Compact));
	QObject::connect(reply, &QNetworkReply::finished, [=, this] {
		reply->deleteLater();
		_sending = false;
		const auto guard = gsl::finally([&] {
			_rotatedWhileSending = QString();
		});
		const auto status = reply->attribute(
			QNetworkRequest::HttpStatusCodeAttribute).toInt();
		if (reply->error() == QNetworkReply::NoError
			&& status >= 200
			&& status < 300) {
			const auto answer = QJsonDocument::fromJson(
				reply->readAll()).object();
			const auto accepted = answer.value(u"accepted"_q).toInt(-1);
			const auto duplicates = answer.value(u"duplicates"_q).toInt(-1);
			const auto rejected = answer.value(u"rejected"_q).toInt(-1);
			if (accepted < 0
				|| duplicates < 0
				|| rejected < 0
				|| qint64(accepted) + duplicates + rejected != sent) {
				// Records already stored come back as duplicates on retry.
				LOG(("Telegator: journal upload unconfirmed, status %1, "
					"sent %2").arg(status).arg(sent));
				_timer.callOnce(kRetryDelay);
				return;
			}
			if (rejected > 0 && !lost(rejected, u"rejected by the server"_q)) {
				return;
			}
			_batchLimit = std::min(_batchLimit * 2, kBatchRecords);
			uploaded(next);
		} else if (status == 401 || status == 403) {
			// WHY: a revoked or unknown key never starts working again: the
			// panel asks a new one when the computer has none.
			LOG(("Telegator: journal key refused, status %1").arg(status));
			SetJournal(Journal().url, QByteArray());
		} else if (status == 400 || status == 413) {
			// Django can answer 400 when the whole request is too large.
			if (sent > 1) {
				_batchLimit = sent / 2;
				LOG(("Telegator: journal batch of %1 refused, status %2, "
					"retry by %3").arg(sent).arg(status).arg(_batchLimit));
				_timer.callOnce(0);
			} else if (lost(1, u"refused with status %1"_q.arg(status))) {
				uploaded(next);
			}
		} else {
			LOG(("Telegator: journal upload failed, status %1, %2"
				).arg(status
				).arg(reply->errorString()));
			_timer.callOnce(kRetryDelay);
		}
	});
}

void Store::uploaded(Cursor next) {
	if (next.file == kCurrentName && !_rotatedWhileSending.isEmpty()) {
		next.file = _rotatedWhileSending;
	}
	saveCursor(next);
	_timer.callOnce(0);
}

[[nodiscard]] Store &Log() {
	static auto result = Store();
	return result;
}

} // namespace

void JournalStoreStart() {
	(void)Log();
}

void JournalStoreWrite(QJsonObject record) {
	Log().write(std::move(record));
}

void JournalStoreKick() {
	Log().kick();
}

QJsonObject JournalDevice() {
	auto result = QJsonObject();
	result.insert(u"id"_q, CurrentDevice().id);
	result.insert(u"name"_q, CurrentDevice().name);
	return result;
}

} // namespace Telegator
