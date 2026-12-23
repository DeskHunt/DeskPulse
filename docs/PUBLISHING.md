# Подготовка и публикация релиза DeskPulse 1.2.4

## Готовый локальный релиз

В папке `release\`:

- `DeskPulse-1.2.4\` — распакованный релиз;
- `DeskPulse-1.2.4-Release.zip` — тот же релиз одним архивом для загрузки на
  GitHub Releases;
- `DeskPulse-1.2.4-Release.zip.sha256.txt` — SHA-256 архива.

Предыдущие релизы (`1.1.1`, `1.1.2`, `1.2.0`, `1.2.1`, `1.2.2`, `1.2.3`) и их
архивы сохранены в `release\`.

Состав `DeskPulse-1.2.4\`:

- **`DeskPulse.exe`** — автономный одиночный файл (основной и единственный
  исполняемый файл портативного набора; статический MSVC CRT, встроенные
  иконки сервисов);
- `README.md`, `INSTALL.md`, `CHANGELOG.md`, `LICENSE`,
  `THIRD-PARTY-NOTICES.txt`;
- `docs\MEDIA-COMPATIBILITY.md`, `docs\PUBLISHING.md`;
- `Source\` — исходный код, ресурсы, иконки сервисов, необязательный
  Inno-скрипт, скрипты сборки и документация (без `build`, `dist`, `release`,
  локальных Python-помощников и скриншотов);
- `SHA256SUMS.txt` — контрольные суммы всех файлов релиза (кроме самого файла
  сумм).

`DeskPulse_Setup.exe` не входит в основной портативный набор 1.2.4. Он остаётся
необязательным и собирается только явной командой
`build_installer.bat --with-installer` (или `DESKPULSE_WITH_INSTALLER=1`).

## Публикация на GitHub

Репозиторий проекта: <https://github.com/DeskHunt/DeskPulse>  
Релиз: <https://github.com/DeskHunt/DeskPulse/releases/tag/v1.2.4>

Релиз `v1.2.4` публикуется из подготовленной папки `release\` через GitHub CLI:

```bat
gh release create v1.2.4 release\DeskPulse-1.2.4\DeskPulse.exe ^
  release\DeskPulse-1.2.4-Release.zip ^
  release\DeskPulse-1.2.4-Release.zip.sha256.txt ^
  release\DeskPulse-1.2.4\SHA256SUMS.txt ^
  --repo DeskHunt/DeskPulse --title "DeskPulse 1.2.4" --notes-file RELEASE_NOTES.md
```

Проверка опубликованного релиза:

```bat
gh release view v1.2.4 --repo DeskHunt/DeskPulse
gh release download v1.2.4 --repo DeskHunt/DeskPulse --pattern "DeskPulse.exe"
```

Основные ассеты релиза:

- `DeskPulse.exe` — главный файл для пользователя;
- `DeskPulse-1.2.4-Release.zip` — полный портативный набор с документацией и
  исходниками;
- `DeskPulse-1.2.4-Release.zip.sha256.txt` — SHA-256 архива;
- `SHA256SUMS.txt` — контрольные суммы файлов распакованного релиза.

В исходном комплекте также лежат `.github/workflows/build.yml` и
`release.yml` для CI-сборки в GitHub Actions, если они включены в репозитории;
локальный релиз 1.2.4 опубликован через `gh release create`.

### Шаблон описания релиза

```markdown
DeskPulse 1.2.4 — Windows 10/11 x64

Автономная поставка одним файлом:
- скачайте DeskPulse.exe и запустите двойным щелчком;
- Visual C++ Redistributable, Visual Studio, CMake и дополнительные DLL не
  требуются;
- настройки, Clipboard History и кэш хранятся в %APPDATA%\DeskPulse и
  сохраняются при замене EXE и переносе файла в другую папку.

Что нового в 1.2.4:
- File Tray снова доступен в портативной сборке: добавление файлов и папок
  кнопкой «Добавить файлы», drag-drop, Ctrl+V/Ctrl+C, мультивыбор, перенос
  файлов в Проводник, удаление строк и очистка, полное имя во всплывающей
  подсказке, состояние «Недоступен»;
- режимы хранения File Tray: «Ссылки на оригиналы» (links) и «Внутренние
  копии» (internal) с безопасным удалением только собственных копий под
  %APPDATA%\DeskPulse\filetray\<SID>\Stored\; лимит файлов 1–25 и
  сохранение после перезапуска;
- File Tray и Clipboard History остаются отдельными списками и хранилищами;
- новая страница настроек «Остров»: режим отображения «Остров/Полоска»,
  положение top/bottom x left/center/right и отступы X/Y с ограничением
  рабочей областью выбранного монитора; правый клик «Режим полоски» сохранён;
