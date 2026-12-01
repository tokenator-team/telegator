#!/bin/bash
# Выкладывает обновление Telegator на сервер админки: Telegator сам скачает
# его в течение трёх часов и предложит перезапуститься.
#
#   tools/telegator/publish_update.sh [--pilot] mac ~/Projects/telegator-wt/dist/Telegator-mac-<сборка>.zip
#   tools/telegator/publish_update.sh [--pilot] win ~/Projects/telegator-wt/dist/Telegator-setup.exe <сборка>
#   tools/telegator/publish_update.sh pilot-devices <device_id>...   # кто в пробной группе
#   tools/telegator/publish_update.sh promote mac|win                # пробную сборку — всем
#
# Сборка — kBuild из telegator_update.cpp того коммита, из которого собран
# файл; меньше или равную уже выложенной сервер не примет. --pilot кладёт
# сборку только пробной группе (device_id — «Компьютеры Telegator» в журнале
# админки). Файлы лежат в томе caddy-data (/data/telegator-updates), адрес
# current.json — раздел "update" в ~/Projects/telegator-wt/package.json.
set -euo pipefail

host=${STAND_HOST:-root@72.61.159.89}
ssh_opts=(-i "$HOME/.ssh/tokenator_admin_ed25519" -o ConnectTimeout=15 -o ServerAliveInterval=15)
dir=/var/lib/docker/volumes/tokenator-admin_caddy-data/_data/telegator-updates

manifest() {
	ssh "${ssh_opts[@]}" "$host" flock /tmp/telegator-updates.lock python3 - "$dir" "$@" <<'PY'
import hashlib, json, os, sys, time
folder, mode, *args = sys.argv[1:]
path = os.path.join(folder, "current.json")
data = json.load(open(path)) if os.path.exists(path) else {}
pilot = data.setdefault("pilot", {"devices": []})
if mode == "pilot-devices":
    pilot["devices"] = args
    print("пробная группа:", len(args), "компьютер(ов)")
elif mode == "promote":
    platform = args[0]
    if platform not in pilot:
        sys.exit(f"в пробной группе нет сборки {platform}")
    data[platform] = pilot.pop(platform)
    print(f"{platform} сборка {data[platform]['build']} — всем")
else:
    platform, build, name, sha, size, _ = args
    build, size = int(build), int(size)
    part = os.path.join(folder, args[5])
    if os.path.getsize(part) != size or hashlib.sha256(open(part, "rb").read()).hexdigest() != sha:
        os.remove(part)
        sys.exit("файл на сервере не совпал с выложенным (размер или sha256)")
    newest = max(data.get(platform, {}).get("build", 0), pilot.get(platform, {}).get("build", 0))
    if build <= newest:
        os.remove(part)
        sys.exit(f"на сервере уже сборка {newest}, нужна больше")
    os.replace(part, os.path.join(folder, name))
    entry = {"build": build, "file": name, "sha256": sha, "size": size}
    if mode == "pilot":
        pilot[platform] = entry
    else:
        data[platform] = entry
        pilot.pop(platform, None)
    print(f"выложено: {platform} сборка {build}" + (" — пробной группе" if mode == "pilot" else ""))
keep = {"current.json"} | {
    entry["file"] for entry in [*data.values(), *pilot.values()] if isinstance(entry, dict) and "file" in entry
}
with open(path + ".tmp", "w") as out:
    json.dump(data, out, indent=1)
os.replace(path + ".tmp", path)
# Предыдущий файл живёт, пока не выложена следующая сборка: кто-то мог начать его качать.
previous = os.path.join(folder, ".previous")
old = set(open(previous).read().split()) if os.path.exists(previous) else set()
for entry in os.listdir(folder):
    stale_part = entry.endswith(".part") and time.time() - os.path.getmtime(os.path.join(folder, entry)) > 86400
    if entry.startswith("Telegator-") and (stale_part or not entry.endswith(".part")) and entry not in keep and entry not in old:
        os.remove(os.path.join(folder, entry))
open(previous, "w").write("\n".join(sorted(keep)))
PY
}

case "${1:-}" in
	pilot-devices) shift; manifest pilot-devices "$@"; exit 0 ;;
	promote) manifest promote "${2:?mac или win}"; exit 0 ;;
	--pilot) mode=pilot; shift ;;
	*) mode=all ;;
esac

platform=${1:-}
file=${2:-}
case "$platform" in mac|win) ;; *) echo "Первый аргумент: mac или win" >&2; exit 1 ;; esac
[ -f "$file" ] || { echo "Нет файла: $file" >&2; exit 1; }
build=${3:-$(basename "$file" | sed -n 's/.*-\([0-9][0-9]*\)\.[a-z]*$/\1/p')}
[ -n "$build" ] || { echo "Не указан номер сборки" >&2; exit 1; }
case "$file" in *.zip) ext=zip ;; *.exe) ext=exe ;; *) echo "Нужен .zip или .exe" >&2; exit 1 ;; esac

name="Telegator-$platform-$build.$ext"
sha=$(shasum -a 256 "$file" | cut -d' ' -f1)
size=$(stat -f %z "$file")
ssh "${ssh_opts[@]}" "$host" "mkdir -p $dir"
part="$name.$$.$RANDOM.part"
scp "${ssh_opts[@]}" -q "$file" "$host:$dir/$part"
manifest "$mode" "$platform" "$build" "$name" "$sha" "$size" "$part"
