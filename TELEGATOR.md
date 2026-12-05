# Telegator — свой клиент Telegram (форк Telegram Desktop)

Клиент Telegram для владельца и сотрудников (Mac и Windows) на основе чистого `telegramdesktop/tdesktop`: боковая панель — страница с сервера владельца рядом с чатом — и функции, которых нет в официальном. Наш код — `Telegram/SourceFiles/telegator/`, остальное чужое.

- **Клиент — окно, «руки» у сервера.** Кнопка или пункт меню сообщают серверу «выбрали X для сообщения Y в чате Z»; отправку, закреп и реакции делает сервер своей сессией, подтверждения показывает его страница. Меню меняется без сборки. Исключение — «Реквизиты»: оформление, отправка и закреп в клиенте (владелец 23.09: «не планирую этот скрипт часто менять»). Правила задаёт модуль админки `tokenator-admin/src/apps/requisites`: клиент сверяют с его эталонами, эталоны под ошибку клиента не подгонять.
- **Договор страницы — `window.Telegator`** (`BridgeScript()` в `telegator_panel_bridge.cpp`): страница на сервере обновляется без клиента, поэтому любое изменение вызовов — новый номер `bridge`.
- **Не множить конфликты с Telegram:** логика только в нашей папке, в чужих файлах 1–3 строки с меткой `// Telegator`. Унаследованные workflow Telegram отключены: не включать, файлы не удалять.
- **Деловой специфики владельца в репозитории нет** (адреса, названия действий, ключи): он публичный. Всё в локальном `telegator.json`; без адреса панели — «Панель не настроена».
- **Нельзя:** сохранять контент с таймером самоуничтожения (п. 1.4 условий Telegram API). В защищённых чатах копировать и сохранять можно, пересылать нельзя. Автообновление Telegram выключено, иначе он заменит форк официальной сборкой; своё — `telegator_update.cpp` (§Обновления сотрудникам).
- **Поиск чата по ID — только среди своих чатов, без чужого бота:** у AyuGram ID уходит стороннему боту.
- **Журнал действий** на диске сотрудника содержит переписку клиентов: диск должен быть зашифрован. Ключ отправки журнала компьютер получает сам: страница панели (мост 2: `device`, `journal`, `setJournal`) просит его у админки (`apps/journal/devices.py`) при входе оператора; список компьютеров с версией и ключом — «Компьютеры Telegator» журнала в админке.
- **Раздача.** У владельца одна копия `/Applications/Telegator.app` (Release), ставит её только скрипт; Debug у него дёргает меню.
- **Сборка на Mac владельца** (с 05.12.2026 Mac Studio M5 Max, 64 ГБ) — `--parallel 16`; Xcode 27 собирает под macOS 12+ и с флагом `META_NO_STD_FORWARD_DECLARATIONS`.

## Если беда: сборка, запуск, раздача, обновление

Разделы ниже нигде больше не записаны; читай по нужде.

### Сборка

Локально на Mac владельца (Xcode 27). Облако — запасной путь.

**Библиотеки** — готовь, когда они нужны для сборки (обычно после изменения
`Telegram/build/prepare/prepare.py` или при потере `Libraries/`; ~1 час, 27 ГБ):

```bash
cd ~/Projects/telegator-wt/dev && PATH=$(echo $PATH | tr ':' '\n' | grep -v '/.local/bin$' | paste -sd: -) ./Telegram/build/prepare/mac.sh silent
```

- `~/.local/bin/sed` на Маке владельца — GNU sed, а скрипты Telegram ждут
  системный (`sed -i ''`): без очистки PATH первый шаг падает. Rust ставится
  сам в `ThirdParty/rust`.

- Скрипт кладёт `Libraries/` и `ThirdParty/` в папку над своей копией
  репозитория, то есть в `~/Projects/telegator-wt/`, общие для всех worktree.
  Не запускай его из `~/Projects/telegator`: библиотеки лягут в `~/Projects`.
