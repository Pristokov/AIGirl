#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR=$(cd -- "$(dirname -- "$(readlink -f -- "$0")")" && pwd)
if [ -x "$SCRIPT_DIR/bin/ai-girl" ]; then
    RELEASE_DIR="$SCRIPT_DIR"
elif [ -x "$SCRIPT_DIR/../bin/ai-girl" ]; then
    RELEASE_DIR=$(cd -- "$SCRIPT_DIR/.." && pwd)
else
    RELEASE_DIR="$SCRIPT_DIR"
fi

DATA_HOME="${XDG_DATA_HOME:-$HOME/.local/share}"
CACHE_HOME="${XDG_CACHE_HOME:-$HOME/.cache}"
CONFIG_HOME="${XDG_CONFIG_HOME:-$HOME/.config}"

PREFIX="$DATA_HOME/ai-girl"
PREFIX_EXPLICIT=0
BIN_DIR="$HOME/.local/bin"
APPS_DIR="$DATA_HOME/applications"
ICON_ROOT="$DATA_HOME/icons"
HICOLOR="$ICON_ROOT/hicolor"
PIXMAPS_DIR="$DATA_HOME/pixmaps"

PORTABLE=0
WITH_AUTOSTART=0
UPDATE_MODE=0
NO_RESTART=0
FORCE_RELAUNCH=0
RELAUNCH_WELCOME=0
LAUNCHERS="all"
AUTO_YES=0
SKIP_DEPS=0
CHECK_DEPS_ONLY=0
NO_INSTALL_DEPS=0
MODIFY_PATH=1

usage() {
    cat <<'EOF'
Установка и обновление AIGirl (Linux) с интеграцией Rofi, Wofi и Fuzzel

Использование:
  ./install.sh [ПАРАМЕТРЫ]

Параметры:
  -u, --update                       Обновить ранее установленную версию (настройки сохраняются)
  --no-restart                       Не перезапускать ai-girl после обновления
  --launcher <all|rofi|wofi|fuzzel>  Настроить интеграцию для выбранного лаунчера (по умолчанию: all)
  --rofi                             То же, что --launcher rofi
  --wofi                             То же, что --launcher wofi
  --fuzzel                           То же, что --launcher fuzzel
  --prefix <ДИРЕКТОРИЯ>              Куда установить файлы (по умолчанию: ~/.local/share/ai-girl)
  --bin-dir <ДИРЕКТОРИЯ>             Куда поставить симлинки команд (по умолчанию: ~/.local/bin)
  --portable                         Не копировать файлы, привязать запуск прямо к текущей папке
  --with-autostart                   Включить фоновый автозапуск systemd (aigirl-monitor.service)
  -y, --yes                          Автоматически доустановить недостающие зависимости без подтверждения
  --check-deps                       Только определить дистрибутив и проверить зависимости (без установки)
  --no-install-deps                  Показать недостающие зависимости и команду, но не запускать пакетный менеджер
  --skip-deps                        Пропустить проверку зависимостей
  --no-path                          Не добавлять директорию команд в PATH автоматически
  -h, --help                         Показать эту справку
EOF
}

while [ $# -gt 0 ]; do
    case "$1" in
        -u|--update) UPDATE_MODE=1 ;;
        --no-restart) NO_RESTART=1 ;;
        --relaunch) FORCE_RELAUNCH=1 ;;
        --relaunch-welcome) FORCE_RELAUNCH=1; RELAUNCH_WELCOME=1 ;;
        --launcher)
            shift
            LAUNCHERS="${1:-}"
            ;;
        --rofi) LAUNCHERS="rofi" ;;
        --wofi) LAUNCHERS="wofi" ;;
        --fuzzel) LAUNCHERS="fuzzel" ;;
        --prefix)
            shift
            PREFIX="${1:-}"
            PREFIX_EXPLICIT=1
            ;;
        --bin-dir)
            shift
            BIN_DIR="${1:-}"
            ;;
        --portable) PORTABLE=1 ;;
        --with-autostart) WITH_AUTOSTART=1 ;;
        -y|--yes) AUTO_YES=1 ;;
        --check-deps) CHECK_DEPS_ONLY=1 ;;
        --no-install-deps) NO_INSTALL_DEPS=1 ;;
        --skip-deps) SKIP_DEPS=1 ;;
        --no-path) MODIFY_PATH=0 ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "Неизвестный параметр: $1" >&2
            usage >&2
            exit 1
            ;;
    esac
    shift
done

[ "$BIN_DIR" != "/" ] && BIN_DIR="${BIN_DIR%/}"
[ "$PREFIX" != "/" ] && PREFIX="${PREFIX%/}"

case "$LAUNCHERS" in
    all|rofi|wofi|fuzzel) ;;
    *)
        echo "Ошибка: --launcher должен быть all, rofi, wofi или fuzzel." >&2
        exit 1
        ;;
esac

