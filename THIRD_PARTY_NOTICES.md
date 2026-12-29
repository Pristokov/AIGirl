# Уведомления о сторонних компонентах / Third-Party Notices

**Проект / Project:** AIGirl  
**Автор / Author:** Егор Пристоков/Pristokov, 2026  
**Лицензия исходного кода AIGirl / AIGirl Source License:** GNU General Public License v3.0 ([LICENSE](LICENSE))

---

## 1. Анализ совместимости лицензий / License Compatibility Summary

**RU:** Все сторонние библиотеки, используемые при сборке и в поставляемых бинарных пакетах AIGirl (Linux и Windows), проанализированы на совместимость с **GNU GPL v3.0**. Несовместимых программных зависимостей не обнаружено. Компоненты под лицензиями **LGPL v3.0** (Qt6, LayerShellQt) и **LGPL v2.1+** (GLib, libiconv, libintl, Graphite2) динамически линкуются с приложением.

**EN:** All third-party software libraries linked at build time or bundled in AIGirl binary releases (Linux and Windows) have been reviewed for compatibility with **GNU GPL v3.0**. No incompatible software dependencies were found. Components under **LGPL v3.0** (Qt6, LayerShellQt) and **LGPL v2.1+** (GLib, libiconv, libintl, Graphite2) are dynamically linked.

---

## 2. Прямые зависимости / Direct Software Dependencies

| Компонент / Component | Назначение / Purpose | Лицензия / License | Совместимость с GPL v3.0 / GPL v3.0 Compatible | Источник / Upstream |
|---|---|---|---|---|
| **Qt 6** (`Qt6Core`, `Qt6Gui`, `Qt6Widgets`, `Qt6Network`, `Qt6DBus`) | Кроссплатформенный GUI, окна, сеть, рендеринг / Cross-platform GUI, windowing, networking | **LGPL-3.0-only** OR **GPL-3.0-only** (The Qt Company Ltd.) | Да / Yes | https://www.qt.io/ |
| **LayerShellQt** (`LayerShellQt::Interface`, Linux) | Интеграция Wayland `wlr-layer-shell` / Wayland layer-shell integration | **LGPL-3.0-or-later** (KDE Community) | Да / Yes | https://invent.kde.org/plasma/layer-shell-qt |
| **nlohmann/json** | Парсинг и сериализация JSON / Header-only JSON library | **MIT** (Copyright © Niels Lohmann) | Да / Yes | https://github.com/nlohmann/json |
| **SQLite 3** (`libsqlite3`) | Чтение локальных БД сессий (read-only) / Read-only local session DB access | **Public Domain** (SQLite Authors) | Да / Yes | https://www.sqlite.org/copyright.html |
| **Zstandard (`libzstd`)** | Распаковка сжатых логов сессий (динамическая загрузка) / Decompressing session logs (dynamically loaded) | **BSD-3-Clause** OR **GPL-2.0-only** (Meta Platforms, Inc. and affiliates) | Да / Yes (via BSD-3-Clause) | https://github.com/facebook/zstd |

---

## 3. Системные и опциональные зависимости Linux / Linux System & Optional Libraries

На Linux следующие системные библиотеки подключаются динамически из ОС пользователя (не поставляются внутри архива):

| Компонент / Component | Лицензия / License | Совместимость с GPL v3.0 |
|---|---|---|
| **wayland-client** | MIT | Да / Yes |
| **libxcb** (`xcb`, `xcb-randr`, `xcb-shape`) | MIT | Да / Yes |
| **libdbus-1** | AFL-2.1 OR GPL-2.0-or-later | Да / Yes (via GPL-2.0-or-later) |

---

## 4. Транзитивные библиотеки, включаемые в Windows-сборки / Bundled Runtime DLLs (Windows x64 Releases)

Windows-сборки (портативный архив и установщик NSIS) включают динамически подключаемые библиотеки (DLL) из среды MSYS2 Clang64, необходимые для работы Qt6 и SQLite3/Zstd:

