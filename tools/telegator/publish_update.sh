#!/bin/bash
# Выкладывает обновление Telegator на сервер админки: Telegator сам скачает
# его в течение трёх часов и предложит перезапуститься.
#
#   tools/telegator/publish_update.sh mac ~/Projects/telegator-wt/dist/Telegator-mac-<сборка>.zip
#   tools/telegator/publish_update.sh win ~/Projects/telegator-wt/dist/Telegator-setup.exe <сборка>
#
# Сборка — kBuild из telegator_update.cpp того коммита, из которого собран
# файл; меньше или равную уже выложенной сервер не примет. Файлы лежат в
# томе caddy-data (/data/telegator-updates), адрес current.json — раздел
# "update" в ~/Projects/telegator-wt/package.json.
set -euo pipefail

platform=${1:-}
file=${2:-}
case "$platform" in mac|win) ;; *) echo "Первый аргумент: mac или win" >&2; exit 1 ;; esac
[ -f "$file" ] || { echo "Нет файла: $file" >&2; exit 1; }
build=${3:-$(basename "$file" | sed -n 's/.*-\([0-9][0-9]*\)\.[a-z]*$/\1/p')}
[ -n "$build" ] || { echo "Не указан номер сборки" >&2; exit 1; }
case "$file" in *.zip) ext=zip ;; *.exe) ext=exe ;; *) echo "Нужен .zip или .exe" >&2; exit 1 ;; esac

host=${STAND_HOST:-root@72.61.159.89}
ssh_opts=(-i "$HOME/.ssh/tokenator_admin_ed25519" -o ConnectTimeout=15 -o ServerAliveInterval=15)
dir=/var/lib/docker/volumes/tokenator-admin_caddy-data/_data/telegator-updates
name="Telegator-$platform-$build.$ext"
sha=$(shasum -a 256 "$file" | cut -d' ' -f1)
size=$(stat -f %z "$file")

ssh "${ssh_opts[@]}" "$host" "mkdir -p $dir"
scp "${ssh_opts[@]}" -q "$file" "$host:$dir/$name.part"
ssh "${ssh_opts[@]}" "$host" python3 - "$dir" "$platform" "$build" "$name" "$sha" "$size" <<'PY'
import json, os, sys
folder, platform, build, name, sha, size = sys.argv[1:]
build, size = int(build), int(size)
part = os.path.join(folder, name + ".part")
if os.path.getsize(part) != size:
    os.remove(part)
    sys.exit("файл дошёл не целиком")
manifest_path = os.path.join(folder, "current.json")
manifest = json.load(open(manifest_path)) if os.path.exists(manifest_path) else {}
previous = manifest.get(platform, {})
if build <= previous.get("build", 0):
    os.remove(part)
    sys.exit(f"на сервере уже сборка {previous['build']}, нужна больше")
os.replace(part, os.path.join(folder, name))
manifest[platform] = {"build": build, "file": name, "sha256": sha, "size": size}
with open(manifest_path + ".tmp", "w") as out:
    json.dump(manifest, out, indent=1)
os.replace(manifest_path + ".tmp", manifest_path)
keep = {name, previous.get("file"), "current.json"}
for entry in os.listdir(folder):
    if entry.startswith(f"Telegator-{platform}-") and entry not in keep:
        os.remove(os.path.join(folder, entry))
print(f"выложено: {platform} сборка {build}")
PY