if [ ! -x "$RELEASE_DIR/bin/ai-girl" ]; then
    echo "Ошибка: не найден бинарник $RELEASE_DIR/bin/ai-girl" >&2
    exit 1
fi

# __AIGIRL_INSTALL_DEPS__

if ! declare -F aigirl_ensure_runtime_deps >/dev/null 2>&1; then
    if [ -f "$SCRIPT_DIR/install-deps" ]; then
        # shellcheck source=install-deps
        source "$SCRIPT_DIR/install-deps"
    elif [ -f "$RELEASE_DIR/scripts/install-deps" ]; then
        # shellcheck source=install-deps
        source "$RELEASE_DIR/scripts/install-deps"
    fi
fi

if [ "$SKIP_DEPS" -eq 0 ] && declare -F aigirl_ensure_runtime_deps >/dev/null 2>&1; then
    aigirl_ensure_runtime_deps "$RELEASE_DIR/bin" "$LAUNCHERS" "$AUTO_YES" "$NO_INSTALL_DEPS" "$CHECK_DEPS_ONLY"
    if [ "$CHECK_DEPS_ONLY" -eq 1 ]; then
        exit 0
    fi
elif [ "$CHECK_DEPS_ONLY" -eq 1 ]; then
    echo "Ошибка: модуль проверки зависимостей install-deps не найден." >&2
    exit 1
fi

detect_version() {
    local root="$1"
    local bin="$root/bin/ai-girl"
    local ver=""

    if [ -f "$root/VERSION" ]; then
        ver=$(head -n1 "$root/VERSION" | tr -d '\r\n' || true)
    fi
    # IMPORTANT: never execute an existing/older binary to detect its version,
    # because older builds without --version would launch the GUI and hang install.sh.
    if [ -z "$ver" ] && [ -r "$bin" ] && command -v strings >/dev/null 2>&1; then
        ver=$(strings "$bin" 2>/dev/null | grep -m1 -E '^v[0-9]+\.[0-9]+([.-][A-Za-z0-9._-]+)?$' || true)
    fi
    if [ -z "$ver" ] && [ -r "$bin" ]; then
        ver=$(LC_ALL=C grep -a -o -E '(AIGirl |Версия приложения: )v[0-9]+\.[0-9]+([.-][A-Za-z0-9._-]+)?' "$bin" 2>/dev/null | head -n1 | awk '{print $NF}' || true)
    fi
    printf '%s' "${ver:-unknown}"
}

bin_fingerprint() {
    local root="$1"
    if ! command -v sha256sum >/dev/null 2>&1; then
        printf ''
        return 0
    fi
    local out="" f
    for f in ai-girl aigirl-monitor aigirl-codex; do
        if [ -f "$root/bin/$f" ]; then
            out+="$(sha256sum "$root/bin/$f" | awk '{print $1}'):"
        fi
    done
    printf '%s' "$out"
}

detect_existing_install() {
    if [ "$PREFIX_EXPLICIT" -eq 0 ] && [ -L "$BIN_DIR/ai-girl" ]; then
        local target
        target=$(readlink -f -- "$BIN_DIR/ai-girl" 2>/dev/null || true)
        if [ -n "$target" ] && [ -x "$target" ]; then
            local cand_bin_dir cand_root
            cand_bin_dir=$(dirname -- "$target")
            cand_root=$(dirname -- "$cand_bin_dir")
            if [ "$(basename -- "$cand_bin_dir")" = "bin" ] && [ -d "$cand_root" ]; then
                printf '%s' "$cand_root"
                return 0
            fi
        fi
    fi
    if [ -x "$PREFIX/bin/ai-girl" ]; then
        printf '%s' "$PREFIX"
        return 0
    fi
    return 1
}

EXISTING_DIR=$(detect_existing_install || true)
NEW_VERSION=$(detect_version "$RELEASE_DIR")
OLD_VERSION=""
IS_UPDATE=0
WAS_RUNNING=0
MONITOR_UNIT="$CONFIG_HOME/systemd/user/aigirl-monitor.service"
MONITOR_WAS_PRESENT=0
MONITOR_WAS_ACTIVE=0
MONITOR_WAS_ENABLED=0
MONITOR_STANDALONE_WAS_RUNNING=0

if [ -n "$EXISTING_DIR" ]; then
    IS_UPDATE=1
    OLD_VERSION=$(detect_version "$EXISTING_DIR")
    if [ "$PREFIX_EXPLICIT" -eq 0 ] && [ "$PORTABLE" -eq 0 ]; then
        PREFIX="$EXISTING_DIR"
    fi
    echo "==> Обнаружена установленная версия AIGirl: ${OLD_VERSION} (${EXISTING_DIR})"
    OLD_FP=$(bin_fingerprint "$EXISTING_DIR")
    NEW_FP=$(bin_fingerprint "$RELEASE_DIR")
    if [ "$OLD_VERSION" != "$NEW_VERSION" ]; then
        echo "==> Обновление: ${OLD_VERSION} -> ${NEW_VERSION}"
    elif [ -n "$OLD_FP" ] && [ -n "$NEW_FP" ] && [ "$OLD_FP" != "$NEW_FP" ]; then
        echo "==> Обнаружена обновлённая сборка ${NEW_VERSION} — выполняется обновление..."
    else
        echo "==> Версия ${NEW_VERSION} уже установлена — выполняется обновление файлов и интеграций..."
    fi