- Xcode 27 собирает только под macOS 12.0 и новее: в `prepare.py` версия
  поднята до 12.0 (метка `# Telegator`), клиенту — `CMAKE_OSX_DEPLOYMENT_TARGET`.
- С 25.09.2026 библиотеки собраны без `skip-release` — есть и Debug, и
  Release (`mac.sh silent`). Debug — для разработки агентами (быстрее
  пересборка); владельцу и сотрудникам — только Release: Debug без
  оптимизации заметно дёргает меню и настройки.

**Клиент** (первый раз ~40 минут, дальше — только изменённое):

```bash
cd ~/Projects/telegator-wt/dev/Telegram
set -a; . ~/Projects/telegator-wt/telegram_api.env; set +a
./configure.sh -D CMAKE_CONFIGURATION_TYPES=Debug -D CMAKE_COMPILE_WARNING_AS_ERROR=OFF -D CMAKE_XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED=NO -D DESKTOP_APP_DISABLE_AUTOUPDATE=ON -D DESKTOP_APP_DISABLE_CRASH_REPORTS=ON -D CMAKE_OSX_DEPLOYMENT_TARGET=12.0 -D CMAKE_CXX_FLAGS=-DMETA_NO_STD_FORWARD_DECLARATIONS -D TDESKTOP_API_ID="$TDESKTOP_API_ID" -D TDESKTOP_API_HASH="$TDESKTOP_API_HASH"
cmake --build ../out --config Debug --parallel 16
```

Release для владельца: в configure — `-D "CMAKE_CONFIGURATION_TYPES=Debug;Release"`,
сборка — `--config Release`, результат — `out/Release/Telegator.app`
(Apple Silicon и Intel, `-O3`).

- `--parallel 16`: 18 ядер и 64 ГБ; полная Release-сборка обеих архитектур —
  11 минут (05.12.2026). Прежний Mac с 16 ГБ требовал `--parallel 4` и `nice`.
- Результат — `out/Debug/Telegator.app` внутри worktree. Configure нужен один
  раз на worktree; дальше только `cmake --build`.
- `META_NO_STD_FORWARD_DECLARATIONS` — штатный выключатель range-v3: её
  предварительные объявления `std::` не собираются с libc++ из Xcode 27.
- Ключи Telegram API — `~/Projects/telegator-wt/telegram_api.env` (вне git,
  права 600), строки `TDESKTOP_API_ID=` и `TDESKTOP_API_HASH=`. Те же ключи —
  в секретах GitHub. Значения не печатать: вывод configure их содержит.

**Облако**: GitHub Actions → **Telegator macOS**, ~85 минут, артефакт
`Telegator-macos` (zip с `.app`).

```bash
gh workflow run "Telegator macOS" --repo tokenator-team/telegator --ref main -f only_cache=false
```

- `only_cache=true` — только собрать библиотеки в кеш. Кеш привязан к хэшу
  `prepare.py`, поэтому после его изменения первая сборка — с библиотеками.
- Ключи — секреты репозитория `TDESKTOP_API_ID` / `TDESKTOP_API_HASH`; без них
  подставляются тестовые ключи Telegram (вход сильно ограничен).

### Запуск собранного клиента на Mac владельца

Клиент называется Telegator (bundle id `io.github.kdedushev.telegator`) и
ставится рядом с Telegram Desktop, не трогая его сессию. Все сборки на Mac —
локальные, облачные, отладочные — берут одну папку данных
`~/Library/Application Support/Telegator/`: там вход в аккаунт и
`telegator.json` (формат — `telegator/telegator_config.h`). Владелец входит
один раз, новая сборка и запуск двойным щелчком вход не теряют. Отладочная
сборка Telegram хранила бы данные рядом с приложением — метка `// Telegator`
в `logs.cpp`.

**У владельца ровно одна копия — `/Applications/Telegator.app` (Release).**
Новую сборку ставит только скрипт: собрать Release (раздел «Сборка»), затем

```bash
tools/telegator/install_mac.sh
```

