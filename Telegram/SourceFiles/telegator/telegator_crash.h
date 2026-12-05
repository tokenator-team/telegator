/*
This file is part of Telegator, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

namespace Telegator {

// A mark file lives while Telegator runs. A mark left by the previous run
// means it ended without a normal exit: a crash, a forced quit or a power
// loss. The next run reports that to the journal once.

// WHY: called where the journal starts, so only the main instance marks.
void CrashMarkStart();

// Removes the mark of this process on a normal exit.
void CrashMarkFinish();

} // namespace Telegator