elif [ "$UPDATE_MODE" -eq 1 ]; then
    echo "  [i] Предыдущая установка не найдена — выполняется новая установка (${NEW_VERSION})."
fi

find_running_pids() {
    local proc_name="$1"
    if command -v pgrep >/dev/null 2>&1; then
        pgrep -u "$(id -u)" -x "$proc_name" 2>/dev/null || true
        return 0
    fi
    local comm_file pid comm
    for comm_file in /proc/[0-9]*/comm; do
        [ -r "$comm_file" ] && [ -O "$comm_file" ] || continue
        pid="${comm_file#/proc/}"
        pid="${pid%/comm}"
        [ "$pid" = "$$" ] && continue
        comm=$(cat "$comm_file" 2>/dev/null || true)
        if [ "$comm" = "$proc_name" ]; then
            printf '%s\n' "$pid"
        fi
    done
}

kill_pids_gracefully() {
    local proc_name="$1"
    local pids pid i
    pids=$(find_running_pids "$proc_name")
    [ -z "$pids" ] && return 0

    for pid in $pids; do
        kill -TERM "$pid" 2>/dev/null || true
    done
    for i in $(seq 1 20); do
        [ -z "$(find_running_pids "$proc_name")" ] && return 0
        sleep 0.1
    done

    pids=$(find_running_pids "$proc_name")
    for pid in $pids; do
        kill -KILL "$pid" 2>/dev/null || true
    done
    for i in $(seq 1 10); do
        [ -z "$(find_running_pids "$proc_name")" ] && return 0
        sleep 0.1
    done
    [ -z "$(find_running_pids "$proc_name")" ]
}

stop_existing_processes() {
    echo "==> Проверка запущенных процессов AIGirl..."

    # 1. Stop systemd monitor service first so it cannot respawn ai-girl mid-update.
    if [ -f "$MONITOR_UNIT" ]; then
        MONITOR_WAS_PRESENT=1
        if command -v systemctl >/dev/null 2>&1; then
            if systemctl --user is-active --quiet aigirl-monitor.service 2>/dev/null; then
                MONITOR_WAS_ACTIVE=1
                echo "  [i] Остановка службы aigirl-monitor.service..."
                systemctl --user stop aigirl-monitor.service >/dev/null 2>&1 || true
            fi
            if systemctl --user is-enabled --quiet aigirl-monitor.service 2>/dev/null; then
                MONITOR_WAS_ENABLED=1
            fi
        fi
    fi

    # 2. Stop any standalone aigirl-monitor process.
    local mon_pids
    mon_pids=$(find_running_pids "aigirl-monitor")
    if [ -n "$mon_pids" ]; then
        [ "$MONITOR_WAS_ACTIVE" -eq 0 ] && MONITOR_STANDALONE_WAS_RUNNING=1
        echo "  [i] Обнаружен запущенный aigirl-monitor (PID: $(printf '%s' "$mon_pids" | tr '\n' ' ')) — остановка..."
        kill_pids_gracefully "aigirl-monitor" || true
    fi

    # 3. Check if ai-girl itself is running; close cleanly before touching files.
    local running_pids
    running_pids=$(find_running_pids "ai-girl")
    if [ -n "$running_pids" ]; then
        WAS_RUNNING=1
        echo "  [i] Обнаружен запущенный ai-girl (PID: $(printf '%s' "$running_pids" | tr '\n' ' ')) — закрытие перед обновлением..."
        local quit_bin=""
        if [ -x "$RELEASE_DIR/bin/ai-girl" ]; then
            quit_bin="$RELEASE_DIR/bin/ai-girl"
        elif [ -n "$EXISTING_DIR" ] && [ -x "$EXISTING_DIR/bin/ai-girl" ]; then
            quit_bin="$EXISTING_DIR/bin/ai-girl"
        elif [ -x "$BIN_DIR/ai-girl" ]; then
            quit_bin="$BIN_DIR/ai-girl"
        fi
        if [ -n "$quit_bin" ]; then
            if command -v timeout >/dev/null 2>&1; then
                timeout 2 "$quit_bin" --quit >/dev/null 2>&1 || true
            else
                "$quit_bin" --quit >/dev/null 2>&1 || true
            fi
        fi
        local i
        for i in $(seq 1 30); do
            if [ -z "$(find_running_pids "ai-girl")" ]; then
                break
            fi
            sleep 0.1
        done
        if [ -n "$(find_running_pids "ai-girl")" ]; then
            if ! kill_pids_gracefully "ai-girl"; then
                echo "Ошибка: не удалось закрыть запущенный процесс ai-girl. Закройте его вручную и повторите установку." >&2
                exit 1
            fi
        fi
        echo "  [OK] Процесс ai-girl закрыт."
    else
        echo "  [OK] Активный процесс ai-girl не обнаружен."
    fi
}

