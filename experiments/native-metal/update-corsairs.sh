#!/bin/bash
# Self-contained macOS updater for Corsairs Iddictive Remaster.
# Runs outside the .app bundle (typically launched in Terminal.app from the main menu),
# syncs the latest main branch + submodules from GitHub, ensures build inputs exist,
# builds and installs the updated engine/scripts into /Applications, verifies codesign,
# and relaunches the game. Player saves in ~/Library/Application Support/Iddictive Corsairs
# are never touched.
set -euo pipefail

REPO_URL="https://github.com/iddictive/Corsairs-Remaster.git"
INPUTS_URL="https://github.com/iddictive/Corsairs-Remaster/releases/download/experimental-metal/Corsairs-Metal-build-inputs.tar.gz"
INPUTS_SHA256="da54154935a894e84ca3a9d95248a2586605c5f417ec5965a1b3490cb5439a89"
DEFAULT_APP="/Applications/Corsairs Iddictive Remaster.app"
BUNDLE_ID="us.iddictive.corsairs"
MIN_FREE_KB=$((12 * 1024 * 1024))

WAIT_PID=""
APP_PATH="$DEFAULT_APP"
DRY_RUN=0

while [[ $# -gt 0 ]]; do
    case "$1" in
        --wait-pid)
            WAIT_PID="${2:-}"
            shift 2
            ;;
        --app)
            APP_PATH="${2:-}"
            shift 2
            ;;
        --dry-run)
            DRY_RUN=1
            shift
            ;;
        -h|--help)
            echo "Usage: update-corsairs.sh [--wait-pid PID] [--app PATH] [--dry-run]"
            exit 0
            ;;
        *)
            echo "Unknown argument: $1" >&2
            exit 2
            ;;
    esac
done

USER_DIR="$HOME/Library/Application Support/Iddictive Corsairs"
LOG_DIR="$USER_DIR/logs"
LOG_FILE="$LOG_DIR/updater.log"
mkdir -p "$LOG_DIR"

if [[ "$DRY_RUN" -eq 0 ]]; then
    exec > >(tee -a "$LOG_FILE") 2>&1
fi

pause_if_interactive() {
    if [[ -t 0 && "$DRY_RUN" -eq 0 ]]; then
        printf '\nНажмите Enter, чтобы закрыть это окно...'
        read -r _ || true
    fi
}

on_error() {
    local code=$?
    local line=${1:-?}
    echo ""
    echo "================================================================"
    echo "ОШИБКА обновления (код $code, строка $line)."
    echo "Лог сохранён: $LOG_FILE"
    echo "Ваши сохранения не затронуты."
    echo "================================================================"
    pause_if_interactive
    exit "$code"
}
trap 'on_error $LINENO' ERR

echo "================================================================"
echo "  Корсары: Iddictive Remaster — автообновление с GitHub"
echo "  $(date '+%Y-%m-%d %H:%M:%S')"
echo "================================================================"
echo ""

# 1. System checks and waiting for game exit
echo "[1/6] Проверка системы и закрытия игры..."

if [[ "$(uname -m)" != "arm64" ]]; then
    echo "Поддерживается только Apple Silicon (arm64)." >&2
    exit 1
fi

macos_major=$(sw_vers -productVersion | awk -F. '{print $1}')
if [[ -z "$macos_major" || "$macos_major" -lt 15 ]]; then
    echo "Требуется macOS 15 или новее (обнаружена $(sw_vers -productVersion))." >&2
    exit 1
fi

if [[ "$DRY_RUN" -eq 0 ]]; then
    wait_deadline=$(( $(date +%s) + 30 ))
    while true; do
        running=0
        if [[ -n "$WAIT_PID" ]] && kill -0 "$WAIT_PID" 2>/dev/null; then
            running=1
        fi
        if pgrep -x "metal-engine" >/dev/null 2>&1; then
            running=1
        fi
        if [[ "$running" -eq 0 ]]; then
            break
        fi
        if [[ "$(date +%s)" -ge "$wait_deadline" ]]; then
            echo "Игра всё ещё работает. Пожалуйста, закройте её (Cmd + Q) и нажмите Enter."
            if [[ -t 0 ]]; then
                read -r _ || true
                wait_deadline=$(( $(date +%s) + 30 ))
            else
                echo "Не удалось дождаться закрытия metal-engine." >&2
                exit 1
            fi
        else
            sleep 0.5
        fi
    done
fi

if [[ "$APP_PATH" != "$DEFAULT_APP" ]]; then
    echo "Внимание: установщик обновляет стандартный путь: $DEFAULT_APP"
    if [[ ! -d "$DEFAULT_APP" ]]; then
        echo "Переместите «Corsairs Iddictive Remaster.app» в папку /Applications и повторите обновление." >&2
        exit 1
    fi
    APP_PATH="$DEFAULT_APP"
fi

if [[ ! -f "$APP_PATH/Contents/Info.plist" ]]; then
    echo "Не найдено установленное приложение: $APP_PATH" >&2
    echo "Сначала распакуйте базовую сборку и перенесите её в /Applications." >&2
    exit 1
fi

found_bid=$(/usr/libexec/PlistBuddy -c "Print :CFBundleIdentifier" "$APP_PATH/Contents/Info.plist" 2>/dev/null || echo "")
if [[ "$found_bid" != "$BUNDLE_ID" ]]; then
    echo "Неожиданный CFBundleIdentifier ($found_bid) в $APP_PATH (ожидался $BUNDLE_ID)." >&2
    exit 1
fi

free_kb=$(df -Pk "$HOME" | awk 'NR==2 {print $4}')
if [[ -z "$free_kb" || "$free_kb" -lt "$MIN_FREE_KB" ]]; then
    free_gb=$(( ${free_kb:-0} / 1024 / 1024 ))
    echo "Недостаточно свободного места на диске: доступно ~${free_gb} ГБ, нужно минимум 12 ГБ." >&2
    exit 1
