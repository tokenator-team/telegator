/*
This file is part of Telegator, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include <QtCore/QString>

class HistoryItem;

namespace Telegator {

[[nodiscard]] bool SelfDestructing(not_null<const HistoryItem*> item);
[[nodiscard]] QString CopyableText(const HistoryItem *item);

} // namespace Telegator