Он закрывает Telegator, переносит (не копирует) `out/Release/Telegator.app`
в `/Applications`, убирает сборки из Launch Services и запускает. Копии в
`builds/`, на рабочем столе, в `/tmp` не делать (владелец 25.09.2026: копий
накопилось несколько).

Агенту для проверки своей правки — Debug из `out/Debug` (закрыв установленный),
после проверки обязательно вернуть владельцу его копию; `--restore` удаляет
`out/Debug/Telegator.app`, чтобы в поиске Spotlight не было второго Telegator
(следующая Debug-сборка создаёт его заново):

```bash
open -n ~/Projects/telegator-wt/dev/out/Debug/Telegator.app
tools/telegator/install_mac.sh --restore
```

- Второй Telegator с той же папкой не запускается, а открывает окно первого:
  чтобы проверить новую сборку, закрой работающую.
- `-workdir <папка>` — только для опыта на отдельном аккаунте: там свой вход,
  перед удалением папки — выйти из аккаунта.


### Раздача сотрудникам (macOS)

Собрать Release (раздел «Сборка»), затем

```bash
tools/telegator/package_mac.sh
```

Результат — `~/Projects/telegator-wt/dist/Telegator-<версия>-<коммит>.dmg`:
окно «перетащите в Программы» с подсказкой первого запуска. В пакет кладётся
`~/Projects/telegator-wt/package.json` (вне git, только раздел `panel`) —
`Contents/Resources/telegator.json` (Windows — `telegator.package.json` рядом
с exe); разделы `panel` и `update` пакета главнее своего `telegator.json` в
папке данных, тот нужен сборкам без пакета и для ключа журнала. Ключ журнала в пакет не кладётся: он у каждого компьютера
свой и выдаётся при входе в панель. Подпись — ad hoc (macOS один раз просит «Всё равно открыть»);
`TELEGATOR_SIGN_IDENTITY` — подпись сертификатом Developer ID. Сотрудник
входит в панель своим логином админки — `tk admin add-staff` меты.

### Раздача сотрудникам (Windows)

Облако: `gh workflow run telegator-win.yml --repo tokenator-team/telegator --ref main`
(Actions → «Telegator Windows»), затем `tools/telegator/fetch_win.sh` —
`~/Projects/telegator-wt/dist/Telegator-setup.exe`. Панель — секрет
`TELEGATOR_PANEL_CONFIG`, ложится рядом с exe; артефакт — 7z под ключом
`~/Projects/telegator-wt/artifact.key` (= секрет `TELEGATOR_ARTIFACT_KEY`).
Библиотеки — в кеше Actions; недособранные — перезапуск продолжает.
Бесплатный раннер — 16 ГБ: компилятор ограничен `/MP2` и подкачкой
(без этого C1060). Сборка Telegator — ~2,5 ч. Первый запуск — SmartScreen
«Подробнее → Выполнить в любом случае».

### Обновления сотрудникам

Telegator раз в 3 часа читает `current.json` (адрес — раздел `update` в
`telegator.json`, в пакете — из `package.json`), скачивает сборку новее своей
`kBuild` (`telegator_update.cpp`), сверяет sha256 и спрашивает «Перезапустить
сейчас?»; «Позже» — поставится при закрытии. Mac: сборка распаковывается и
проверяется рядом с программой (`.Telegator.update`) и при выходе меняется с ней
местами одним действием (`renamex_np`); старая копия живёт до запуска новой. Папка
не своя — замена скриптом с паролем macOS. Windows: помощник `kInstallScript`
ждёт выхода Telegator, молча ставит установщик и запускает снова.
Адрес — только https; отозванный ключ журнала клиент стирает, панель выдаёт новый.
Подпись обновлений своим ключом не делаем (владелец 02.12.2026: «как будто это не
гравная проблема если взломают наш сервер»); журнал не ловит действия с телефона —
пока не нужно («тут пофиг пока что»).
Выпуск: поднять `kBuild` и влить, собрать Release (Windows — облако, там же
шаг «Update test» проверяет обновление на месте), затем сначала пробной группе,
через день — всем:

