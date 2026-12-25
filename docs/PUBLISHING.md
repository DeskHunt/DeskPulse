# Подготовка и публикация релиза DeskPulse V.1.1.4

## Публичный релиз

Репозиторий проекта: <https://github.com/DeskHunt/DeskPulse>  
Релиз: **DeskPulse 1.1.4**, техническая версия **`1.1.4`**, тег **`v1.1.4`**  
Страница: <https://github.com/DeskHunt/DeskPulse/releases/tag/v1.1.4>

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

Релиз 1.1.3 опубликован 25.12.2026 после явного подтверждения пользователя.
Релиз 1.1.4 опубликован 26.12.2026 после явного подтверждения пользователя.

## Версия и продуктовые имена

Единый источник истины — `CMakeLists.txt`:

- `project(DeskPulse VERSION 1.1.4)` — техническая версия;
- `DESKPULSE_RELEASE_NAME "V.1.1.4"` — публичная метка `DeskPulse V.1.1.4`;
- `DESKPULSE_OFFICIAL_REPO "DeskHunt/DeskPulse"` — официальный репозиторий
  для встроенного обновления;
- `resources/DeskPulseVersion.h.in` → `build/DeskPulseVersion.h`:
  `DESKPULSE_PRODUCT_NAME`, `DESKPULSE_RELEASE_NAME`,
  `DESKPULSE_VERSION_STRING` (`1.1.4`), `DESKPULSE_VERSION_MAJOR/MINOR/PATCH`,
  `DESKPULSE_TAG` (`v1.1.4`), `DESKPULSE_OFFICIAL_REPO`;
- `resources/DeskPulse.rc.in` → `VERSIONINFO`: FileVersion `1.1.4.0`,
  ProductVersion `1.1.4`, ProductName `DeskPulse`;
- `src/wh_compat.h` (`WH_MOD_VERSION`) и окно настроек («Информация о
  программе», «Обновления») используют сгенерированный заголовок;
- `build_installer.bat` читает версию из `CMakeLists.txt`
  (резервное значение `1.1.4`).

## Файлы релиза

В разделе **Assets** релиза `v1.1.4` публикуются:

- **`DeskPulse.exe`** — готовая автономная программа для Windows x64
  (статически слинкованная CRT, без внешних DLL); именно этот файл
  встроенный updater загружает и устанавливает;
- **`DeskPulse-Portable.zip`** — портативный комплект (EXE, README, INSTALL,
  CHANGELOG, LICENSE, docs, THIRD-PARTY-NOTICES.txt);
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
выбора мониторов, уведомлений о заряде, пары сцен Calendar/Weather, режимов
Calendar / Weather, реестра профилей Watch и механизма углов стрелок).
`build_installer.bat` дополнительно готовит `dist\` и архив
`DeskPulse-Portable.zip`.

## Публикация на GitHub (только после отдельного подтверждения)

```bat
gh release create v1.1.4 ^
  dist\DeskPulse.exe ^
  dist\DeskPulse-Portable.zip ^
  dist\SHA256SUMS.txt ^
  --repo DeskHunt/DeskPulse --title "DeskPulse 1.1.4" ^
  --notes-file release\DeskPulse-V.1.1.4-Release-notes.md
```

Проверка опубликованного релиза:

```bat
gh release view v1.1.4 --repo DeskHunt/DeskPulse
gh release download v1.1.4 --repo DeskHunt/DeskPulse --dir verify --clobber
```

## Проверка перед публикацией

- Тег `v1.1.4` указывает на проверенный коммит; `CMakeLists.txt`,
  `VERSIONINFO` EXE, окно «О программе» и updater показывают `1.1.4` /
  `DeskPulse V.1.1.4`.
- `DeskPulseCoreTests.exe` — 445 проверок, 0 ошибок.
- `DeskPulse.exe` запускается из пустой папки без DLL; `dumpbin /dependents`
  не содержит `VCRUNTIME140*`, `MSVCP140*`, `ucrtbase`; встроенный ресурс
  `IDR_UPDATER_HELPER` присутствует; файл не подписан.
- Окно настроек: 11 вкладок; девять сцен в «Сцены» и «Сцены и порядок»;
  Calendar и Weather стоят рядом (Calendar сразу перед Weather); переключение
  страниц из контекстного меню и трея не теряет несохранённый черновик.
- Контекстное меню: 9 сцен в пользовательском порядке, «Открыть сцену»
  (только для включённых), «Настройки…» (для всех), переключение
  включения; правый клик не двигает остров и не переключает сцену; меню
  использует `TPM_WORKAREA`.
- Calendar / Weather: режимы «Только календарь» (Calendar, Weather скрыта),
  «Только погода» (Weather, Calendar скрыта), «Календарь + погода» (две
  отдельные сцены Calendar → Weather); клик по календарю не переключает на
  погоду; крупная дата не обрезается.
- Watch: четыре механических стиля (Без цифр, Арабские цифры, Римские цифры,
  С погодой); выбор через вертикальный выпадающий список; сохранение после
  перезапуска; погодный циферблат использует общий кэш и не делает отдельных
  запросов; при отсутствии данных — нейтральный штрих.
- Основное: поле «Стиль острова» с вариантами Остров macOS, Остров Windows,
  Вырез macOS, Вырез Windows; форма не зависит от темы; выбор сохраняется.
- Все поля выбора открываются вертикальным списком: пункт применяется сразу,
  текущий отмечен, повторный клик и клик вне списка закрывают список без
  изменения значения; верхний пункт не перекрывается полем ввода города.
- `SHA256SUMS.txt` релиза соответствует скачанным файлам; релиз не создан
  автоматически при пуше тега.
