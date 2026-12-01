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

namespace Telegator {
namespace {

constexpr auto kBuild = 2;
constexpr auto kFirstCheckDelay = crl::time(60 * 1000);
constexpr auto kCheckPeriod = crl::time(3 * 60 * 60 * 1000);
constexpr auto kAskAgainDelay = crl::time(4 * 60 * 60 * 1000);
constexpr auto kMaxManifestSize = 64 * 1024;

#if defined Q_OS_MAC
constexpr auto kPlatform = "mac";
#elif defined Q_OS_WIN // Q_OS_MAC
constexpr auto kPlatform = "win";
#else // Q_OS_MAC || Q_OS_WIN
constexpr auto kPlatform = "";
#endif // Q_OS_MAC || Q_OS_WIN

#ifdef Q_OS_MAC
const auto kInstallScript = R"sh(pid=$1; app=$2; new=$3; relaunch=$4
while kill -0 "$pid" 2>/dev/null; do sleep 0.3; done
/usr/bin/xattr -dr com.apple.quarantine "$new" 2>/dev/null
swap='rm -rf "$1.old" && mv "$1" "$1.old" && { mv "$2" "$1" || mv "$1.old" "$1"; }; rm -rf "$1.old"'
if [ -w "$app" ] && [ -w "$(dirname "$app")" ]; then
	/bin/sh -c "$swap" sh "$app" "$new"
else
	/usr/bin/osascript -e 'on run argv' -e 'do shell script ("/bin/sh -c " & quoted form of item 1 of argv & " sh " & quoted form of item 2 of argv & " " & quoted form of item 3 of argv) with administrator privileges' -e 'end run' "$swap" "$app" "$new"
fi
if [ "$relaunch" = 1 ]; then /usr/bin/open "$app"; fi
)sh";
#endif // Q_OS_MAC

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

	base::Timer _checkTimer;
	base::Timer _askTimer;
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
, _program(QCoreApplication::applicationFilePath()) {
	QDir(Folder()).removeRecursively();
	LOG(("Telegator: build %1, updates %2"
		).arg(kBuild
		).arg(Updates().url.isEmpty() ? "off" : "on"));
	if (!Updates().url.isEmpty() && *kPlatform) {
		_checkTimer.callOnce(kFirstCheckDelay);
	}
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
	const auto root = QJsonDocument::fromJson(manifest).object();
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
	const auto reply = _reply = _network.get(QNetworkRequest(url));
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
#ifdef Q_OS_MAC
	const auto target = Folder() + u"unpacked"_q;
	_unpack = std::make_unique<QProcess>();
	QObject::connect(
		_unpack.get(),
		&QProcess::finished,
		[=](int code, QProcess::ExitStatus status) {
			crl::on_main([=] { _unpack = nullptr; });
			const auto apps = QDir(target).entryList(
				{ u"*.app"_q },
				QDir::Dirs);
			const auto app = apps.isEmpty()
				? QString()
				: (target + u'/' + apps.front());
			if (status != QProcess::NormalExit
				|| code != 0
				|| !QFileInfo(app + u"/Contents/MacOS/Telegator"_q)
					.isExecutable()) {
				LOG(("Telegator: could not unpack the update, code %1"
					).arg(code));
				return;
			}
			ready(app);
		});
	_unpack->start(
		u"/usr/bin/ditto"_q,
		{ u"-x"_q, u"-k"_q, path, target });
#else // Q_OS_MAC
	ready(path);
#endif // Q_OS_MAC
}

void Updater::ready(const QString &path) {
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

bool Updater::installOnExit(bool relaunch) {
	if (_ready.isEmpty()) {
		return false;
	}
	relaunch = relaunch || _relaunch;
#if defined Q_OS_MAC
	const auto bundle = QDir(
		QFileInfo(_program).absolutePath() + u"/../.."_q
	).canonicalPath();
	if (!bundle.endsWith(u".app"_q) || bundle.startsWith(u"/Volumes/"_q)) {
		LOG(("Telegator: update skipped, app runs from %1").arg(bundle));
		return false;
	}
	const auto script = Folder() + u"install.sh"_q;
	auto file = QFile(script);
	if (!file.open(QIODevice::WriteOnly)
		|| file.write(kInstallScript) < 0) {
		return false;
	}
	file.close();
	return QProcess::startDetached(u"/bin/sh"_q, {
		script,
		QString::number(QCoreApplication::applicationPid()),
		bundle,
		_ready,
		relaunch ? u"1"_q : u"0"_q,
	});
#elif defined Q_OS_WIN // Q_OS_MAC
	auto command = u"ping -n 4 127.0.0.1 >nul & \"%1\" /VERYSILENT "
		"/SUPPRESSMSGBOXES /NORESTART"_q.arg(QDir::toNativeSeparators(_ready));
	if (relaunch) {
		command += u" && start \"\" \"%1\""_q.arg(
			QDir::toNativeSeparators(_program));
	}
	auto process = QProcess();
	process.setProgram(u"cmd.exe"_q);
	process.setNativeArguments(u"/c \""_q + command + u'"');
	return process.startDetached();
#else // Q_OS_MAC || Q_OS_WIN
	return false;
#endif // Q_OS_MAC || Q_OS_WIN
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