install_payload_atomic() {
    local src_dir="$1"
    local dst_dir="$2"
    mkdir -p "$dst_dir"

    local stage_dir
    stage_dir=$(mktemp -d "$dst_dir/.aigirl-update-XXXXXX")
    cleanup_stage() {
        rm -rf "$stage_dir"
    }
    trap cleanup_stage EXIT

    local item
    for item in bin assets sounds sprites quotes.json icon.png VERSION README.md uninstall.sh; do
        if [ -e "$src_dir/$item" ]; then
            cp -a "$src_dir/$item" "$stage_dir/$item"
        fi
    done

    # When installing directly from the Build repo, copy helper launcher script if not inside bin/.
    if [ ! -e "$stage_dir/bin/aigirl-launcher" ] && [ -f "$src_dir/scripts/aigirl-launcher" ]; then
        mkdir -p "$stage_dir/bin"
        cp -f "$src_dir/scripts/aigirl-launcher" "$stage_dir/bin/aigirl-launcher"
    fi
    if [ ! -f "$stage_dir/VERSION" ] && [ "$NEW_VERSION" != "unknown" ]; then
        printf '%s\n' "$NEW_VERSION" > "$stage_dir/VERSION"
    fi

    if [ ! -x "$stage_dir/bin/ai-girl" ]; then
        echo "Ошибка: подготовленный пакет не содержит исполняемый bin/ai-girl." >&2
        exit 1
    fi
    for item in ai-girl aigirl-monitor aigirl-codex aigirl-launcher agy-wrapper codex-wrapper; do
        [ -f "$stage_dir/bin/$item" ] && chmod 0755 "$stage_dir/bin/$item"
    done
    [ -f "$stage_dir/uninstall.sh" ] && chmod 0755 "$stage_dir/uninstall.sh"

    # Replace items one by one using a local backup so an interrupted copy leaves the old install intact.
    local backup_dir
    backup_dir=$(mktemp -d "$dst_dir/.aigirl-backup-XXXXXX")
    local swapped=()
    for item in bin assets sounds sprites quotes.json icon.png VERSION README.md uninstall.sh; do
        if [ -e "$stage_dir/$item" ]; then
            if [ -e "$dst_dir/$item" ] || [ -L "$dst_dir/$item" ]; then
                mv -f "$dst_dir/$item" "$backup_dir/$item"
            fi
            if mv -f "$stage_dir/$item" "$dst_dir/$item"; then
                swapped+=("$item")
            else
                echo "Ошибка при замене $dst_dir/$item — выполняется откат..." >&2
                local prev
                for prev in "${swapped[@]+"${swapped[@]}"}"; do
                    rm -rf "$dst_dir/$prev"
                    if [ -e "$backup_dir/$prev" ] || [ -L "$backup_dir/$prev" ]; then
                        mv -f "$backup_dir/$prev" "$dst_dir/$prev"
                    fi
                done
                if [ -e "$backup_dir/$item" ] || [ -L "$backup_dir/$item" ]; then
                    mv -f "$backup_dir/$item" "$dst_dir/$item"
                fi
                rm -rf "$backup_dir"
                exit 1
            fi
        fi
    done
    rm -rf "$backup_dir" "$stage_dir"
    trap - EXIT
}

# Always stop any running ai-girl / aigirl-monitor before modifying binaries or desktop files.
stop_existing_processes

# On update, clear stale desktop entries first so GNOME Shell evicts cached app/icon state
# instead of observing a missing TryExec or partially overwritten icons mid-update.
if [ "$IS_UPDATE" -eq 1 ]; then
    rm -f "$APPS_DIR/aigirl.desktop" "$APPS_DIR/aigirl-actions.desktop" 2>/dev/null || true
fi

SRC_REAL=$(readlink -f -- "$RELEASE_DIR")
if [ "$PORTABLE" -eq 1 ]; then
    INSTALL_DIR="$RELEASE_DIR"
    echo "==> Портативный режим: файлы остаются в $INSTALL_DIR"
else
    INSTALL_DIR="$PREFIX"
    DST_REAL=$(readlink -f -- "$INSTALL_DIR" 2>/dev/null || printf '%s' "$INSTALL_DIR")
    if [ "$SRC_REAL" = "$DST_REAL" ]; then
        echo "==> Исходная и целевая директории совпадают ($INSTALL_DIR) — обновляются только ссылки и интеграции."
    else
        if [ "$IS_UPDATE" -eq 1 ]; then
            echo "==> Атомарное обновление файлов AIGirl в $INSTALL_DIR (настройки в $CONFIG_HOME/aigirl сохраняются)..."
        else
            echo "==> Установка файлов AIGirl в $INSTALL_DIR..."
        fi
        install_payload_atomic "$RELEASE_DIR" "$INSTALL_DIR"
    fi
