/*
This file is part of Telegator, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include <QtCore/QJsonObject>

namespace Main {
class Session;
} // namespace Main

namespace Telegator {

// Local settings of this installation, never stored in the repository.
// Read once: "panel" and "update" from the package (telegator.json in the app
// bundle's Resources, telegator.package.json next to the exe), else from
// <working dir>/telegator.json; "journal" only from the latter:
// {
//   "panel": {
//     "accounts": [ 123456789 ],        // Telegram user ids with the panel
//     "url": "https://example.com/panel" // empty or missing: no page
//   },
//   "journal": {
//     "url": "https://example.com/journal", // empty or missing: local only
//     "key": "..."                          // sent as a bearer token
//   },
//   "update": { "url": "https://example.com/current.json" } // as "panel"
// }
struct PanelConfig {
	std::vector<uint64> accounts;
	QString url;
};

struct JournalConfig {
	QString url;
	QByteArray key;
};

struct UpdateConfig {
	QString url;
};

[[nodiscard]] const PanelConfig &Panel();
[[nodiscard]] const JournalConfig &Journal();
void SetJournal(const QString &url, const QByteArray &key);
[[nodiscard]] const UpdateConfig &Updates();

// Replaces the file only after the whole JSON is written.
void WriteJsonFile(const QString &path, const QJsonObject &object);
[[nodiscard]] bool PanelAllowed(not_null<Main::Session*> session);

} // namespace Telegator
