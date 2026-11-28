/*
This file is part of Telegator, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "telegator/telegator_time.h"

#include <QtCore/QLocale>

namespace Telegator {
namespace {

[[nodiscard]] QString WithSeconds(QString format) {
	if (format.contains(u's')) {
		return format;
	}
	const auto minutes = format.lastIndexOf(u"mm"_q);
	if (minutes < 0) {
		return format;
	}
	format.insert(minutes + 2, u":ss"_q);
	return format;
}

} // namespace

QString MessageTime(const QTime &time) {
	static const auto format = WithSeconds(
		QLocale().timeFormat(QLocale::ShortFormat));
	return QLocale().toString(time, format);
}

} // namespace Telegator