fi

echo "==> Создание ссылок в $BIN_DIR (для rofi -show run / wofi --show run / CLI)..."
mkdir -p "$BIN_DIR"
ln -sfn "$INSTALL_DIR/bin/ai-girl" "$BIN_DIR/ai-girl"
[ -x "$INSTALL_DIR/bin/aigirl-monitor" ] && ln -sfn "$INSTALL_DIR/bin/aigirl-monitor" "$BIN_DIR/aigirl-monitor"
[ -x "$INSTALL_DIR/bin/aigirl-codex" ] && ln -sfn "$INSTALL_DIR/bin/aigirl-codex" "$BIN_DIR/aigirl-codex"
if [ -x "$INSTALL_DIR/bin/aigirl-launcher" ]; then
    ln -sfn "$INSTALL_DIR/bin/aigirl-launcher" "$BIN_DIR/aigirl-launcher"
elif [ -x "$INSTALL_DIR/scripts/aigirl-launcher" ]; then
    ln -sfn "$INSTALL_DIR/scripts/aigirl-launcher" "$BIN_DIR/aigirl-launcher"
fi

SRC_ICON="$INSTALL_DIR/assets/icon.png"
[ ! -f "$SRC_ICON" ] && SRC_ICON="$INSTALL_DIR/icon.png"

atomic_install_icon() {
    local src="$1"
    local dst="$2"
    local sz="${3:-}"
    local dst_dir
    dst_dir=$(dirname -- "$dst")
    mkdir -p "$dst_dir"
    local tmp="$dst_dir/.aigirl-icon-$$.png"
    if [ -n "$sz" ] && command -v magick >/dev/null 2>&1; then
        magick "$src" -resize "${sz}x${sz}" "$tmp" 2>/dev/null || cp -f "$src" "$tmp"
    elif [ -n "$sz" ] && command -v convert >/dev/null 2>&1; then
        convert "$src" -resize "${sz}x${sz}" "$tmp" 2>/dev/null || cp -f "$src" "$tmp"
    else
        cp -f "$src" "$tmp"
    fi
    chmod 0644 "$tmp" 2>/dev/null || true
    mv -f "$tmp" "$dst"
}

echo "==> Установка иконок (hicolor + pixmaps для GNOME, KDE, Rofi, Wofi и Fuzzel)..."
mkdir -p "$APPS_DIR" "$ICON_ROOT" "$PIXMAPS_DIR" "$HICOLOR"
if [ -f "$SRC_ICON" ]; then
    atomic_install_icon "$SRC_ICON" "$ICON_ROOT/aigirl.png"
    atomic_install_icon "$SRC_ICON" "$PIXMAPS_DIR/aigirl.png"
    atomic_install_icon "$SRC_ICON" "$PIXMAPS_DIR/ai-girl.png"
    for sz in 16 24 32 48 64 96 128 256 512; do
        dir="$HICOLOR/${sz}x${sz}/apps"
        atomic_install_icon "$SRC_ICON" "$dir/aigirl.png" "$sz"
        atomic_install_icon "$dir/aigirl.png" "$dir/ai-girl.png"
        touch "$dir" 2>/dev/null || true
    done
    # Refresh GTK3 & GTK4 icon caches (or remove stale cache without index.theme) and bump
    # directory mtimes so GNOME Shell immediately reloads the icon without requiring reinstall.
    if [ -f "$HICOLOR/index.theme" ]; then
        command -v gtk-update-icon-cache >/dev/null 2>&1 && gtk-update-icon-cache -f -t "$HICOLOR" >/dev/null 2>&1 || true
        command -v gtk4-update-icon-cache >/dev/null 2>&1 && gtk4-update-icon-cache -f -t "$HICOLOR" >/dev/null 2>&1 || true
    else
        rm -f "$HICOLOR/icon-theme.cache" 2>/dev/null || true
    fi
    touch "$HICOLOR" "$ICON_ROOT" "$PIXMAPS_DIR" 2>/dev/null || true
fi

# Format Exec safely: avoid quotes when path has no spaces (best compatibility with Fuzzel & Wofi).
EXEC_BIN="$INSTALL_DIR/bin/ai-girl"
format_exec() {
    local bin="$1"
    local args="$2"
    case "$bin" in
        *" "*|*"	"*|*"\""*|*"$"*|*"\`"*)
            local esc="${bin//\\/\\\\}"
            esc="${esc//\"/\\\"}"
            esc="${esc//\$/\\\$}"
            esc="${esc//\`/\\\`}"
            esc="${esc//%/%%}"
            printf '"%s"%s' "$esc" "${args:+ $args}"
            ;;
        *)
            local esc="${bin//%/%%}"
            printf '%s%s' "$esc" "${args:+ $args}"
            ;;
    esac
}

