/*
This file is part of Telegator, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "telegator/telegator_lifetime.h"

#include "data/data_media_types.h"
#include "history/history_item.h"

namespace Telegator {

bool SelfDestructing(not_null<const HistoryItem*> item) {
	const auto media = item->media();
	return item->isEphemeral()
		|| (item->ttlDestroyAt() > 0)
		|| (media && media->ttlSeconds() > 0);
}

QString CopyableText(const HistoryItem *item) {
	return (item && !SelfDestructing(item))
		? item->originalText().text
		: QString();
}

} // namespace Telegator
