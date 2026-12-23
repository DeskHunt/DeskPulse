# Подготовка и публикация релиза DeskPulse 1.2.3

## Готовый локальный релиз

В папке `release\`:

- `DeskPulse-1.2.3\` — распакованный релиз;
- `DeskPulse-1.2.3-Release.zip` — тот же релиз одним архивом для загрузки на
  GitHub Releases;
- `DeskPulse-1.2.3-Release.zip.sha256.txt` — SHA-256 архива.

Предыдущие релизы (`1.1.1`, `1.1.2`, `1.2.0`, `1.2.1`, `1.2.2`) и их архивы
сохранены в `release\`.

Состав `DeskPulse-1.2.3\`:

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

`DeskPulse_Setup.exe` не входит в основной портативный набор 1.2.3. Он остаётся
необязательным и собирается только явной командой
`build_installer.bat --with-installer` (или `DESKPULSE_WITH_INSTALLER=1`).

## Публикация на GitHub

Репозиторий проекта: <https://github.com/DeskHunt/DeskPulse>  
Релиз: <https://github.com/DeskHunt/DeskPulse/releases/tag/v1.2.3>

Релиз `v1.2.3` публикуется из подготовленной папки `release\` через GitHub CLI:

```bat
gh release create v1.2.3 release\DeskPulse-1.2.3\DeskPulse.exe ^
  release\DeskPulse-1.2.3-Release.zip ^
  release\DeskPulse-1.2.3-Release.zip.sha256.txt ^
  release\DeskPulse-1.2.3\SHA256SUMS.txt ^
  --repo DeskHunt/DeskPulse --title "DeskPulse 1.2.3" --notes-file RELEASE_NOTES.md
```

Проверка опубликованного релиза:

```bat
gh release view v1.2.3 --repo DeskHunt/DeskPulse
gh release download v1.2.3 --repo DeskHunt/DeskPulse --pattern "DeskPulse.exe"
```

Основные ассеты релиза:

- `DeskPulse.exe` — главный файл для пользователя;
- `DeskPulse-1.2.3-Release.zip` — полный портативный набор с документацией и
  исходниками;
- `DeskPulse-1.2.3-Release.zip.sha256.txt` — SHA-256 архива;
- `SHA256SUMS.txt` — контрольные суммы файлов распакованного релиза.

В исходном комплекте также лежат `.github/workflows/build.yml` и
`release.yml` для CI-сборки в GitHub Actions, если они включены в репозитории;
локальный релиз 1.2.3 опубликован через `gh release create`.

### Шаблон описания релиза

```markdown
DeskPulse 1.2.3 — Windows 10/11 x64

Автономная поставка одним файлом:
- скачайте DeskPulse.exe и запустите двойным щелчком;
- Visual C++ Redistributable, Visual Studio, CMake и дополнительные DLL не
  требуются;
- настройки, Clipboard History и кэш хранятся в %APPDATA%\DeskPulse и
  сохраняются при замене EXE и переносе файла в другую папку.

Что нового в 1.2.3:
- в настройках «Стиль острова» теперь четыре варианта: Остров (iPhone),
  Панель Windows 11, Вырез macOS и новый Вырез Windows;
- у выреза macOS нижние углы скруглены сильнее (радиус 24 px вместо 16 px);
- Вырез Windows — верхний вырез с плоским верхом и нижними углами 8 px, как у
  Панели Windows 11; при нижней привязке оба выреза недоступны;
- выбор сохраняется в Appearance.ShapeStyle (pill, w11, notch, winnotch) и
  доступен также в контекстном меню «Стиль острова».

Медиа-часть 1.2.2 сохранена без изменений: исправление Seek в SMTC, UIA-фолбэк
для Яндекс Музыки Store и видео Telegram Desktop, проверка фактической позиции
после перемотки.

Портативный набор 1.2.3 содержит только DeskPulse.exe и документацию;
DeskPulse_Setup.exe в него не входит.

Проверено на реальных источниках и изолированном запуске; подробности и
ограничения — docs/MEDIA-COMPATIBILITY.md и CHANGELOG.md.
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
- Версия EXE `1.2.3.0`, иконка DeskPulse, встроенные RCDATA-иконки сервисов
  присутствуют.
- В основном наборе публикации нет `DeskPulse_Setup.exe`; при необходимости он
  собирается флагом `--with-installer` и не попадает в `DeskPulse-1.2.3\`.
- Стили: в настройках четыре карточки (2×2), выбор сохраняется в
  `Appearance.ShapeStyle`; `notch` использует нижний радиус 24 px, `winnotch` —
  8 px; при нижней привязке вырезы недоступны.
- `DESKPULSE_LOG`: Яндекс Музыка — `sourceName=Яндекс Музыка`, `service=1`,
  `icon=128x128`; при видимом окне `Media fallback: ... sliderFound=1 canSeek=1
  error=-`, после перемотки `Media seek result: mechanism=uia accepted=1
  changed=1 applied=1`; при свёрнутом окне — `sliderFound=0 canSeek=0
  error=window_not_found`, `Media state: ... canSeek=0` (кэш шкалы).
- Telegram Desktop (видео): `Media fallback: ... sliderFound=1 canSeek=1`,
  `Media seek result: ... mechanism=uia accepted=1 changed=1 applied=1`;
  заголовок/исполнитель в `Media state:` — `[redacted]`; при свёрнутом окне
  просмотра — `canSeek=0` и кэш шкалы.
- Chrome YouTube — `sourceName=YouTube`, `service=4`, `icon=128x128`,
  `canSeek=1`; перемотка идёт с `mechanism=smtc`.
- `SHA256SUMS.txt` внутри `release\DeskPulse-1.2.3\` соответствует файлам
  релиза; SHA-256 архива — в `DeskPulse-1.2.3-Release.zip.sha256.txt`.
