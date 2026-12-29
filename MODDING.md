# Правила создания и распространения модификаций (модов) / Modding Policy

**Проект / Project:** AIGirl  
**Автор / Author:** Егор Пристоков/Pristokov, 2026

---

## Русская версия

### 1. Приветствуются пользовательские модификации

Сообщество может свободно создавать и распространять пользовательские скины, персонажей, анимации, звуковые наборы, цветовые палитры, темы, наборы фраз и модификации кода для **AIGirl**.

> *Примечание:* Настоящий документ определяет только правовые и лицензионные правила для модов. Встроенная система установки/загрузки модов в текущей версии не гарантируется и не является частью этих правил.

### 2. Три категории модификаций и их лицензии

Чтобы избежать юридической путаницы, лицензионные требования зависят от того, на чём основана ваша модификация:

| Категория | Что к ней относится | Применимая лицензия |
|---|---|---|
| **1. Независимые пользовательские ресурсы** | Полностью оригинальные персонажи, спрайты, иллюстрации, анимации, звуки, цветовые палитры или тексты, созданные вами с нуля (без заимствования оригинальных ресурсов AIGirl и без включения GPL-кода AIGirl). | **Любая лицензия на выбор автора мода** (включая MIT, CC0, CC BY, проприетарную или коммерческую). |
| **2. Производные работы на основе оригинальных ресурсов AIGirl** | Редактирование, перекраска, дорисовка, ремиксы, новые кадры анимаций и скины, основанные на оригинальных спрайтах, звуках или графике AIGirl. | **CC BY-NC-SA 4.0** (см. [ASSETS_LICENSE.md](ASSETS_LICENSE.md)): обязательное указание авторства, некоммерческое распространение, сохранение той же лицензии (или отдельное коммерческое разрешение от правообладателя). |
| **3. Модификации и форки исходного кода AIGirl** | Изменения в C++/Qt6-коде, скриптах сборки, патчах, а также компилируемые форки и модифицированные сборки приложения. | **GNU GPL v3.0** (см. [LICENSE](LICENSE)): при распространении бинарных или изменённых версий необходимо предоставлять исходный код на условиях GNU GPL v3.0. |

### 3. Рекомендации авторам модов

- **Указывайте лицензию явно:** добавляйте файл `LICENSE` в архив или репозиторий вашего мода, чтобы пользователи понимали, на каких условиях можно использовать ваши материалы.
- **Уважайте права третьих лиц:** не включайте в моды сторонние логотипы, арты, музыку или иные материалы без разрешения их правообладателей.
- **Соблюдайте правила бренда:** при публикации неофициальных модов или сборок указывайте совместимость честно (например, *«Скин для AIGirl»*) и не выдавайте их за официальный контент или официальные релизы (см. [TRADEMARKS.md](TRADEMARKS.md)).
- **Комбинированные пакеты:** если ваш мод содержит одновременно независимые ассеты и код-патч для AIGirl, допускается чётко разделить их лицензии (например, патч кода под GNU GPL v3.0, а ваши оригинальные изображения под выбранной вами лицензией).

---

## English Version

### 1. Community Modifications Welcome

Community members are welcome to create and share custom skins, characters, animations, sound packs, color palettes, themes, quote packs, and code modifications for **AIGirl**.

> *Note:* This document defines licensing and legal guidelines for user modifications only. It does not imply or introduce a built-in mod loader.

### 2. Three Categories of Modifications & Applicable Licenses

Licensing obligations depend strictly on what your modification is based on:

| Category | Examples | Applicable License |
|---|---|---|
| **1. Independent User-Created Resources** | Brand-new original characters, sprites, artwork, animations, sounds, palettes, or quote packs created independently from scratch (without deriving from AIGirl's original assets or incorporating AIGirl's GPL code). | **Any license chosen by the mod author** (including MIT, CC0, CC BY, proprietary, or commercial terms). |
| **2. Derivative Works of Original AIGirl Assets** | Edits, recolors, remixes, extra animation frames, or skins derived from AIGirl's original sprites, sounds, or visual assets. | **CC BY-NC-SA 4.0** (see [ASSETS_LICENSE.md](ASSETS_LICENSE.md)): attribution required, non-commercial distribution, ShareAlike (unless separate commercial permission is granted by the copyright holder). |
| **3. Modifications & Forks of AIGirl Source Code** | Patches, code modifications, plugins compiled against AIGirl internals, or forked builds of the application. | **GNU GPL v3.0** (see [LICENSE](LICENSE)): redistributed modified or compiled builds must provide corresponding source code under GNU GPL v3.0. |

### 3. Guidelines for Mod Authors

- **State your license clearly:** include a `LICENSE` file in your mod archive or repository so users know how they may use and redistribute your work.
- **Respect third-party rights:** do not bundle copyrighted third-party art, logos, or audio without proper permission or license.
- **Follow the trademark policy:** describe compatibility truthfully (e.g., *"Character pack for AIGirl"*) and do not present unofficial mods or builds as official AIGirl content or releases (see [TRADEMARKS.md](TRADEMARKS.md)).
- **Combined distributions:** if a release contains both independent original artwork and GPL code changes, you may license them separately as long as the boundary is clearly documented (e.g., code modifications under GNU GPL v3.0 and independent artwork under your chosen license).
