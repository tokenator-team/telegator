#!/bin/bash
# Проверка перед выкладкой Telegator для Mac — одной командой:
#
#   tools/telegator/preflight.sh [Telegator-mac-<сборка>.zip]
#
# По умолчанию берёт ~/Projects/telegator-wt/dist/Telegator-mac-<kBuild>.zip,
# собранный package_mac.sh из ~/Projects/telegator-wt/dev. Проверяет то, что
# получат люди: эталоны «Реквизитов» (без пропуска), пакет (идентификатор,
# адрес обновлений, подпись, обе архитектуры), номер сборки больше
# выложенного, и что программа запускается на чистой папке данных и
# включает обновления. Вход в аккаунт, панель и обновление на месте здесь
# не проверяются — это пробная группа (TELEGATOR.md, «Обновления»).
set -euo pipefail

root=~/Projects/telegator-wt
src=$root/dev
bundle_id=io.github.kdedushev.telegator
build=$(sed -n 's/^constexpr auto kBuild = \([0-9]*\);$/\1/p' "$src/Telegram/SourceFiles/telegator/telegator_update.cpp")
[ -n "$build" ] || { echo "Не найден kBuild в $src" >&2; exit 1; }
zip=${1:-$root/dist/Telegator-mac-$build.zip}
[ -f "$zip" ] || { echo "Нет пакета: $zip (собери package_mac.sh)" >&2; exit 1; }

fail() { echo "ОШИБКА: $*" >&2; exit 1; }
ok() { echo "OK: $*"; }

echo "== Быстрые проверки и эталоны «Реквизитов»"
(cd "$src" && TELEGATOR_REQUISITES_TEST="$src/out/Debug/test_telegator_requisites" \
	TELEGATOR_REQUIRE_REQUISITES=1 bash tools/telegator/check.sh)

work=$(mktemp -d)
pid=
cleanup() {
	[ -n "$pid" ] && kill -9 "$pid" 2>/dev/null || true
	rm -rf "$work"
}
trap cleanup EXIT
ditto -x -k "$zip" "$work"
app=$work/Telegator.app
[ -d "$app" ] || fail "в пакете нет Telegator.app"

echo "== Пакет"
[ "$(plutil -extract CFBundleIdentifier raw "$app/Contents/Info.plist")" = "$bundle_id" ] \
	|| fail "идентификатор не $bundle_id: обновление на месте не сработает"
ok "идентификатор $bundle_id"
min=$(plutil -extract LSMinimumSystemVersion raw "$app/Contents/Info.plist")
[ "${min%%.*}" -le 12 ] || fail "минимальная macOS $min, нужна 12"
ok "минимальная macOS $min"
archs=$(lipo -archs "$app/Contents/MacOS/Telegator")
[[ " $archs " == *" arm64 "* && " $archs " == *" x86_64 "* ]] || fail "архитектуры: $archs"
ok "архитектуры $archs"
codesign --verify --deep --strict "$app" || fail "подпись не проходит проверку"
ok "подпись"
update_url=$(/usr/bin/python3 - "$app/Contents/Resources/telegator.json" <<'PY'
import json, re, sys
from urllib.parse import urlsplit
try:
    data = json.load(open(sys.argv[1]))
except OSError:
    sys.exit("в пакете нет Contents/Resources/telegator.json")
url = str(data.get("update", {}).get("url", ""))
parts = urlsplit(url)
if parts.scheme != "https" or not re.fullmatch(r"[a-z0-9.-]+\.[a-z]{2,}", parts.hostname or "") or not parts.path.endswith(".json"):
    sys.exit("в пакете нет адреса обновлений https://…/current.json")
if "journal" in data:
    sys.exit("в пакете ключ журнала: он у каждого компьютера свой")
print(url)
PY
) || fail "настройки в пакете"
ok "адрес обновлений в пакете, ключа журнала нет"

echo "== Номер сборки"
current=$(curl -fsS --max-time 20 "$update_url") || fail "не прочитать $update_url"
newest=$(/usr/bin/python3 -c '
import json, sys
data = json.loads(sys.argv[1])
print(max(data.get("mac", {}).get("build", 0), data.get("pilot", {}).get("mac", {}).get("build", 0)))
' "$current")
[ "$build" -gt "$newest" ] || fail "сборка $build, а на сервере уже $newest: Telegator её не возьмёт"
ok "сборка $build больше выложенной $newest"

echo "== Запуск на чистой папке данных"
data=$work/data
mkdir -p "$data"
"$app/Contents/MacOS/Telegator" -workdir "$data/" >/dev/null 2>&1 &
pid=$!
for _ in $(seq 1 30); do
	sleep 1
	kill -0 "$pid" 2>/dev/null || fail "Telegator закрылся сам через ${SECONDS}s, смотри $data/log.txt"
	grep -q "Telegator: build $build, updates on" "$data/log.txt" 2>/dev/null && break
done
grep -q "Telegator: build $build, updates on" "$data/log.txt" 2>/dev/null \
	|| fail "за 30 с в журнале запуска нет «build $build, updates on»"
ok "запустился, обновления включены"
[ -f "$data/telegator_running.json" ] || fail "нет отметки запуска (нештатные закрытия не увидим)"
ok "отметка запуска на месте"

echo "Готово: пакет $zip можно выкладывать пробной группе."