EXEC_WELCOME=$(format_exec "$EXEC_BIN" "--welcome")
EXEC_MASCOT=$(format_exec "$EXEC_BIN" "--no-welcome")
EXEC_TOGGLE=$(format_exec "$EXEC_BIN" "--toggle-panel")
EXEC_DEMO=$(format_exec "$EXEC_BIN" "--demo")
EXEC_QUIT=$(format_exec "$EXEC_BIN" "--quit")

echo "==> Установка desktop-файла ($APPS_DIR/aigirl.desktop)..."
TMP_DESKTOP="$APPS_DIR/.aigirl.desktop.tmp.$$"
cat > "$TMP_DESKTOP" <<DESKTOP
[Desktop Entry]
Version=1.0
Type=Application
Name=AIGirl
GenericName=ИИ-компаньон
Comment=Десктопный компаньон для Antigravity и Codex (Hyprland, Niri, Sway, KDE, GNOME)
Keywords=ai;assistant;companion;pet;mascot;codex;antigravity;gemini;компаньон;маскот;
Exec=${EXEC_WELCOME}
TryExec=${EXEC_BIN}
Path=${INSTALL_DIR}
Icon=aigirl
StartupWMClass=aigirl
Terminal=false
Categories=Utility;
Actions=ShowMascot;TogglePanel;Demo;Quit;

[Desktop Action ShowMascot]
Name=Запустить только маскота
Exec=${EXEC_MASCOT}

[Desktop Action TogglePanel]
Name=Переключить панель управления
Exec=${EXEC_TOGGLE}

[Desktop Action Demo]
Name=Запустить демонстрацию
Exec=${EXEC_DEMO}

[Desktop Action Quit]
Name=Закрыть AIGirl
Exec=${EXEC_QUIT}
DESKTOP
chmod 0644 "$TMP_DESKTOP" 2>/dev/null || true
mv -f "$TMP_DESKTOP" "$APPS_DIR/aigirl.desktop"

LAUNCHER_EXEC_TARGET="$INSTALL_DIR/bin/aigirl-launcher"
[ ! -x "$LAUNCHER_EXEC_TARGET" ] && LAUNCHER_EXEC_TARGET="$BIN_DIR/aigirl-launcher"
if [ -x "$LAUNCHER_EXEC_TARGET" ]; then
    EXEC_LAUNCHER=$(format_exec "$LAUNCHER_EXEC_TARGET" "")
    TMP_ACTIONS="$APPS_DIR/.aigirl-actions.desktop.tmp.$$"
    cat > "$TMP_ACTIONS" <<DESKTOP
[Desktop Entry]
Version=1.0
Type=Application
Name=AIGirl — Меню действий
GenericName=Быстрые действия AIGirl
Comment=Меню управления AIGirl через Rofi, Wofi или Fuzzel
Keywords=ai;aigirl;menu;rofi;wofi;fuzzel;действия;
Exec=${EXEC_LAUNCHER}
TryExec=${LAUNCHER_EXEC_TARGET}
Icon=aigirl
Terminal=false
Categories=Utility;
NoDisplay=true
DESKTOP
    chmod 0644 "$TMP_ACTIONS" 2>/dev/null || true
    mv -f "$TMP_ACTIONS" "$APPS_DIR/aigirl-actions.desktop"
fi

if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database "$APPS_DIR" >/dev/null 2>&1 || true
fi
touch "$APPS_DIR" 2>/dev/null || true

# Refresh launcher caches safely (without wiping user's Fuzzel MRU history).
want_launcher() {
    [ "$LAUNCHERS" = "all" ] || [ "$LAUNCHERS" = "$1" ]
}

if want_launcher "rofi"; then
    rm -f "$CACHE_HOME/rofi3.druncache" "$CACHE_HOME/rofi-3.druncache" 2>/dev/null || true
    if command -v rofi >/dev/null 2>&1; then
        echo "  [OK] Rofi обнаружен — AIGirl доступен через: rofi -show drun (или aigirl-launcher --rofi)"
    else
        echo "  [i]  Rofi: desktop-файл и иконки готовы (пакет rofi сейчас не установлен)"
    fi
fi

if want_launcher "wofi"; then
    rm -f "$CACHE_HOME/wofi-drun" 2>/dev/null || true
    if command -v wofi >/dev/null 2>&1; then
        echo "  [OK] Wofi обнаружен — AIGirl доступен через: wofi --show drun (или aigirl-launcher --wofi)"
    else
        echo "  [i]  Wofi: desktop-файл и иконки готовы (пакет wofi сейчас не установлен)"
    fi
fi

if want_launcher "fuzzel"; then
    if command -v fuzzel >/dev/null 2>&1; then
        echo "  [OK] Fuzzel обнаружен — AIGirl доступен сразу через: fuzzel (или aigirl-launcher --fuzzel)"
    else
        echo "  [i]  Fuzzel: desktop-файл и иконки готовы (пакет fuzzel сейчас не установлен)"
    fi