```bash
tools/telegator/package_mac.sh
make preflight   # пакет, номер сборки против сервера, запуск на чистой папке
tools/telegator/publish_update.sh --pilot mac ~/Projects/telegator-wt/dist/Telegator-mac-<сборка>.zip
tools/telegator/publish_update.sh --pilot win ~/Projects/telegator-wt/dist/Telegator-setup.exe <сборка>
tools/telegator/publish_update.sh promote mac
tools/telegator/publish_update.sh promote win
```

Пробная группа — `publish_update.sh pilot-devices <device_id>...` (id — в
«Компьютерах Telegator»). Дошло ли — там же: версия `7.5.1 #<сборка>`.
Там же «Нештатные закрытия за 7 дней»: прошлый запуск не убрал отметку
`telegator_running.json` (сбой, принудительное закрытие, питание) — запись
`unclean_exit` в журнале. Причину она не показывает; оператора по ней не судить.

Файлы — том `caddy-data` админки (`/data/telegator-updates`, маршрут в
`deploy/caddy/Caddyfile`). Секрет `TELEGATOR_PANEL_CONFIG` для Windows должен
содержать и `update`. Сборки без `telegator_update.cpp` обновляются только
ручной установкой.

### Обновление с Telegram

Слиянием тега, не rebase: `main` на GitHub не переписываем, а конфликты
разрешаются один раз (05.12.2026 так перешли с 7.2.9 на 7.5.1: 10 файлов).

```bash
git fetch upstream --tags
git merge-tree --write-tree --name-only HEAD <тег>   # заранее: какие файлы в конфликте
git merge --no-ff <тег>                               # в копии tk kopiya
```

Конфликты — в местах `// Telegator` и в агентских файлах (`AGENTS.md`,
`.agents/skills`). `prepare.py` бери у Telegram, если он сам решает то, что
решала наша заплатка. После слияния — библиотеки (если менялся `prepare.py`),
сборка, проверка в клиенте на копии данных, `make preflight`, пробная группа.
Облачные workflow сверяй с upstream `win.yml`/`mac.yml` (аргументы
`prepare`/`configure`, очистка кеша `prune_libraries.sh`).

`AGENTS.md` у нас — раздел «Telegator» и сжатая выжимка upstream: в его
конфликте оставь нашу версию и перенеси из `git diff <старая база> <новая> --
AGENTS.md` только правила, нужные почти в любой задаче; подробности агенты
читают в оригинале upstream.

### «Реквизиты»

Пункт меню сообщения — `telegator_requisites.*`, оформление —
`telegator_requisites_format.*`: перенос модуля админки
`tokenator-admin/src/apps/requisites` (там правила владельца и их тесты).
Поменять правила: сначала модуль и его тесты, затем эталоны, затем перенос
в C++, пока проверка не станет зелёной:

```bash
cd ~/Projects/tokenator/tokenator-admin
PYTHONPATH=src .venv/bin/python ~/.tokenator-konveyer/rekvizity-telegator/export_vectors.py
cd ~/Projects/telegator-wt/dev/Telegram
cmake --build ../out --config Debug --target test_telegator_requisites --parallel 16
../out/Debug/test_telegator_requisites ~/.tokenator-konveyer/rekvizity-telegator/vectors.json
```

- Эталоны (`vectors.json`, «вход → ответ модуля», сравнение байт в байт,
  `entities` в единицах UTF-16) лежат вне репозитория: он публичный, а в
  тестах модуля — примеры владельца.

### Гигиена — чтобы не копился мусор

- **`builds/` не используется** — установленная копия одна (раздел «Запуск»).
  Нашёл старую сборку с `tdata/` или `workdir/` — сначала выйти в ней из
  аккаунта (иначе на сервере Telegram остаётся активная сессия), затем удалить.
- **GitHub:** артефакты сборок живут 14 дней; кеш библиотек может удалиться после 7 дней без сборок. Если обычная сборка не проходит из-за отсутствующего кеша, запусти `only_cache=true` и повтори сборку.
