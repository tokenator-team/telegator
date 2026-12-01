/*
This file is part of Telegator, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

namespace Telegator {

[[nodiscard]] int UpdateBuild();
void UpdateStart();
[[nodiscard]] bool UpdateOnExit(bool relaunch);

} // namespace Telegator