fi
echo "OK: Apple Silicon, macOS $(sw_vers -productVersion), приложение найдено."

# 2. Xcode Command Line Tools check
echo ""
echo "[2/6] Проверка инструментов сборки (Xcode Command Line Tools)..."

has_clt() {
    xcode-select -p >/dev/null 2>&1 \
        && xcrun --find clang++ >/dev/null 2>&1 \
        && xcrun --find git >/dev/null 2>&1 \
        && xcrun --find python3 >/dev/null 2>&1
}

if ! has_clt; then
    if [[ "$DRY_RUN" -eq 1 ]]; then
        echo "MISSING: Xcode Command Line Tools (запустите: xcode-select --install)" >&2
        exit 1
    fi
    echo "Не установлены Xcode Command Line Tools (нужны один раз для сборки движка; полный Xcode не требуется)."
    echo "Запускаю установщик Apple — нажмите «Установить» во всплывающем окне..."
    xcode-select --install 2>/dev/null || true
    while ! has_clt; do
        printf 'После завершения установки Apple Command Line Tools нажмите Enter для продолжения...'
        read -r _ || exit 1
    done
fi
echo "OK: $(xcode-select -p)"

# Choose repository workspace (avoid spaces in CMake/Ninja build paths).
REPO_DIR="$HOME/.cache/corsairs-remaster-updater/repo"
MANAGED_REPO=1
if [[ -d "$HOME/Corsairs-Remaster/.git" ]]; then
    existing_origin=$(git -C "$HOME/Corsairs-Remaster" remote get-url origin 2>/dev/null || echo "")
    if [[ "$existing_origin" =~ github\.com[:/]iddictive/Corsairs-Remaster(\.git)?$ ]]; then
        REPO_DIR="$HOME/Corsairs-Remaster"
        MANAGED_REPO=0
    fi
fi

if [[ "$DRY_RUN" -eq 1 ]]; then
    echo "DRY RUN OK: app=$APP_PATH repo=$REPO_DIR managed=$MANAGED_REPO"
    exit 0
fi

# 3. Clone or fast-forward repository + submodules
echo ""
echo "[3/6] Получение свежих исходников с GitHub ($REPO_DIR)..."

if [[ ! -d "$REPO_DIR/.git" ]]; then
    mkdir -p "$(dirname "$REPO_DIR")"
    rm -rf "$REPO_DIR"
    git clone --depth 1 --recurse-submodules "$REPO_URL" "$REPO_DIR"
else
    cd "$REPO_DIR"
    if [[ -n "$(git status --porcelain)" ]]; then
        echo "В репозитории $REPO_DIR есть несохранённые локальные изменения." >&2
        echo "Сохраните или откатите их вручную, либо удалите $REPO_DIR и запустите обновление снова." >&2
        exit 1
    fi
    if [[ "$MANAGED_REPO" -eq 1 ]]; then
        git fetch --depth 1 origin main
        git checkout -B main FETCH_HEAD
    else
        git fetch origin main
        if ! git merge-base --is-ancestor HEAD FETCH_HEAD 2>/dev/null; then
            echo "Локальная ветка в $REPO_DIR разошлась с origin/main; автоматический fast-forward остановлен." >&2
            exit 1
        fi
        git merge --ff-only FETCH_HEAD
    fi
    git submodule update --init --recursive
fi

cd "$REPO_DIR"
target_rev=$(git rev-parse --short HEAD)
echo "OK: исходники на коммите $target_rev"

# 4. Ensure pinned build inputs exist and verify integrity
echo ""
echo "[4/6] Проверка зависимостей сборки (Corsairs-Metal-build-inputs.tar.gz)..."

if [[ ! -f "$REPO_DIR/experiments/native-metal/inputs/manifest.json" ]]; then
    tmp_tar="$REPO_DIR/.build-inputs.tar.gz.part"
    rm -f "$tmp_tar"
    echo "Скачиваю архив зависимостей (~238 МБ, скачивается один раз)..."
    curl -fL --progress-bar -o "$tmp_tar" "$INPUTS_URL"
    actual_sha=$(shasum -a 256 "$tmp_tar" | awk '{print $1}')
    if [[ "$actual_sha" != "$INPUTS_SHA256" ]]; then
        rm -f "$tmp_tar"
        echo "Ошибка контрольной суммы build-inputs.tar.gz: получено $actual_sha, ожидалось $INPUTS_SHA256." >&2
        exit 1
    fi
    echo "Распаковываю зависимости..."
    tar -xzf "$tmp_tar" -C "$REPO_DIR/experiments/native-metal"
    rm -f "$tmp_tar"
fi

python3 "$REPO_DIR/tools/prepare_metal_inputs.py" --check

# 5. Build engine, stage resources, and update /Applications bundle transactionally
echo ""
echo "[5/6] Сборка движка и установка обновления в /Applications..."
echo "(При первой сборке может занять 2–5 минут; следующие обновления — 15–30 секунд.)"

"$REPO_DIR/experiments/native-metal/run.sh" --stage-only

# 6. Verify delivery, signature, clear quarantine, and relaunch
echo ""
echo "[6/6] Проверка целостности и запуск игры..."

python3 "$REPO_DIR/tools/sync_metal_gameplay.py" check
codesign --verify --deep --strict "$APP_PATH"
xattr -cr "$APP_PATH" 2>/dev/null || true

echo ""
echo "================================================================"
echo "  Готово! Установлено обновление (коммит $target_rev)."
echo "  Запускаю Corsairs Iddictive Remaster..."
echo "================================================================"

open -a "$APP_PATH"
sleep 2
exit 0
