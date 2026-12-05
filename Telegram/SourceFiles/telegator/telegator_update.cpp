/*
This file is part of Telegator, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "telegator/telegator_update.h"

#include "base/timer.h"
#include "core/application.h"
#include "settings.h"
#include "telegator/telegator_config.h"
#include "telegator/telegator_journal_store.h"
#include "ui/boxes/confirm_box.h"
#include "window/window_controller.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QProcess>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include <cerrno>
#include <stdio.h>

namespace Telegator {
namespace {

constexpr auto kBuild = 5;
constexpr auto kFirstCheckDelay = crl::time(60 * 1000);
constexpr auto kCheckPeriod = crl::time(3 * 60 * 60 * 1000);
constexpr auto kAskAgainDelay = crl::time(4 * 60 * 60 * 1000);
constexpr auto kMaxManifestSize = 64 * 1024;
constexpr auto kTransferTimeout = std::chrono::seconds(60);
constexpr auto kPendingInstall = 600;
constexpr auto kKeepPrevious = crl::time(10 * 60 * 1000);

#if defined Q_OS_MACOS
constexpr auto kPlatform = "mac";
constexpr auto kInstallName = "install.sh";
#elif defined Q_OS_WIN // Q_OS_MACOS
constexpr auto kPlatform = "win";
constexpr auto kInstallName = "install.cmd";
#else // Q_OS_MACOS || Q_OS_WIN
constexpr auto kPlatform = "";
constexpr auto kInstallName = "install";
#endif // Q_OS_MACOS || Q_OS_WIN

#if defined Q_OS_MACOS
// Unpacks the update and checks its signature; $2 is next to the app when
// the app folder is writable, so the switch is one atomic rename.
const auto kUnpackScript = R"sh(id=$(/usr/libexec/PlistBuddy -c 'Print CFBundleIdentifier' "$3/Contents/Info.plist") && rm -rf "$2" && /usr/bin/ditto -x -k "$1" "$2" && { /usr/bin/xattr -dr com.apple.quarantine "$2" 2>/dev/null; true; } && [ -x "$2/Telegator.app/Contents/MacOS/Telegator" ] && /usr/bin/codesign --verify --deep --strict -R="identifier \"$id\"" "$2/Telegator.app")sh";
const auto kRelaunchScript = R"sh(while kill -0 "$1" 2>/dev/null; do sleep 0.3; done; /usr/bin/open "$2")sh";
const auto kInstallScript = R"sh(pid=$1; app=$2; new=$3; relaunch=$4
while kill -0 "$pid" 2>/dev/null; do sleep 0.3; done
swap='rm -rf "$1.new" "$1.old" && /usr/bin/ditto "$2" "$1.new" && { /usr/bin/xattr -dr com.apple.quarantine "$1.new" 2>/dev/null; true; } && /usr/bin/codesign --verify --deep --strict "$1.new" && mv "$1" "$1.old" && { mv "$1.new" "$1" || { mv "$1.old" "$1"; exit 1; }; } && rm -rf "$1.old"; rm -rf "$1.new"'
/usr/bin/osascript -e 'on run argv' -e 'do shell script ("/bin/sh -c " & quoted form of item 1 of argv & " sh " & quoted form of item 2 of argv & " " & quoted form of item 3 of argv) with administrator privileges' -e 'end run' "$swap" "$app" "$new"
if [ "$relaunch" = 1 ]; then /usr/bin/open "$app"; fi
)sh";
#elif defined Q_OS_WIN // Q_OS_MACOS
// Checked by "Update test" in telegator-win.yml: waits for the program to
// exit, installs silently, starts the program again when %4 is 1.
const auto kInstallScript = R"cmd(@echo off
:wait
tasklist /FI "PID eq %~1" /NH 2>NUL | find /I "Telegator" >NUL && (ping -n 2 127.0.0.1 >NUL & goto wait)
start "" /wait "%~2" /VERYSILENT /SUPPRESSMSGBOXES /NORESTART
if "%~4"=="1" start "" "%~3"
)cmd";
#endif // Q_OS_MACOS || Q_OS_WIN

#ifdef Q_OS_MACOS
[[nodiscard]] QString StageFolder(const QString &bundle) {
	return QFileInfo(bundle).absolutePath() + u"/.Telegator.update"_q;
}
#endif // Q_OS_MACOS

[[nodiscard]] QString Folder() {
	return cWorkingDir() + u"telegator_update/"_q;
}

[[nodiscard]] int HttpStatus(not_null<QNetworkReply*> reply) {
	return reply->attribute(
		QNetworkRequest::HttpStatusCodeAttribute).toInt();
}

class Updater final {
public:
	Updater();

	[[nodiscard]] bool installOnExit(bool relaunch);

private:
	void check();
	void checked(const QByteArray &manifest);
	void download(const QString &name, QByteArray sha256);
	void downloaded(const QString &path);
	void ready(const QString &path);
	void ask();
	void dropPrevious();
	[[nodiscard]] QString installTarget() const;

	base::Timer _checkTimer;
	base::Timer _askTimer;
	base::Timer _cleanupTimer;
	QNetworkAccessManager _network;
	QNetworkReply *_reply = nullptr;
	std::unique_ptr<QProcess> _unpack;
	const QString _program;
	QString _ready;
	bool _relaunch = false;

};

Updater::Updater()
: _checkTimer([=] { check(); })
, _askTimer([=] { ask(); })
, _cleanupTimer([=] { dropPrevious(); })
, _program(QCoreApplication::applicationFilePath()) {
	const auto pending = QFileInfo(
		Folder() + QString::fromLatin1(kInstallName)).lastModified();
	const auto installing = pending.isValid()
		&& (pending.secsTo(QDateTime::currentDateTime()) < kPendingInstall);
	if (!installing) {
		QDir(Folder()).removeRecursively();
		_cleanupTimer.callOnce(kKeepPrevious);
	}
	const auto url = QUrl(Updates().url);
	const auto secure = (url.scheme() == u"https"_q)
		|| (url.host() == u"127.0.0.1"_q);
	LOG(("Telegator: build %1, updates %2"
		).arg(kBuild
		).arg(secure ? "on" : "off"));
	if (secure && *kPlatform) {
		_checkTimer.callOnce(installing
			? crl::time(kPendingInstall * 1000)
			: kFirstCheckDelay);
	}
}

void Updater::dropPrevious() {
#ifdef Q_OS_MACOS
	const auto bundle = installTarget();
	if (bundle.isEmpty() || _unpack || !_ready.isEmpty()) {
		return;
	}
	const auto stage = StageFolder(bundle);
	if (QFileInfo(stage).isSymLink()) {
		QFile::remove(stage);
	} else {
		QDir(stage).removeRecursively();
	}
#endif // Q_OS_MACOS
}

void Updater::check() {
	_checkTimer.callOnce(kCheckPeriod);
	if (_reply || _unpack || !_ready.isEmpty()) {
		return;
	}
	auto request = QNetworkRequest(QUrl(Updates().url));
	request.setAttribute(
		QNetworkRequest::CacheLoadControlAttribute,
		QNetworkRequest::AlwaysNetwork);
	request.setTransferTimeout(kTransferTimeout);
	const auto reply = _reply = _network.get(request);
	QObject::connect(reply, &QNetworkReply::finished, [=] {
		reply->deleteLater();
		_reply = nullptr;
		if (reply->error() != QNetworkReply::NoError
			|| HttpStatus(reply) != 200) {
			LOG(("Telegator: update check failed, status %1, %2"
				).arg(HttpStatus(reply)
				).arg(reply->errorString()));
			return;
		}
		checked(reply->read(kMaxManifestSize));
	});
}

void Updater::checked(const QByteArray &manifest) {
	auto error = QJsonParseError();
	const auto root = QJsonDocument::fromJson(manifest, &error).object();
	if (error.error != QJsonParseError::NoError) {
		LOG(("Telegator: bad update list: %1").arg(error.errorString()));
		return;
	}
	const auto platform = QString::fromLatin1(kPlatform);
	auto entry = root.value(platform).toObject();
	const auto pilot = root.value(u"pilot"_q).toObject();
	const auto trial = pilot.value(platform).toObject();
	if (pilot.value(u"devices"_q).toArray().contains(
			JournalDevice().value(u"id"_q))
		&& (trial.value(u"build"_q).toInt()
			> entry.value(u"build"_q).toInt())) {
		entry = trial;
	}
	const auto build = entry.value(u"build"_q).toInt();
	const auto name = entry.value(u"file"_q).toString();
	const auto sha256 = QByteArray::fromHex(
		entry.value(u"sha256"_q).toString().toLatin1());
	if (build <= kBuild) {
		return;
	} else if (name.isEmpty()
		|| name.startsWith(u'.')
		|| name.contains(u'/')
		|| name.contains(u'\\')
		|| sha256.size() != 32) {
		LOG(("Telegator: bad update entry for build %1").arg(build));
		return;
	}
	LOG(("Telegator: downloading build %1").arg(build));
	download(name, sha256);
}

void Updater::download(const QString &name, QByteArray sha256) {
	QDir(Folder()).removeRecursively();
	QDir().mkpath(Folder());
	const auto path = Folder() + name;
	const auto file = std::make_shared<QFile>(path);
	if (!file->open(QIODevice::WriteOnly)) {
		LOG(("Telegator: could not write %1").arg(path));
		return;
	}
	const auto hash = std::make_shared<QCryptographicHash>(
		QCryptographicHash::Sha256);
	const auto failed = std::make_shared<bool>(false);
	const auto url = QUrl(Updates().url).resolved(QUrl(name));
	auto request = QNetworkRequest(url);
	request.setTransferTimeout(kTransferTimeout);
	const auto reply = _reply = _network.get(request);
	const auto take = [=] {
		const auto data = reply->readAll();
		hash->addData(data);
		if (file->write(data) != data.size()) {
			*failed = true;
		}
	};
	QObject::connect(reply, &QNetworkReply::readyRead, take);
	QObject::connect(reply, &QNetworkReply::finished, [=] {
		take();
		file->close();
		reply->deleteLater();
		_reply = nullptr;
		if (reply->error() != QNetworkReply::NoError
			|| HttpStatus(reply) != 200
			|| *failed
			|| hash->result() != sha256) {
			LOG(("Telegator: update download failed, status %1, %2"
				).arg(HttpStatus(reply)
				).arg(reply->errorString()));
			QDir(Folder()).removeRecursively();
			return;
		}
		downloaded(path);
	});
}

void Updater::downloaded(const QString &path) {
#ifdef Q_OS_MACOS
	const auto bundle = installTarget();
	if (bundle.isEmpty()) {
		return;
	}
	const auto beside = QFileInfo(bundle).isWritable()
		&& QFileInfo(QFileInfo(bundle).absolutePath()).isWritable();
	const auto target = beside
		? StageFolder(bundle)
		: (Folder() + u"unpacked"_q);
	_unpack = std::make_unique<QProcess>();
	QObject::connect(
		_unpack.get(),
		&QProcess::finished,
		[=](int code, QProcess::ExitStatus status) {
			crl::on_main([=] { _unpack = nullptr; });
			const auto app = target + u"/Telegator.app"_q;
			if (status != QProcess::NormalExit || code != 0) {
				LOG(("Telegator: could not unpack the update, code %1"
					).arg(code));
				return;
			}
			ready(app);
		});
	_unpack->start(
		u"/bin/sh"_q,
		{
			u"-c"_q,
			QString::fromUtf8(kUnpackScript),
			u"sh"_q,
			path,
			target,
			bundle,
		});
#else // Q_OS_MACOS
	ready(path);
#endif // Q_OS_MACOS
}

void Updater::ready(const QString &path) {
	if (installTarget().isEmpty()) {
		return;
	}
	_ready = path;
	LOG(("Telegator: update ready"));
	ask();
}

void Updater::ask() {
	const auto window = Core::App().activePrimaryWindow();
	if (!window) {
		_askTimer.callOnce(kAskAgainDelay);
		return;
	}
	window->show(Ui::MakeConfirmBox({
		.text = u"Вышла новая версия Telegator. Перезапустить сейчас? "
			"Это займёт несколько секунд, входы в аккаунты сохранятся. "
			"Если отложить, обновление поставится при следующем "
			"закрытии Telegator."_q,
		.confirmed = [=](Fn<void()> &&close) {
			close();
			_relaunch = true;
			Core::Quit();
		},
		.cancelled = [=](Fn<void()> &&close) {
			close();
			_askTimer.callOnce(kAskAgainDelay);
		},
		.confirmText = u"Перезапустить"_q,
		.cancelText = u"Позже"_q,
	}));
}

QString Updater::installTarget() const {
#if defined Q_OS_MACOS
	const auto bundle = QDir(
		QFileInfo(_program).absolutePath() + u"/../.."_q
	).canonicalPath();
	if (!bundle.endsWith(u".app"_q)
		|| bundle.startsWith(u"/Volumes/"_q)
		|| bundle.contains(u"/AppTranslocation/"_q)
		|| bundle.contains(u"/.Telegator.update/"_q)) {
		LOG(("Telegator: no updates, app runs from %1").arg(bundle));
		return QString();
	}
	return bundle;
#elif defined Q_OS_WIN // Q_OS_MACOS
	return _program;
#else // Q_OS_MACOS || Q_OS_WIN
	return QString();
#endif // Q_OS_MACOS || Q_OS_WIN
}

bool Updater::installOnExit(bool relaunch) {
	const auto target = _ready.isEmpty() ? QString() : installTarget();
	if (target.isEmpty()) {
		return false;
	}
	relaunch = relaunch || _relaunch;
	const auto pid = QString::number(QCoreApplication::applicationPid());
	const auto script = Folder() + QString::fromLatin1(kInstallName);
#if defined Q_OS_MACOS
	const auto staged = _ready.startsWith(StageFolder(target));
	if (staged
		&& !renamex_np(
			QFile::encodeName(target).constData(),
			QFile::encodeName(_ready).constData(),
			RENAME_SWAP)) {
		return !relaunch || QProcess::startDetached(u"/bin/sh"_q, {
			u"-c"_q,
			QString::fromUtf8(kRelaunchScript),
			u"sh"_q,
			pid,
			target,
		});
	} else if (staged) {
		LOG(("Telegator: update swap failed, error %1").arg(errno));
	}
	auto file = QFile(script);
	if (!file.open(QIODevice::WriteOnly)
		|| file.write(kInstallScript) < 0) {
		return false;
	}
	file.close();
	return QProcess::startDetached(u"/bin/sh"_q, {
		script,
		pid,
		target,
		_ready,
		relaunch ? u"1"_q : u"0"_q,
	});
#elif defined Q_OS_WIN // Q_OS_MACOS
	auto file = QFile(script);
	if (!file.open(QIODevice::WriteOnly)
		|| file.write(QByteArray(kInstallScript).replace("\n", "\r\n")) < 0) {
		return false;
	}
	file.close();
	const auto native = [](const QString &path) {
		return QDir::toNativeSeparators(path);
	};
	auto process = QProcess();
	process.setProgram(u"cmd.exe"_q);
	process.setNativeArguments(u"/c \"\"%1\" %2 \"%3\" \"%4\" %5\""_q.arg(
		native(script),
		pid,
		native(_ready),
		native(_program),
		relaunch ? u"1"_q : u"0"_q));
	return process.startDetached();
#else // Q_OS_MACOS || Q_OS_WIN
	return false;
#endif // Q_OS_MACOS || Q_OS_WIN
}

Updater *Instance = nullptr;

} // namespace

int UpdateBuild() {
	return kBuild;
}

void UpdateStart() {
	if (!Instance) {
		Instance = new Updater();
	}
}

bool UpdateOnExit(bool relaunch) {
	return Instance && Instance->installOnExit(relaunch);
}

} // namespace Telegator
