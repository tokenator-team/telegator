#!/bin/bash
# Установщик Telegator для macOS: .dmg с окном «перетащите в Программы».
#
#   tools/telegator/package_mac.sh [Telegator.app]
#
# Берёт Release-сборку (по умолчанию ~/Projects/telegator-wt/dev/out/Release),
# убирает отладочные символы, кладёт в пакет настройки панели и подписывает.
# Настройки панели — ~/Projects/telegator-wt/package.json (вне git: адрес
# сервера и аккаунты — бизнес-специфика), разделы "panel" и "update"; ключ
# журнала у каждого компьютера свой и в пакет не попадает. Подпись — ad hoc,
# либо сертификат Developer ID из TELEGATOR_SIGN_IDENTITY. Результат —
# ~/Projects/telegator-wt/dist/Telegator-<версия>-<коммит>.dmg и
# Telegator-mac-<сборка>.zip для publish_update.sh.
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
root=~/Projects/telegator-wt
app=${1:-$root/dev/out/Release/Telegator.app}
config=$root/package.json
venv=$root/.package-venv
dist=$root/dist

[ -d "$app" ] || { echo "Нет сборки: $app" >&2; exit 1; }
[ -f "$config" ] || { echo "Нет настроек панели: $config" >&2; exit 1; }
/usr/bin/python3 - "$config" <<'PY'
import json, sys
data = json.load(open(sys.argv[1]))
if set(data) != {"panel", "update"} or not data["panel"].get("url") or not data["panel"].get("accounts"):
    sys.exit("package.json: нужны разделы panel (url, accounts) и update (url)")
from urllib.parse import urlsplit
url = urlsplit(str(data["update"].get("url", "")))
import re
if url.scheme != "https" or not re.fullmatch(r"[a-z0-9.-]+\.[a-z]{2,}", url.hostname or "") or not url.path.endswith(".json"):
    sys.exit("package.json: в разделе update нужен адрес https://<сервер>/…/current.json")
PY

if [ ! -x "$venv/bin/dmgbuild" ]; then
	/opt/homebrew/bin/python3 -m venv "$venv"
	"$venv/bin/pip" -q install dmgbuild Pillow
fi

version=$(plutil -extract CFBundleShortVersionString raw "$app/Contents/Info.plist")
commit=$(git -C "$(dirname "$app")/../.." rev-parse --short HEAD 2>/dev/null || echo local)
build=$(sed -n 's/^constexpr auto kBuild = \([0-9]*\);$/\1/p' "$(dirname "$app")/../../Telegram/SourceFiles/telegator/telegator_update.cpp")
[ -n "$build" ] || { echo "Не найден номер сборки kBuild" >&2; exit 1; }
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

ditto "$app" "$work/Telegator.app"
xattr -cr "$work/Telegator.app"
strip -S -x "$work/Telegator.app/Contents/MacOS/Telegator"
cp "$config" "$work/Telegator.app/Contents/Resources/telegator.json"
if [ -n "${TELEGATOR_SIGN_IDENTITY:-}" ]; then
	codesign --force --deep --options runtime --timestamp -s "$TELEGATOR_SIGN_IDENTITY" "$work/Telegator.app"
else
	codesign --force --deep -s - "$work/Telegator.app"
fi
codesign --verify --deep --strict "$work/Telegator.app"

"$venv/bin/python" "$here/dmg/background.py" "$work/background.png"
mkdir -p "$dist"
out="$dist/Telegator-$version-$commit.dmg"
rm -f "$out"
"$venv/bin/dmgbuild" -s "$here/dmg/settings.py" \
	-D app="$work/Telegator.app" -D background="$work/background.png" \
	"Telegator" "$out" >/dev/null
echo "$out ($(du -h "$out" | cut -f1 | tr -d ' '))"
zip="$dist/Telegator-mac-$build.zip"
rm -f "$zip"
ditto -c -k --keepParent "$work/Telegator.app" "$zip"
echo "$zip ($(du -h "$zip" | cut -f1 | tr -d ' '))"