fi

if [ "$WITH_AUTOSTART" -eq 1 ] || [ "$MONITOR_WAS_PRESENT" -eq 1 ]; then
    echo "==> Обновление автозапуска systemd (aigirl-monitor.service)..."
    mkdir -p "$CONFIG_HOME/systemd/user"
    cat > "$MONITOR_UNIT" <<UNIT
[Unit]
Description=Start AIGirl when Antigravity or Codex IDE/CLI is running
After=graphical-session.target

[Service]
Type=simple
ExecStart=${INSTALL_DIR}/bin/aigirl-monitor
KillMode=process
Restart=on-failure
RestartSec=2

[Install]
WantedBy=default.target
UNIT
    if command -v systemctl >/dev/null 2>&1; then
        for key in WAYLAND_DISPLAY DISPLAY XDG_CURRENT_DESKTOP XDG_SESSION_DESKTOP HYPRLAND_INSTANCE_SIGNATURE NIRI_SOCKET SWAYSOCK; do
            if [ -n "${!key:-}" ]; then
                systemctl --user import-environment "$key" >/dev/null 2>&1 || true
            fi
        done
        systemctl --user daemon-reload >/dev/null 2>&1 || true
        if [ "$WITH_AUTOSTART" -eq 1 ]; then
            systemctl --user enable --now aigirl-monitor.service >/dev/null 2>&1 || true
        else
            [ "$MONITOR_WAS_ENABLED" -eq 1 ] && systemctl --user enable aigirl-monitor.service >/dev/null 2>&1 || true
            [ "$MONITOR_WAS_ACTIVE" -eq 1 ] && systemctl --user restart aigirl-monitor.service >/dev/null 2>&1 || true
        fi
    fi
fi

escape_dquote() {
    local s="$1"
    s="${s//\\/\\\\}"
    s="${s//\"/\\\"}"
    s="${s//\$/\\\$}"
    s="${s//\`/\\\`}"
    printf '%s' "$s"
}

format_path_expr() {
    local dir="$1"
    case "$dir" in
        "$HOME")
            printf '$HOME'
            ;;
        "$HOME/"*)
            local rel="${dir#"$HOME/"}"
            printf '$HOME/%s' "$(escape_dquote "$rel")"
            ;;
        *)
            escape_dquote "$dir"
            ;;
    esac
}

upsert_marked_block() {
    local file="$1"
    local start_marker="$2"
    local end_marker="$3"
    local block_body="$4"

    mkdir -p "$(dirname -- "$file")"
    if [ -f "$file" ] && grep -qF "$start_marker" "$file"; then
        local tmp
        tmp=$(mktemp)
        START_M="$start_marker" END_M="$end_marker" BLOCK="$block_body" awk '
            BEGIN { skip = 0; replaced = 0 }
            $0 == ENVIRON["START_M"] {
                if (!replaced) {
                    print ENVIRON["BLOCK"]
                    replaced = 1
                }
                skip = 1
                next
            }
            $0 == ENVIRON["END_M"] {
                skip = 0
                next
            }
            !skip { print }
        ' "$file" > "$tmp"
        cp -f "$tmp" "$file"
        rm -f "$tmp"
    else
        if [ -s "$file" ]; then
            printf '\n%s\n' "$block_body" >> "$file"
        else
            printf '%s\n' "$block_body" > "$file"
        fi
    fi
}

PATH_UPDATED_FILES=()
configure_path() {
    local target_dir="$1"
    local start_marker="# >>> AIGirl PATH >>>"
    local end_marker="# <<< AIGirl PATH <<<"
    local path_expr
    path_expr=$(format_path_expr "$target_dir")

    local posix_block
    posix_block=$(printf '%s\ncase ":$PATH:" in\n    *:"%s":*) ;;\n    *) export PATH="%s:$PATH" ;;\nesac\n%s' "$start_marker" "$path_expr" "$path_expr" "$end_marker")

    local fish_block
    fish_block=$(printf '%s\nif not contains -- "%s" $PATH\n    set -gx PATH "%s" $PATH\nend\n%s' "$start_marker" "$path_expr" "$path_expr" "$end_marker")

    local login_shell=""
    login_shell=$(basename -- "${SHELL:-}" 2>/dev/null || true)
    local touched=0

    if [ "$login_shell" = "bash" ] || [ -f "$HOME/.bashrc" ]; then
        upsert_marked_block "$HOME/.bashrc" "$start_marker" "$end_marker" "$posix_block"
        PATH_UPDATED_FILES+=("$HOME/.bashrc")
        touched=1
    fi
    if [ "$login_shell" = "zsh" ] || [ -f "$HOME/.zshrc" ]; then
        upsert_marked_block "$HOME/.zshrc" "$start_marker" "$end_marker" "$posix_block"
        PATH_UPDATED_FILES+=("$HOME/.zshrc")
        touched=1
    fi
    if [ "$login_shell" = "fish" ] || [ -f "$CONFIG_HOME/fish/config.fish" ]; then
        upsert_marked_block "$CONFIG_HOME/fish/config.fish" "$start_marker" "$end_marker" "$fish_block"
        PATH_UPDATED_FILES+=("$CONFIG_HOME/fish/config.fish")
        touched=1
    fi
    if [ "$touched" -eq 0 ]; then
        upsert_marked_block "$HOME/.profile" "$start_marker" "$end_marker" "$posix_block"
        PATH_UPDATED_FILES+=("$HOME/.profile")
    fi
}

