# Подготовка и публикация релиза DeskPulse V.1

## Публичный релиз

Репозиторий проекта: <https://github.com/DeskHunt/DeskPulse>  
Релиз: **DeskPulse V.1**, тег **`v1.0.0`**  
Страница: <https://github.com/DeskHunt/DeskPulse/releases/tag/v1.0.0>

Новый релиз публикуется только после отдельного подтверждения пользователя.
Предыдущие релизы и относящиеся к ним релизные теги удаляются также только
после отдельного подтверждения. История Git, исходный код, ветка `main`,
лицензии и уведомления об авторских правах не удаляются и не переписываются.

## Файлы релиза

В разделе **Assets** релиза `v1.0.0` публикуются:

- **`DeskPulse.exe`** — готовая автономная программа для Windows x64;
- **`DeskPulse_Setup.exe`** — необязательный установщик Inno Setup;
- **`DeskPulse-V1-Source.zip`** — архив исходного кода, ресурсов, установщика,
  скриптов сборки и документации;
- **`SHA256SUMS.txt`** — контрольные суммы SHA-256 всех перечисленных файлов
  релиза.

`DeskPulse.exe` — основной файл для пользователя. `DeskPulse_Setup.exe`
собирается из `installer\DeskPulse.iss` и необязателен для портативного
запуска.

### Локальные файлы

В папке `release\`:

- `DeskPulse-V.1\` — распакованный портативный комплект с `DeskPulse.exe`,
  документацией и `SHA256SUMS.txt` для файлов комплекта;
- `DeskPulse-V1-Source.zip` — архив исходного кода;
- `DeskPulse_Setup.exe` — необязательный установщик;
- `SHA256SUMS.txt` — контрольные суммы опубликованных файлов релиза;
- `DeskPulse-V.1-Release-notes.md` — описание релиза для GitHub Releases.

Состав `DeskPulse-V1-Source.zip` (корневая папка `DeskPulse-V1-Source/`):

- `src\` — полный исходный код;
- `resources\` — иконки, ресурсы, `DeskPulse.ico`, шаблоны `.rc.in` и
  `DeskPulseVersion.h.in`;
- `installer\` — скрипт Inno Setup и изображения мастера;
- `docs\` — `MEDIA-COMPATIBILITY.md`, `PUBLISHING.md`;
- `.github\` — необязательные CI-workflow;
- `CMakeLists.txt`, `build_cmd.bat`, `build_installer.bat`, `.gitignore`;
- `README.md`, `INSTALL.md`, `CHANGELOG.md`, `LICENSE`,
  `THIRD-PARTY-NOTICES.txt`.

В архив не входят `build`, `dist`, `release`, `.git`, временные и отладочные
файлы, вспомогательные Python-скрипты и скриншоты.

Состав `DeskPulse-V.1\`:

- `DeskPulse.exe` — автономный одиночный файл (статически слинкованная среда
  выполнения MSVC, встроенные иконки сервисов, версия файла `1.0.0.0`);
- `README.md`, `INSTALL.md`, `CHANGELOG.md`, `LICENSE`,
  `THIRD-PARTY-NOTICES.txt`;
- `docs\MEDIA-COMPATIBILITY.md`, `docs\PUBLISHING.md`;
- `Source\` — исходный код и материалы для сборки;
- `SHA256SUMS.txt` — контрольные суммы всех файлов комплекта (кроме самого
  файла сумм).

### Формат SHA256SUMS.txt

Файл `SHA256SUMS.txt` в корне релиза содержит по одной строке на каждый
опубликованный файл в формате:

```
<SHA-256 заглавными буквами>  <имя файла>
```

Проверка на Windows:

```bat
certutil -hashfile DeskPulse.exe SHA256
```

Проверка в PowerShell:

```powershell
Get-FileHash -Algorithm SHA256 .\DeskPulse.exe
```

## Публикация на GitHub

Команды выполняются только после подтверждения пользователя.

Создание релиза (если он ещё не создан):

```bat
gh release create v1.0.0 ^
  release\DeskPulse-V.1\DeskPulse.exe ^
  release\DeskPulse_Setup.exe ^
  release\DeskPulse-V1-Source.zip ^
  release\SHA256SUMS.txt ^
  --repo DeskHunt/DeskPulse --title "DeskPulse V.1" ^
  --notes-file release\DeskPulse-V.1-Release-notes.md --latest
```

Обновление файлов и описания уже созданного релиза `v1.0.0`:

```bat
gh release upload v1.0.0 ^
  release\DeskPulse-V.1\DeskPulse.exe ^
  release\DeskPulse_Setup.exe ^
  release\DeskPulse-V1-Source.zip ^
  release\SHA256SUMS.txt ^
  --repo DeskHunt/DeskPulse --clobber

gh release edit v1.0.0 --repo DeskHunt/DeskPulse ^
  --title "DeskPulse V.1" ^
  --notes-file release\DeskPulse-V.1-Release-notes.md
