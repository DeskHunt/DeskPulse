# Подготовка и публикация релиза DeskPulse 1.2.5

## Готовый локальный релиз

В папке `release\`:

- `DeskPulse-1.2.5\` — распакованный релиз;
- `DeskPulse-1.2.5-Release.zip` — тот же релиз одним архивом для загрузки на
  GitHub Releases;
- `DeskPulse-1.2.5-Release.zip.sha256.txt` — SHA-256 архива.

Предыдущие релизы (`1.1.1`, `1.1.2`, `1.2.0`, `1.2.1`, `1.2.2`, `1.2.3`,
`1.2.4`) и их архивы сохранены в `release\`.

Состав `DeskPulse-1.2.5\`:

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

`DeskPulse_Setup.exe` не входит в основной портативный набор 1.2.5. Он остаётся
необязательным и собирается только явной командой
`build_installer.bat --with-installer` (или `DESKPULSE_WITH_INSTALLER=1`).

## Публикация на GitHub

Репозиторий проекта: <https://github.com/DeskHunt/DeskPulse>  
Релиз: <https://github.com/DeskHunt/DeskPulse/releases/tag/v1.2.5>

Релиз `v1.2.5` публикуется из подготовленной папки `release\` через GitHub CLI:

```bat
gh release create v1.2.5 release\DeskPulse-1.2.5\DeskPulse.exe ^
  release\DeskPulse-1.2.5-Release.zip ^
  release\DeskPulse-1.2.5-Release.zip.sha256.txt ^
  release\DeskPulse-1.2.5\SHA256SUMS.txt ^
  --repo DeskHunt/DeskPulse --title "DeskPulse 1.2.5" --notes-file RELEASE_NOTES.md
```

Проверка опубликованного релиза:

```bat
gh release view v1.2.5 --repo DeskHunt/DeskPulse
gh release download v1.2.5 --repo DeskHunt/DeskPulse --pattern "DeskPulse.exe"
```

Основные ассеты релиза:

- `DeskPulse.exe` — главный файл для пользователя;
- `DeskPulse-1.2.5-Release.zip` — полный портативный набор с документацией и
  исходниками;
- `DeskPulse-1.2.5-Release.zip.sha256.txt` — SHA-256 архива;
- `SHA256SUMS.txt` — контрольные суммы файлов распакованного релиза.

В исходном комплекте также лежат `.github/workflows/build.yml` и
`release.yml` для CI-сборки в GitHub Actions, если они включены в репозитории;
локальный релиз 1.2.5 публикуется через `gh release create`.

### Шаблон описания релиза

```markdown
DeskPulse 1.2.5 — Windows 10/11 x64

Автономная поставка одним файлом:
- скачайте DeskPulse.exe и запустите двойным щелчком;
- Visual C++ Redistributable, Visual Studio, CMake и дополнительные DLL не
  требуются;
- настройки, Clipboard History и кэш хранятся в %APPDATA%\DeskPulse и
  сохраняются при замене EXE и переносе файла в другую папку.

Что нового в 1.2.5:
- новая структура настроек: «Основное», «Сцены», «Монитор», «Bluetooth»,
  «Буфер», «DeskTimer»; вкладка «Остров» убрана, её настройки перенесены в
  «Основное»;
- «Основное»: «Оформление», «Система», «Сцены и порядок» и «Настройки
  острова»; при нехватке высоты окна содержимое прокручивается колесом мыши;
- «Режим отображения» и «Положение острова» — выпадающие списки того же вида,
  что «Фон» и «Тема»; значение меняется только после выбора пункта; отступы
  X/Y меняются кнопками −/+; всё сохраняется по «Сохранить» и после
  перезапуска;
- список «Сцены и порядок» показывает только включённые сцены: снятие галочки
  на вкладке «Сцены» сразу убирает сцену, включение возвращает её на прежнее
  место; настройки отключённой сцены и порядок сохраняются;
- «Clipboard History» как название сцены заменено на «Буфер», «Таймер» — на
  «DeskTimer»; внутренние ключи конфигурации не менялись.

Функциональность модулей, медиа-часть 1.2.2, File Tray и Clipboard History,
Audio Scene, System Monitor, Bluetooth, погода, календарь, Pomodoro/DeskTimer и
установщик не изменялись.

Портативный набор 1.2.5 содержит только DeskPulse.exe и документацию;
DeskPulse_Setup.exe в него не входит.

Проверено 24.12.2026 на Windows 11 x64 (1920×1080, масштаб 100%);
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
- Версия EXE `1.2.5.0`, иконка DeskPulse, встроенные RCDATA-иконки сервисов
  присутствуют.
- В основном наборе публикации нет `DeskPulse_Setup.exe`; при необходимости он
  собирается флагом `--with-installer` и не попадает в `DeskPulse-1.2.5\`.
- Вкладки настроек: «Основное», «Сцены», «Монитор», «Bluetooth», «Буфер»,
  «DeskTimer»; вкладки «Остров» и «Модули» отсутствуют.
- «Основное»: видны «Оформление», «Система», «Сцены и порядок», «Настройки
  острова»; все блоки помещаются при 100% масштабе; при уменьшении высоты окна
  работает прокрутка колесом, шапка и нижние кнопки не перекрываются.
- Выпадающие списки «Режим отображения» и «Положение острова» открываются по
  клику, не меняют значение до выбора пункта, закрываются после выбора/Escape;
  выбор сохраняет `Appearance.StripMode` (со сбросом override) и
  `Appearance.Position`; отступы X/Y меняются кнопками −/+ и сохраняются.
- Сцены: снятие галочки «Погода» на вкладке «Сцены» сразу убирает строку из
  «Сцены и порядок»; после сохранения и перезапуска `Modules.Weather=0`,
  `Modules.WeatherCity` и остальные ключи целы; включение возвращает сцену на
  прежнее место; перемещение «Буфер» выше «DeskTimer» сохраняет
  `Modules.TabOrder=hardware,bluetooth,airquality,transfers,volume,filetray,weather,calendar,clipboard,timer,lyrics`
  и порядок после перезапуска; скрытые ключи порядка сохранены.
- Совместимость: старый `config.ini` и минимальная конфигурация без ключей
  острова отображают значения по умолчанию «Остров», «Сверху по центру»,
  `0`, `0`; сохранение не создаёт дубликатов ключей.
- Медиа-код 1.2.2 не менялся; при запуске SMTC-сессии Chrome, Яндекс Музыки
  и Telegram читаются. Полный прогон перемотки в 1.2.5 не повторялся.
- `SHA256SUMS.txt` внутри `release\DeskPulse-1.2.5\` соответствует файлам
  релиза; SHA-256 архива — в `DeskPulse-1.2.5-Release.zip.sha256.txt`.
- Известные ограничения проверки 1.2.5 перечислены в README.md и CHANGELOG.md
  (масштаб 100%, drag-перестановка строк, клавиатурная навигация в списках,
  полный прогон модулей).
