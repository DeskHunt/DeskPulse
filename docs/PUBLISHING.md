# Подготовка и публикация релиза DeskPulse V.1.1.1

## Публичный релиз

Репозиторий проекта: <https://github.com/DeskHunt/DeskPulse>  
Релиз: **DeskPulse 1.1.1**, техническая версия **`1.1.1`**, тег **`v1.1.1`**  
Страница (после публикации): <https://github.com/DeskHunt/DeskPulse/releases/tag/v1.1.1>

Новый релиз публикуется только после отдельного подтверждения пользователя.
Пуш тега **никогда** не публикует релиз автоматически: workflow
`.github/workflows/release.yml` на теге `v*` (и по `workflow_dispatch`)
только собирает кандидата и загружает артефакт
`DeskPulse-release-candidates` с правами `contents: read`.

Публикация — отдельное ручное действие:

- вручную через GitHub Actions: workflow `.github/workflows/publish.yml`
  (`workflow_dispatch`, входные параметры `tag` и `confirm`);
  запуск выполняется только при `confirm == "PUBLISH"` и в окружении
  `release` (при необходимости — с обязательным ручным одобрением
  reviewers в настройках окружения);
- либо локально командами `gh release create` (см. ниже) после отдельного
  подтверждения пользователя.

Workflow публикации проверяет, что тег указывает на `vMAJOR.MINOR.PATCH`,
совпадает с `project(DeskPulse VERSION ...)` в `CMakeLists.txt`, что релиз
ещё не создан, и только затем создаёт GitHub Release. Никакие теги не
создаются и не перемещаются автоматически.

## Версия и продуктовые имена

Единый источник истины — `CMakeLists.txt`:

- `project(DeskPulse VERSION 1.1.1)` — техническая версия;
- `DESKPULSE_RELEASE_NAME "V.1.1.1"` — публичная метка `DeskPulse V.1.1.1`;
- `DESKPULSE_OFFICIAL_REPO "DeskHunt/DeskPulse"` — официальный репозиторий
  для встроенного обновления;
- `resources/DeskPulseVersion.h.in` → `build/DeskPulseVersion.h`:
  `DESKPULSE_PRODUCT_NAME`, `DESKPULSE_RELEASE_NAME`,
  `DESKPULSE_VERSION_STRING` (`1.1.1`), `DESKPULSE_VERSION_MAJOR/MINOR/PATCH`,
  `DESKPULSE_TAG` (`v1.1.1`), `DESKPULSE_OFFICIAL_REPO`;
- `resources/DeskPulse.rc.in` → `VERSIONINFO`: FileVersion `1.1.1.0`,
  ProductVersion `1.1.1`, ProductName `DeskPulse`;
- `src/wh_compat.h` (`WH_MOD_VERSION`) и окно настроек («Информация о
  программе», «Обновления») используют сгенерированный заголовок;
- `build_installer.bat` читает версию из `CMakeLists.txt`
  (резервное значение `1.1.1`).

## Файлы релиза

В разделе **Assets** релиза `v1.1.1` публикуются:

- **`DeskPulse.exe`** — готовая автономная программа для Windows x64
  (статически слинкованная CRT, без внешних DLL); именно этот файл
  встроенный updater загружает и устанавливает;
- **`DeskPulse-Portable.zip`** — портативный комплект (EXE, документация,
  лицензии, `SHA256SUMS.txt` комплекта);
- **`SHA256SUMS.txt`** — контрольные суммы SHA-256 файлов релиза, по одной
  строке на файл:

```
<SHA-256 заглавными буквами>  <имя файла>
```

Именно из `SHA256SUMS.txt` встроенный updater берёт ожидаемый SHA-256
ассета `DeskPulse.exe`.

## Политика встроенного обновления

- Проверка идёт только по официальным GitHub Releases репозитория
  `DeskHunt/DeskPulse` по HTTPS; Draft и Pre-release исключаются; тег
  строго `vMAJOR.MINOR.PATCH`; выбирается наибольшая стабильная версия.
- Автопроверка — не чаще одного раза в календарный месяц (с догоняющей
  проверкой при следующем запуске), только получает сведения о релизе и
  никогда не скачивает и не устанавливает его.
- Ручная проверка («Проверить обновления») не ограничена месячным лимитом.
- Скачивание начинается только по явному действию пользователя и только
  для ожидаемого ассета `DeskPulse.exe` с официального HTTPS-URL.