| DLL / Компонент | Проект / Project | Лицензия / License | Совместимость с GPL v3.0 |
|---|---|---|---|
| `Qt6Core.dll`, `Qt6Gui.dll`, `Qt6Network.dll`, `Qt6Widgets.dll`, `plugins/*` | Qt 6 (The Qt Company Ltd.) | LGPL-3.0-only / GPL-3.0-only | Да / Yes |
| `libc++.dll` | LLVM `libc++` Runtime | Apache-2.0 WITH LLVM-exception | Да / Yes |
| `libsqlite3-0.dll` | SQLite 3 | Public Domain | Да / Yes |
| `libzstd.dll` | Zstandard | BSD-3-Clause / GPL-2.0-only | Да / Yes |
| `libb2-1.dll` | BLAKE2 (`libb2`) | CC0-1.0 (Public Domain) | Да / Yes |
| `libbrotlicommon.dll`, `libbrotlidec.dll` | Brotli | MIT | Да / Yes |
| `libbz2-1.dll` | bzip2 | bzip2-1.0.6 | Да / Yes |
| `libdouble-conversion.dll` | double-conversion | BSD-3-Clause | Да / Yes |
| `libfreetype-6.dll` | FreeType | FTL OR GPL-2.0-or-later | Да / Yes |
| `libglib-2.0-0.dll` | GLib | LGPL-2.1-or-later | Да / Yes |
| `libgraphite2.dll` | Graphite2 | LGPL-2.1-or-later / GPL-2.0-or-later / MPL-1.1 | Да / Yes |
| `libharfbuzz-0.dll` | HarfBuzz | MIT (Old MIT) | Да / Yes |
| `libiconv-2.dll` | GNU libiconv | LGPL-2.1-or-later | Да / Yes |
| `libintl-8.dll` | GNU gettext (`libintl`) | LGPL-2.1-or-later | Да / Yes |
| `libicudt79.dll`, `libicuin79.dll`, `libicuuc79.dll` | ICU (International Components for Unicode) | Unicode-3.0 (ICU License) | Да / Yes |
| `libjpeg-8.dll` | libjpeg-turbo | IJG / BSD-3-Clause / Zlib | Да / Yes |
| `libmd4c.dll` | MD4C | MIT | Да / Yes |
| `libpcre2-8-0.dll`, `libpcre2-16-0.dll` | PCRE2 | BSD-3-Clause | Да / Yes |
| `libpng16-16.dll` | libpng | libpng-2.0 | Да / Yes |
| `libz-1.dll`, `zlib1.dll` | zlib | Zlib | Да / Yes |

### Инструмент упаковки Windows / Windows Installer Tooling
- **NSIS (Nullsoft Scriptable Install System)** — используется для сборки установщика `Setup.exe` (`scripts/aigirl-windows.nsi`). Лицензия NSIS: **Zlib / libpng License** (отдельные плагины под Zlib / bzip2 / CPL; сгенерированный установщик распространяется на условиях Zlib).

### Примечание по соблюдению LGPL / LGPL Compliance Note
**RU:** Библиотеки Qt6 и другие компоненты под LGPL v3.0 / LGPL v2.1+ в Windows-сборках поставляются в виде отдельных динамических библиотек (`.dll`), которые пользователь может свободно заменить совместимой версией. Исходные коды соответствующих библиотек доступны на официальных страницах проектов и в репозиториях пакетов MSYS2 (`https://packages.msys2.org/`).  
**EN:** Qt6 and other LGPL v3.0 / LGPL v2.1+ libraries in Windows distributions are provided as separate dynamically linked shared libraries (`.dll`) that users may replace with compatible builds. Corresponding upstream source code is available from each project's official site and MSYS2 package repositories (`https://packages.msys2.org/`).

---

## 5. Сторонние иконки, логотипы и товарные знаки / Third-Party Icons, Logos & Trademarks

**RU:** Следующие файлы в каталоге `assets/model-icon/` содержат логотипы или узнаваемые обозначения сторонних продуктов и **НЕ принадлежат автору AIGirl** и **НЕ распространяются** под лицензиями GNU GPL v3.0 или CC BY-NC-SA 4.0:
- `assets/model-icon/chatgpt.png`, `assets/model-icon/codex.png` — принадлежат OpenAI, L.L.C. / соответствующим правообладателям.
- `assets/model-icon/gemini.png`, `assets/model-icon/antigravity.png` — принадлежат Google LLC / Google DeepMind.
- `assets/model-icon/claude.png`, `assets/model-icon/claudecode.png` — принадлежат Anthropic, PBC.
- `assets/model-icon/deepseek.png`, `assets/model-icon/deepseekharness.png` — принадлежат DeepSeek.

Эти иконки используются исключительно для визуального обозначения поддерживаемых ИИ-инструментов в интерфейсе. Все права на соответствующие названия, логотипы и товарные знаки принадлежат их законным правообладателям.

**EN:** The following files in `assets/model-icon/` depict logos or brand marks of third-party products and are **NOT owned by the author of AIGirl** and are **NOT licensed** under GNU GPL v3.0 or CC BY-NC-SA 4.0:
- `assets/model-icon/chatgpt.png`, `assets/model-icon/codex.png` — property of OpenAI, L.L.C. / respective owners.
- `assets/model-icon/gemini.png`, `assets/model-icon/antigravity.png` — property of Google LLC / Google DeepMind.
- `assets/model-icon/claude.png`, `assets/model-icon/claudecode.png` — property of Anthropic, PBC.
- `assets/model-icon/deepseek.png`, `assets/model-icon/deepseekharness.png` — property of DeepSeek.

These icons are used solely for nominative identification of supported AI tools within the UI. All rights to these names, logos, and trademarks remain with their respective owners.