```

Проверка опубликованного релиза:

```bat
gh release view v1.0.0 --repo DeskHunt/DeskPulse
gh release download v1.0.0 --repo DeskHunt/DeskPulse --dir verify --clobber
```

Контрольные суммы скачанных файлов должны совпадать с локальными и с
опубликованным `SHA256SUMS.txt`; файл `DeskPulse.exe` должен скачиваться по
публичной ссылке без авторизации.

## Шаблон описания релиза

Описание релиза должно содержать:

- краткое описание DeskPulse;
- основные возможности и список восьми сцен;
- системные требования (Windows 10 x64 1809 / 17763+ или Windows 11 x64;
  без администратора, Visual C++ Redistributable и DLL);
- инструкцию скачивания и запуска;
- список файлов в Assets и контрольные суммы SHA-256;
- ссылки на `README.md`, `INSTALL.md` и `docs/MEDIA-COMPATIBILITY.md`.

Готовый текст хранится в `release\DeskPulse-V.1-Release-notes.md`.

## Сборка вручную

Требования: Visual Studio 2022/2026 (MSVC x64 + CMake); Inno Setup 6.7+
нужен только для необязательного установщика.

```bat
build_cmd.bat                         :: build\Release\DeskPulse.exe (статический CRT)
build_installer.bat                   :: dist\DeskPulse.exe + SHA-256
build_installer.bat --with-installer  :: + dist\DeskPulse_Setup.exe
```

`build_installer.bat`:

1. запускает `build_cmd.bat`;
2. читает версию из `project(DeskPulse VERSION ...)` в `CMakeLists.txt`;
3. собирает `build\installer-stage` из трёх файлов: `DeskPulse.exe`,
   `LICENSE.txt`, `THIRD-PARTY-NOTICES.txt` (DLL CRT не нужны);
4. копирует одиночный `DeskPulse.exe` в `dist\DeskPulse.exe` и печатает
   SHA-256;
5. по умолчанию пропускает установщик; с `--with-installer` дополнительно
   компилирует `installer\DeskPulse.iss` в `dist\DeskPulse_Setup.exe`.

Версия и отображаемое имя задаются в одном месте:

- `CMakeLists.txt`: `project(DeskPulse VERSION 1.0.0)` и
  `DESKPULSE_RELEASE_NAME "V.1"`;
- `resources\DeskPulse.rc.in`: `FILEVERSION` / `PRODUCTVERSION` и строки
  версии ресурса EXE;
- `resources\DeskPulseVersion.h.in` → `build\DeskPulseVersion.h`: макросы
  `DESKPULSE_RELEASE_NAME` и `DESKPULSE_VERSION_STRING` для интерфейса
  настроек;
- `installer\DeskPulse.iss`: `AppVersion=1.0.0`, `AppVerName=DeskPulse V.1`.

## Проверка перед публикацией

- В ветке `main` присутствуют все необходимые файлы: исходный код, ресурсы,
  `CMakeLists.txt`, скрипты сборки, файлы установщика, документация,
  `LICENSE` и `THIRD-PARTY-NOTICES.txt`; временные файлы и сборки не
  загружаются.
- `dist\DeskPulse.exe` запускается из пустой папки без DLL и исходников;
  `dumpbin /dependents` не содержит `VCRUNTIME140*`, `MSVCP140*`, `ucrtbase`.
- Версия EXE: FileVersion `1.0.0.0`, ProductVersion `1.0.0`; иконка DeskPulse
  и встроенные RCDATA-иконки сервисов присутствуют.
- `DeskPulse_Setup.exe` собран из `installer\DeskPulse.iss`, имеет версию
  `1.0.0.0` / ProductVersion `1.0.0`.
- Окно настроек: 10 вкладок («Основное», «Сцены», Watch, Volume, System
  Monitor, Bluetooth, Calendar / Weather, DeskTimer, Files, Clipboard);
  на «Основном» — все шесть блоков; «Информация о программе» показывает
  `DeskPulse V.1` и `Версия 1.0.0`; при уменьшении высоты окна работает
  прокрутка, шапка и нижние кнопки не перекрываются.
- Сцены: включение/отключение синхронизируется со списком «Сцены и порядок»;
  отключённые сцены исчезают из списка и пропускаются при переключении, их
  настройки и данные сохраняются; повторное включение возвращает сцену на
  сохранённое место.
- Порядок сцен меняется перетаскиванием и стрелками, сохраняется после
  перезапуска; Files и Clipboard перемещаются независимо; кнопка «Сбросить
  порядок» возвращает базовую последовательность.
- Volume: клик по шкале и перетаскивание работают мышью без переключения
  сцены и смещения острова; Mute/Unmute и смена устройства работают;
  изменения с клавиатуры, мультимедийных клавиш и системных средств
  отражаются в сцене. Проверены 100% масштаб и обычная раскладка; дробные DPI
  (125/150/200%) и нестандартные разрешения требуют отдельной проверки.
- Calendar / Weather: одна сцена, нажатие на карточку переключает погоду и
  календарь; настройки города, времени, Фаренгейта и анимации сохраняются.
- Files и Clipboard: независимое отключение; отключение Clipboard не удаляет
  `history.bin` и записи; после включения история восстанавливается.
- Миграция: на существующем `config.ini` создаётся `config.ini.pre-v1.backup`
  (совпадает с исходным файлом), добавляется Watch, Calendar и Weather
  объединяются, старый `Modules.TabOrder` приводится к каноническому виду из
  восьми токенов, `Scene.Last` нормализуется, старые пользовательские ключи и
  данные сохраняются; повторный запуск не перезаписывает изменения
  пользователя и резервную копию. При ошибке сохранения конфигурация
  восстанавливается из резервной копии.
- `SHA256SUMS.txt` релиза соответствует скачанным из GitHub файлам; в релизе
  нет старых сборок; `DeskPulse.exe` скачивается без авторизации.
- Известные ограничения проверки перечислены в отчёте о тестировании и
  `docs\MEDIA-COMPATIBILITY.md` (в частности, полный прогон модулей и
  дробные DPI в V.1 не повторялись).