- Audio Scene: изменение системной громкости разворачивает существующий OSD
  громкости и сразу обновляет значение Audio Scene, затем возвращает прежнюю
  сцену; FXSound и смена устройства вывода не менялись.

Медиа-часть 1.2.2 и четыре стиля острова 1.2.3 сохранены без изменений.

Портативный набор 1.2.4 содержит только DeskPulse.exe и документацию;
DeskPulse_Setup.exe в него не входит.

Проверено 24.12.2026 на Windows 11 x64 (1920×1080 + второй монитор слева);
подробности и ограничения — README.md, CHANGELOG.md и
docs/MEDIA-COMPATIBILITY.md.
```

## Автоматическая сборка и релиз (CI)

В исходниках подготовлены workflow:

- `.github/workflows/build.yml` — сборка `dist\DeskPulse.exe` на
  push/pull request/ручную запуск; артефакт `DeskPulse-win64` содержит только
  `DeskPulse.exe`;
- `.github/workflows/release.yml` — по тегу `v*` собирает приложение,
  формирует `DeskPulse-Portable.zip` и `SHA256SUMS.txt` (только для
  `DeskPulse.exe` и архива), создаёт GitHub Release через `gh release create`
  без `DeskPulse_Setup.exe`.

Для CI-публикации нужны права на запись в репозиторий и включённые Actions.
Inno Setup на runner не требуется для основного релиза. Версия приложения
берётся из `project(DeskPulse VERSION ...)` в `CMakeLists.txt` и передаётся в
Inno-скрипт из `build_installer.bat` только при сборке необязательного
установщика.

## Сборка вручную

Требования: Visual Studio 2022/2026 (MSVC x64 + CMake); Inno Setup 6.7+
нужен только для необязательного установщика.

```bat
build_cmd.bat                        :: build\Release\DeskPulse.exe (статический CRT)
build_installer.bat                  :: dist\DeskPulse.exe + SHA-256
build_installer.bat --with-installer :: + необязательный dist\DeskPulse_Setup.exe
```

`build_installer.bat`:

1. запускает `build_cmd.bat`;
2. собирает `build\installer-stage` из трёх файлов: `DeskPulse.exe`,
   `LICENSE.txt`, `THIRD-PARTY-NOTICES.txt` (DLL CRT не нужны);
3. копирует одиночный `build\installer-stage\DeskPulse.exe` в
   `dist\DeskPulse.exe`;
4. по умолчанию пропускает установщик и печатает SHA-256 `dist\DeskPulse.exe`;
   с `--with-installer` дополнительно компилирует `installer\DeskPulse.iss`
   через `ISCC.exe` в `dist\DeskPulse_Setup.exe`.

## Проверка перед публикацией

- `dist\DeskPulse.exe` запускается из пустой папки без DLL и исходников;
  `dumpbin /dependents` не содержит `VCRUNTIME140*`, `MSVCP140*`, `ucrtbase`.
- Версия EXE `1.2.4.0`, иконка DeskPulse, встроенные RCDATA-иконки сервисов
  присутствуют.
- В основном наборе публикации нет `DeskPulse_Setup.exe`; при необходимости он
  собирается флагом `--with-installer` и не попадает в `DeskPulse-1.2.4\`.
- File Tray: проверены режимы `links` и `internal`, `items.dat` с
  `F\t<path>` и `F\t<storedPath>\t<name>\t1\t<sourcePath>`, удаление только
  собственных копий в `Stored\`, Ctrl+C/V, drag-out, «Добавить файлы»,
  состояния «Недоступен» и ошибок; при `Modules.ClipboardTab=1` Clipboard
  History пишет отдельный `Clipboard\history.bin`.
- Настройки «Остров»: 7 вкладок; «Режим отображения» сохраняет
  `Appearance.StripMode` и сбрасывает `StripModeOverride`; все 6 положений и
  отступы X/Y применяются сразу, сохраняются и ограничиваются рабочей областью
  выбранного монитора; «Режим полоски» в правом меню меняет
  `StripModeOverride`; «Полоска» сохраняется после перезапуска.
- Audio Scene: `VK_VOLUME_UP` при раскрытой сцене системной громкости
  разворачивает существующий OSD «Громкость» (80% → 82%) и возвращает панель
  Audio Scene со значением 82%.
- Медиа: код 1.2.2 не менялся; при запуске SMTC-сессии Chrome, Яндекс Музыки
  и Telegram читаются. Полный прогон перемотки в 1.2.4 не повторялся.
- `SHA256SUMS.txt` внутри `release\DeskPulse-1.2.4\` соответствует файлам
  релиза; SHA-256 архива — в `DeskPulse-1.2.4-Release.zip.sha256.txt`.
- Известные ограничения проверки 1.2.4 перечислены в README.md и CHANGELOG.md
  (FXSound/смена устройства вывода, другие раскладки мониторов и DPI, крупные
  копии, входящий OLE-drop, полный медиа-прогон).