echo "==> Проверка PATH..."
case ":$PATH:" in
    *":$BIN_DIR:"*)
        echo "  [OK] Директория $BIN_DIR уже добавлена в PATH."
        ;;
    *)
        if [ "$MODIFY_PATH" -eq 1 ]; then
            configure_path "$BIN_DIR"
            echo "  [OK] Директория $BIN_DIR добавлена в PATH:"
            for rc in "${PATH_UPDATED_FILES[@]+"${PATH_UPDATED_FILES[@]}"}"; do
                echo "       - $rc"
            done
            echo "  Чтобы команды заработали в текущем терминале, откройте новое окно или выполните:"
            CUR_SHELL=$(basename -- "${SHELL:-}" 2>/dev/null || true)
            SOURCE_RC="${PATH_UPDATED_FILES[0]:-}"
            case "$CUR_SHELL" in
                fish) [ -f "$CONFIG_HOME/fish/config.fish" ] && SOURCE_RC="$CONFIG_HOME/fish/config.fish" ;;
                zsh) [ -f "$HOME/.zshrc" ] && SOURCE_RC="$HOME/.zshrc" ;;
                bash) [ -f "$HOME/.bashrc" ] && SOURCE_RC="$HOME/.bashrc" ;;
            esac
            if [ -n "$SOURCE_RC" ]; then
                echo "       source \"$SOURCE_RC\""
            fi
        else
            PATH_HINT=$(format_path_expr "$BIN_DIR")
            echo "  [i] Автоматическое изменение PATH отключено (--no-path)."
            echo "      Добавьте вручную: export PATH=\"${PATH_HINT}:\$PATH\""
        fi
        ;;
esac

if { [ "$WAS_RUNNING" -eq 1 ] || [ "$FORCE_RELAUNCH" -eq 1 ]; } && [ "$NO_RESTART" -eq 0 ]; then
    if [ -n "${WAYLAND_DISPLAY:-}" ] || [ -n "${DISPLAY:-}" ]; then
        echo "==> Повторный запуск ai-girl..."
        RELAUNCH_BIN="$BIN_DIR/ai-girl"
        [ -x "$RELAUNCH_BIN" ] || RELAUNCH_BIN="$INSTALL_DIR/bin/ai-girl"
        RELAUNCH_ARGS=(--just-updated --welcome)
        if [ -d "${HOME:-}" ]; then
            cd -- "$HOME"
        fi
        if command -v setsid >/dev/null 2>&1; then
            setsid -f "$RELAUNCH_BIN" "${RELAUNCH_ARGS[@]}" </dev/null >/dev/null 2>&1 || \
                nohup "$RELAUNCH_BIN" "${RELAUNCH_ARGS[@]}" </dev/null >/dev/null 2>&1 &
        else
            nohup "$RELAUNCH_BIN" "${RELAUNCH_ARGS[@]}" </dev/null >/dev/null 2>&1 &
        fi
        sleep 0.6
    fi
fi

if [ "$MONITOR_STANDALONE_WAS_RUNNING" -eq 1 ] && [ "$WITH_AUTOSTART" -eq 0 ] && [ "$MONITOR_WAS_ACTIVE" -eq 0 ] && [ -x "$BIN_DIR/aigirl-monitor" ]; then
    echo "==> Повторный запуск aigirl-monitor..."
    nohup "$BIN_DIR/aigirl-monitor" </dev/null >/dev/null 2>&1 &
fi

echo ""
if [ "$IS_UPDATE" -eq 1 ]; then
    echo "Обновление AIGirl завершено (${OLD_VERSION} -> ${NEW_VERSION})."
    echo "  Настройки в $CONFIG_HOME/aigirl сохранены."
else
    echo "Установка AIGirl (${NEW_VERSION}) завершена."
fi
echo "  Директория: $INSTALL_DIR"
echo "  Команды:    $BIN_DIR/ai-girl, $BIN_DIR/aigirl-monitor, $BIN_DIR/aigirl-codex, $BIN_DIR/aigirl-launcher"
if [ -f "$INSTALL_DIR/uninstall.sh" ]; then
    echo "  Удаление:   $INSTALL_DIR/uninstall.sh"
fi