- Политика SHA-256:
  - источник не подтверждён → скачивание/установка блокируются;
  - SHA-256 отсутствует → только ручное скачивание со страницы релиза с
    явным предупреждением, автоматическая установка запрещена;
  - SHA-256 не совпал → установка блокируется, временный файл удаляется;
  - SHA-256 совпал → установка разрешена только после отдельного
    подтверждения пользователя.
- Перед установкой проверяются размер, x64 PE, продукт `DeskPulse` и
  версия. Временный помощник `DeskPulseUpdater.exe` (встроен в EXE как
  RCDATA-ресурс и извлекается во временную папку только на время установки)
  ждёт завершения всех процессов DeskPulse, сохраняет резервную копию
  старого EXE, заменяет файл, запускает новую версию и при неудачном старте
  откатывается на резервную копию. `%APPDATA%\DeskPulse` не затрагивается.
  Постоянного службы/процесса обновления нет.

## Workflow GitHub Actions

- `.github/workflows/release.yml` — сборка кандидата на пуш тега `v*` или
  вручную; проверяет совпадение тега с `CMakeLists.txt`, собирает
  `build/Release/DeskPulse.exe`, `DeskPulse-Portable.zip`, `SHA256SUMS.txt`,
  загружает артефакт `DeskPulse-release-candidates`. Релиз не создаёт.
- `.github/workflows/publish.yml` — только ручной `workflow_dispatch`
  (`tag`, `confirm=PUBLISH`, окружение `release`); проверяет тег/версию,
  собирает те же файлы, убеждается, что релиз отсутствует, и создаёт его
  через `gh release create` без автоматического выставления `latest`.

## Локальная сборка и тесты

```bat
build_cmd.bat
build\Release\DeskPulseCoreTests.exe
```

`build_cmd.bat` собирает `build\Release\DeskPulse.exe`,
`build\Release\DeskPulseUpdater.exe` (встроенный помощник) и
`build\Release\DeskPulseCoreTests.exe` (CTest `DeskPulseCoreTests`,
чистые проверки версий, выбора релиза, SHA-политики, PE, SRM, реестра сцен,
выбора мониторов и уведомлений о заряде).
`build_installer.bat` дополнительно готовит `dist\`.

## Публикация на GitHub (только после отдельного подтверждения)

```bat
gh release create v1.1.1 ^
  dist\DeskPulse.exe ^
  dist\DeskPulse-Portable.zip ^
  dist\SHA256SUMS.txt ^
  --repo DeskHunt/DeskPulse --title "DeskPulse 1.1.1" ^
  --notes-file release\DeskPulse-V.1.1.1-Release-notes.md
```

Проверка опубликованного релиза:

```bat
gh release view v1.1.1 --repo DeskHunt/DeskPulse
gh release download v1.1.1 --repo DeskHunt/DeskPulse --dir verify --clobber
```

## Проверка перед публикацией

- Тег `v1.1.1` указывает на проверенный коммит; `CMakeLists.txt`,
  `VERSIONINFO` EXE, окно «О программе» и updater показывают `1.1.1` /
  `DeskPulse V.1.1.1`.
- `DeskPulseCoreTests.exe` — 0 ошибок.
- `DeskPulse.exe` запускается из пустой папки без DLL; `dumpbin /dependents`
  не содержит `VCRUNTIME140*`, `MSVCP140*`, `ucrtbase`; встроенный ресурс
  `IDR_UPDATER_HELPER` присутствует.
- Окно настроек: 11 вкладок (добавлена «Обновления»); все восемь сцен в
  «Сцены» и «Сцены и порядок»; переключение страниц из контекстного меню и
  трея не теряет несохранённый черновик; в multi-process режиме запрос
  маршрутизируется процессу-владельцу трея по версионированному
  `WM_COPYDATA`.
- Контекстное меню: 8 сцен в пользовательском порядке, «Открыть сцену»
  (только для включённых), «Настройки…» (для всех), переключение
  включения; правый клик не двигает остров и не переключает сцену; меню
  использует `TPM_WORKAREA`.
- Обновления: статусы, ручная проверка, месячный лимит, политика SHA-256,
  установка с подтверждением и откат — по чек-листу из отчёта о
  тестировании.
- `SHA256SUMS.txt` релиза соответствует скачанным файлам; релиз не создан
  автоматически при пуше тега.
