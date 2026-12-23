#!/bin/bash
# Self-contained macOS updater for Corsairs Iddictive Remaster.
# Runs outside the .app bundle (launched in Terminal.app from the main menu),
# tracks live progress (including Ninja build progress) with clear user guidance,
# blocks accidental manual game launches via .updater-state.json while updating,
# syncs the latest main branch + submodules from GitHub, builds & signs /Applications,
# and automatically relaunches the game on completion.
set -Eeuo pipefail

REPO_URL="https://github.com/iddictive/Corsairs-Remaster.git"
INPUTS_URL="https://github.com/iddictive/Corsairs-Remaster/releases/download/experimental-metal/Corsairs-Metal-build-inputs.tar.gz"
INPUTS_SHA256="da54154935a894e84ca3a9d95248a2586605c5f417ec5965a1b3490cb5439a89"
DEFAULT_APP="/Applications/Corsairs Iddictive Remaster.app"
BUNDLE_ID="us.iddictive.corsairs"
MIN_FREE_KB=$((12 * 1024 * 1024))

WAIT_PID=""
APP_PATH="${CORSAIRS_INSTALLED_APP:-$DEFAULT_APP}"
EXPLICIT_APP=0
DRY_RUN=0

while [[ $# -gt 0 ]]; do
    case "$1" in
        --wait-pid)
            WAIT_PID="${2:-}"
            shift 2
            ;;
        --app)
            APP_PATH="${2:-}"
            EXPLICIT_APP=1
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

USER_DIR="${CORSAIRS_USER_DIR:-$HOME/Library/Application Support/Iddictive Corsairs}"
LOG_DIR="$USER_DIR/logs"
LOG_FILE="$LOG_DIR/updater.log"
STATE_FILE="$USER_DIR/.updater-state.json"
mkdir -p "$LOG_DIR"

IS_TTY=0
if [[ -t 1 ]]; then
    IS_TTY=1
fi

set_title() {
    if [[ "$IS_TTY" -eq 1 ]]; then
        printf '\033]0;%s\007' "$1"
    fi
}

write_state() {
    local step_label="$1"
    if [[ "$DRY_RUN" -eq 1 ]]; then
        return
    fi
    local escaped="${step_label//\"/\\\"}"
    local tmp="$STATE_FILE.tmp.$$"
    printf '{"pid": %d, "stage": "%s", "started_at": %d}\n' "$$" "$escaped" "$(date +%s)" > "$tmp"
    mv -f "$tmp" "$STATE_FILE"
    set_title "Корсары — обновление: $step_label"
}

MONITOR_PID=""
TMP_TAR=""
TMP_EXTRACT_DIR=""
ERROR_HANDLED=0
INSTALLED_SUMMARY="unknown"
TARGET_REV=""

cleanup() {
    if [[ -n "$MONITOR_PID" ]]; then
        kill "$MONITOR_PID" 2>/dev/null || true
        wait "$MONITOR_PID" 2>/dev/null || true
        MONITOR_PID=""
    fi
    if [[ -n "$TMP_TAR" ]]; then
        rm -f "$TMP_TAR" 2>/dev/null || true
        TMP_TAR=""
    fi
    if [[ -n "$TMP_EXTRACT_DIR" ]]; then
        rm -rf "$TMP_EXTRACT_DIR" 2>/dev/null || true
        TMP_EXTRACT_DIR=""
    fi
    if [[ "$DRY_RUN" -eq 0 ]]; then
        rm -f "$STATE_FILE" "$STATE_FILE.tmp.$$" 2>/dev/null || true
    fi
}

notify_macos() {
    local title="$1"
    local body="$2"
    if [[ "$DRY_RUN" -eq 0 ]]; then
        /usr/bin/osascript -e "display notification \"${body//\"/\\\"}\" with title \"${title//\"/\\\"}\"" >/dev/null 2>&1 || true
    fi
}

pause_if_interactive() {
    if [[ -t 0 && "$DRY_RUN" -eq 0 ]]; then
        printf '\nНажмите Enter, чтобы закрыть это окно...'
        read -r _ || true
    fi
}

log_msg() {
    echo "$*"
    if [[ "$DRY_RUN" -eq 0 ]]; then
        printf '[%s] %s\n' "$(date '+%H:%M:%S')" "$*" >> "$LOG_FILE"
    fi
}

fail_update() {
    local code="${1:-1}"
    local line="${2:-?}"
    local msg="${3:-Непредвиденная ошибка выполнения команды}"
    if [[ "$ERROR_HANDLED" -eq 1 ]]; then
        exit "$code"
    fi
    ERROR_HANDLED=1
    trap - ERR
    cleanup
    if [[ "$DRY_RUN" -eq 0 ]]; then
        printf '[%s] ERROR (code=%s, line=%s): %s\n' "$(date '+%H:%M:%S')" "$code" "$line" "$msg" >> "$LOG_FILE"
    fi
    set_title "Корсары — ошибка обновления"
    echo "" >&2
    echo "================================================================" >&2
    echo "  ОШИБКА обновления (код $code, строка $line):" >&2
    echo "  $msg" >&2
    if [[ -n "$INSTALLED_SUMMARY" && "$INSTALLED_SUMMARY" != "unknown" ]]; then
        if [[ -n "$TARGET_REV" ]]; then
            echo "  Версия: $INSTALLED_SUMMARY -> $TARGET_REV" >&2
        else
            echo "  Установленная версия: $INSTALLED_SUMMARY" >&2
        fi
    fi
    echo "  Ваши сохранения не затронуты." >&2
    echo "  Подробный лог: $LOG_FILE" >&2
    echo "================================================================" >&2
    if [[ "$DRY_RUN" -eq 0 && -f "$LOG_FILE" ]]; then
        echo "" >&2
        echo "Последние строки лога:" >&2
        tail -n 30 "$LOG_FILE" | sed 's/^/  | /' >&2
    fi
    notify_macos "Корсары: ошибка обновления" "Подробности в окне Терминала и в updater.log"
    pause_if_interactive
    exit "$code"
}

on_error() {
    local code=$?
    local line=${1:-?}
    fail_update "$code" "$line" "Команда завершилась с ненулевым кодом ($code)"
}

trap cleanup EXIT
trap 'on_error $LINENO' ERR

if [[ "$DRY_RUN" -eq 0 ]]; then
    {
        echo ""
        echo "=== Updater started $(date '+%Y-%m-%d %H:%M:%S') (pid=$$, macOS=$(sw_vers -productVersion 2>/dev/null || echo '?'), arch=$(uname -m)) ==="
    } >> "$LOG_FILE"
fi

echo "================================================================"
echo "  Корсары: Iddictive Remaster — автообновление с GitHub"
echo "================================================================"
echo ""
echo "  ВАЖНО:"
echo "  • НЕ закрывайте это окно до завершения обновления."
echo "  • НЕ запускайте игру вручную — она откроется сама."
echo "  • Ваши сохранения и настройки в безопасности."
echo ""
echo "================================================================"
echo ""

write_state "1/6 Проверка системы"

# 1. System checks and waiting for game exit
log_msg "[1/6] Проверка системы и закрытия игры..."

if [[ "$(uname -m)" != "arm64" ]]; then
    fail_update 1 "$LINENO" "Поддерживается только Apple Silicon (arm64)."
fi

macos_major=$(sw_vers -productVersion | awk -F. '{print $1}')
if [[ -z "$macos_major" || "$macos_major" -lt 15 ]]; then
    fail_update 1 "$LINENO" "Требуется macOS 15 или новее (обнаружена $(sw_vers -productVersion))."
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
            echo "  Игра всё ещё работает. Закройте её (Cmd + Q) и нажмите Enter."
            if [[ -t 0 ]]; then
                read -r _ || true
                wait_deadline=$(( $(date +%s) + 30 ))
            else
                fail_update 1 "$LINENO" "Не удалось дождаться закрытия metal-engine."
            fi
        else
            sleep 0.5
        fi
    done
fi

if [[ "$APP_PATH" == /Volumes/* ]]; then
    if [[ -d "$DEFAULT_APP" ]]; then
        log_msg "  Игра была открыта с подключённого DMG ($APP_PATH); обновляю установленную копию в $DEFAULT_APP."
        APP_PATH="$DEFAULT_APP"
    else
        fail_update 1 "$LINENO" "Игра запущена прямо из подключённого образа DMG ($APP_PATH). Перетащите «Corsairs Iddictive Remaster.app» в /Applications и запустите обновление оттуда."
    fi
elif [[ "$EXPLICIT_APP" -eq 0 && -z "${CORSAIRS_INSTALLED_APP:-}" && "$APP_PATH" != "$DEFAULT_APP" ]]; then
    APP_PATH="$DEFAULT_APP"
fi

if [[ ! -f "$APP_PATH/Contents/Info.plist" ]]; then
    fail_update 1 "$LINENO" "Не найдено установленное приложение: $APP_PATH. Перенесите «Corsairs Iddictive Remaster.app» в /Applications."
fi

found_bid=$(/usr/libexec/PlistBuddy -c "Print :CFBundleIdentifier" "$APP_PATH/Contents/Info.plist" 2>/dev/null || echo "")
if [[ "$found_bid" != "$BUNDLE_ID" ]]; then
    fail_update 1 "$LINENO" "Неожиданный CFBundleIdentifier ($found_bid) в $APP_PATH (ожидался $BUNDLE_ID)."
fi

if [[ ! -w "$APP_PATH/Contents/MacOS" || ! -w "$APP_PATH/Contents/Resources" ]]; then
    fail_update 1 "$LINENO" "Нет прав на запись в $APP_PATH. Проверьте права доступа или перенесите игру в /Applications."
fi

export CORSAIRS_INSTALLED_APP="$APP_PATH"

free_kb=$(df -Pk "$HOME" | awk 'NR==2 {print $4}')
if [[ -z "$free_kb" || "$free_kb" -lt "$MIN_FREE_KB" ]]; then
    free_gb=$(( ${free_kb:-0} / 1024 / 1024 ))
    fail_update 1 "$LINENO" "Недостаточно свободного места на диске: доступно ~${free_gb} ГБ, нужно минимум 12 ГБ."
fi

BUILD_INFO_JSON="$APP_PATH/Contents/Resources/build-info.json"
DELIVERY_RECEIPT="$APP_PATH/Contents/Resources/.delivery-state.json"
INSTALLED_SUMMARY=$(python3 - "$BUILD_INFO_JSON" "$DELIVERY_RECEIPT" <<'PYINFO' 2>/dev/null || echo "unreadable-build-info"
import json, os, sys

bi_path, rc_path = sys.argv[1], sys.argv[2]
has_receipt = os.path.isfile(rc_path)
if not os.path.isfile(bi_path):
    print(f"pre-build-info (receipt={'yes' if has_receipt else 'no'})")
    raise SystemExit(0)
try:
    info = json.loads(open(bi_path, "rb").read())
except Exception as exc:
    print(f"corrupt-build-info ({type(exc).__name__}, receipt={'yes' if has_receipt else 'no'})")
    raise SystemExit(0)
commit = str(info.get("git_commit", "")).strip().lower()[:7] or "unknown"
base = str(info.get("git_base", "")).strip().lower()[:7]
tree = str(info.get("git_tree", "")).strip().lower()[:7]
cdate = str(info.get("git_commit_date", "")).strip()
dirty = info.get("git_dirty", False)
parts = [f"commit={commit}"]
if base and base != commit:
    parts.append(f"base={base}")
if tree:
    parts.append(f"tree={tree}")
if dirty:
    parts.append("dirty=true")
if cdate:
    parts.append(f"date={cdate}")
print(" ".join(parts))
PYINFO
)

log_msg "  OK: Apple Silicon, macOS $(sw_vers -productVersion), приложение: $APP_PATH"
log_msg "  Установленная сборка: $INSTALLED_SUMMARY"

# 2. Xcode Command Line Tools check
echo ""
write_state "2/6 Проверка Xcode Command Line Tools"
log_msg "[2/6] Проверка инструментов сборки (Xcode Command Line Tools)..."

has_clt() {
    xcode-select -p >/dev/null 2>&1 \
        && xcrun --find clang++ >/dev/null 2>&1 \
        && xcrun clang++ --version >/dev/null 2>&1 \
        && xcrun --find git >/dev/null 2>&1 \
        && xcrun --find python3 >/dev/null 2>&1
}

if ! has_clt; then
    if [[ "$DRY_RUN" -eq 1 ]]; then
        fail_update 1 "$LINENO" "MISSING: Xcode Command Line Tools (запустите: xcode-select --install)"
    fi
    echo "  Нужны Xcode Command Line Tools (ставятся один раз; полный Xcode не нужен)."
    echo "  Открываю окно установки Apple — нажмите «Установить» и дождитесь окончания..."
    xcode-select --install 2>/dev/null || true
    while ! has_clt; do
        printf '  После завершения установки Apple Command Line Tools нажмите Enter...'
        read -r _ || fail_update 1 "$LINENO" "Ожидание установки Xcode Command Line Tools прервано."
    done
fi
log_msg "  OK: $(xcode-select -p)"

# Choose repository workspace (avoid spaces in CMake/Ninja build paths).
REPO_DIR="${CORSAIRS_UPDATER_REPO_DIR:-$HOME/.cache/corsairs-remaster-updater/repo}"
MANAGED_REPO=1
if [[ -z "${CORSAIRS_UPDATER_REPO_DIR:-}" && -d "$HOME/Corsairs-Remaster/.git" ]]; then
    existing_origin=$(git -C "$HOME/Corsairs-Remaster" remote get-url origin 2>/dev/null || echo "")
    if [[ "$existing_origin" =~ github\.com[:/]iddictive/Corsairs-Remaster(\.git)?$ ]]; then
        REPO_DIR="$HOME/Corsairs-Remaster"
        MANAGED_REPO=0
    fi
fi

if [[ "$DRY_RUN" -eq 1 ]]; then
    echo "DRY RUN OK: app=$APP_PATH installed=\"$INSTALLED_SUMMARY\" repo=$REPO_DIR managed=$MANAGED_REPO"
    exit 0
fi

# Fast preflight check against Contents/Resources/build-info.json before cloning anything
if [[ -f "$BUILD_INFO_JSON" ]]; then
    remote_main_sha=$(git ls-remote "$REPO_URL" refs/heads/main 2>/dev/null | awk 'NR==1 {print tolower($1)}' || true)
    if [[ "$remote_main_sha" =~ ^[0-9a-f]{40}$ ]]; then
        up_to_date_sha=$(python3 - "$BUILD_INFO_JSON" "$remote_main_sha" <<'PYCHECK' 2>/dev/null || true
import json, sys

info = json.loads(open(sys.argv[1], "rb").read())
remote_sha = sys.argv[2].strip().lower()
commit = str(info.get("git_commit", "")).strip().lower()
base = str(info.get("git_base", "")).strip().lower()
ancestors = {str(x).strip().lower() for x in info.get("ancestors", []) if x}
if commit:
    ancestors.add(commit)
if base:
    ancestors.add(base)
if remote_sha in ancestors:
    print((commit or remote_sha)[:7])
PYCHECK
)
        if [[ -n "$up_to_date_sha" ]]; then
            cleanup
            set_title "Корсары — версия актуальна ($up_to_date_sha)"
            log_msg "  Установлена актуальная версия ($up_to_date_sha) — обновление не требуется."
            if [[ -n "$WAIT_PID" ]]; then
                open -a "$APP_PATH"
            fi
            exit 0
        fi
    fi
fi

# 3. Clone or fast-forward repository + submodules
echo ""
write_state "3/6 Скачивание обновлений с GitHub"
log_msg "[3/6] Получение свежего кода с GitHub..."

sync_submodules() {
    if ! git submodule update --init --recursive --depth 1 2>&1 | tee -a "$LOG_FILE"; then
        log_msg "  Поверхностное обновление сабмодулей не удалось; догружаю полную историю сабмодулей..."
        git submodule sync --recursive >> "$LOG_FILE" 2>&1 || true
        git submodule update --init --recursive 2>&1 | tee -a "$LOG_FILE"
    fi
}

if [[ ! -d "$REPO_DIR/.git" ]]; then
    mkdir -p "$(dirname "$REPO_DIR")"
    rm -rf "$REPO_DIR"
    git clone --depth 1 --filter=blob:none --single-branch --recurse-submodules --shallow-submodules --progress "$REPO_URL" "$REPO_DIR" 2>&1 | tee -a "$LOG_FILE"
else
    cd "$REPO_DIR"
    if [[ "$MANAGED_REPO" -eq 1 ]]; then
        # Updater-owned cache workspace: self-heal any interrupted build/manifest state while retaining inputs/ and .cache/.
        git reset --hard -q >> "$LOG_FILE" 2>&1 || true
        git submodule foreach --recursive 'git reset --hard -q && git clean -fdq' >> "$LOG_FILE" 2>&1 || true
        git clean -fdq -e experiments/native-metal/inputs -e experiments/native-metal/.cache >> "$LOG_FILE" 2>&1 || true
        git fetch --depth 1 origin main 2>&1 | tee -a "$LOG_FILE"
        git checkout -B main FETCH_HEAD 2>&1 | tee -a "$LOG_FILE"
    else
        if [[ -n "$(git status --porcelain --ignore-submodules=untracked)" ]]; then
            fail_update 1 "$LINENO" "В репозитории $REPO_DIR есть несохранённые локальные изменения. Сохраните/откатите их или удалите $REPO_DIR."
        fi
        git fetch origin main 2>&1 | tee -a "$LOG_FILE"
        if ! git merge-base --is-ancestor HEAD FETCH_HEAD 2>/dev/null; then
            fail_update 1 "$LINENO" "Локальная ветка в $REPO_DIR разошлась с origin/main; автоматический fast-forward остановлен."
        fi
        git merge --ff-only FETCH_HEAD 2>&1 | tee -a "$LOG_FILE"
    fi
    sync_submodules
fi

cd "$REPO_DIR"
TARGET_REV=$(git rev-parse --short HEAD)
target_date=$(git show -s --format=%cI HEAD 2>/dev/null || echo "")
log_msg "  OK: обновление сборки [$INSTALLED_SUMMARY] -> commit=$TARGET_REV${target_date:+ (date=$target_date)}."

# 4. Ensure pinned build inputs exist and verify integrity
echo ""
write_state "4/6 Проверка зависимостей сборки"
log_msg "[4/6] Проверка зависимостей сборки..."

inputs_ok=0
if [[ -f "$REPO_DIR/experiments/native-metal/inputs/manifest.json" ]]; then
    if python3 "$REPO_DIR/tools/prepare_metal_inputs.py" --check >> "$LOG_FILE" 2>&1; then
        inputs_ok=1
    else
        log_msg "  Локальный кэш зависимостей неполный или повреждён; перекачиваю архив..."
        rm -rf "$REPO_DIR/experiments/native-metal/inputs"
    fi
fi

if [[ "$inputs_ok" -eq 0 ]]; then
    TMP_TAR="$REPO_DIR/.build-inputs.tar.gz.part"
    TMP_EXTRACT_DIR="$REPO_DIR/experiments/native-metal/.inputs-extract.$$"
    rm -f "$TMP_TAR"
    rm -rf "$TMP_EXTRACT_DIR"
    log_msg "  Скачиваю архив зависимостей (~238 МБ, скачивается один раз)..."
    curl -fL --progress-bar -o "$TMP_TAR" "$INPUTS_URL"
    actual_sha=$(shasum -a 256 "$TMP_TAR" | awk '{print $1}')
    if [[ "$actual_sha" != "$INPUTS_SHA256" ]]; then
        fail_update 1 "$LINENO" "Ошибка контрольной суммы build-inputs.tar.gz: получено $actual_sha, ожидалось $INPUTS_SHA256."
    fi
    log_msg "  Распаковываю зависимости..."
    mkdir -p "$TMP_EXTRACT_DIR"
    tar -xzf "$TMP_TAR" -C "$TMP_EXTRACT_DIR"
    rm -f "$TMP_TAR"
    TMP_TAR=""
    rm -rf "$REPO_DIR/experiments/native-metal/inputs"
    mv "$TMP_EXTRACT_DIR/inputs" "$REPO_DIR/experiments/native-metal/inputs"
    rm -rf "$TMP_EXTRACT_DIR"
    TMP_EXTRACT_DIR=""
    python3 "$REPO_DIR/tools/prepare_metal_inputs.py" --check >> "$LOG_FILE" 2>&1
fi

log_msg "  OK: зависимости проверены."

# 5. Build engine, stage resources, and update app bundle with live progress
echo ""
write_state "5/6 Сборка движка и установка обновления"
log_msg "[5/6] Сборка движка и установка обновления в $APP_PATH..."
echo "  (При первой сборке обычно 2–5 минут, следующие обновления — 15–30 секунд.)"
echo "  (Не закрывайте окно и не открывайте игру вручную — она запустится сама.)"

STAGE_OUT="$REPO_DIR/experiments/native-metal/.cache/.updater-stage.log"
BUILD_LOG="$REPO_DIR/experiments/native-metal/.cache/build.log"
CONF_LOG="$REPO_DIR/experiments/native-metal/.cache/configure.log"
mkdir -p "$(dirname "$STAGE_OUT")"
: > "$STAGE_OUT"
step_start=$(date +%s)

# Live progress monitor: parses Ninja [done/total] from build.log and stage milestones
(
    set +e
    trap - ERR
    render_bar() {
        local pct=$1
        local filled=$(( pct * 20 / 100 ))
        local empty=$(( 20 - filled ))
        local bar=""
        local i
        for (( i=0; i<filled; i++ )); do bar+="█"; done
        for (( i=0; i<empty; i++ )); do bar+="░"; done
        printf '%s' "$bar"
    }

    last_printed=""
    while true; do
        elapsed=$(( $(date +%s) - step_start ))
        mins=$(( elapsed / 60 ))
        secs=$(( elapsed % 60 ))
        timer=$(printf '%02d:%02d' "$mins" "$secs")

        status="Подготовка..."
        if grep -q "Engine resource delivery completed\|Played app engine:" "$STAGE_OUT" 2>/dev/null; then
            status="Завершение установки и подпись приложения..."
        elif grep -q "Applied to native-metal" "$STAGE_OUT" 2>/dev/null; then
            status="Установка движка и подпись приложения..."
        elif grep -q "Mach-O 64-bit executable" "$STAGE_OUT" 2>/dev/null; then
            status="Обновление игровых скриптов и ресурсов..."
        elif [[ -f "$BUILD_LOG" ]] && [[ "$(stat -f %m "$BUILD_LOG" 2>/dev/null || echo 0)" -ge "$step_start" ]]; then
            progress=$(awk '/^\[[0-9]+\/[0-9]+\]/ { line=$1 } END { print line }' "$BUILD_LOG" 2>/dev/null || true)
            if [[ "$progress" =~ ^\[([0-9]+)/([0-9]+)\]$ ]]; then
                done_n="${BASH_REMATCH[1]}"
                total_n="${BASH_REMATCH[2]}"
                if [[ "$total_n" -gt 0 ]]; then
                    pct=$(( done_n * 100 / total_n ))
                    (( pct > 100 )) && pct=100
                    bar=$(render_bar "$pct")
                    status="Сборка движка: [$bar] ${pct}% (${done_n}/${total_n})"
                fi
            else
                status="Компиляция движка..."
            fi
        elif [[ -f "$CONF_LOG" ]] && [[ "$(stat -f %m "$CONF_LOG" 2>/dev/null || echo 0)" -ge "$step_start" ]]; then
            status="Настройка сборки (CMake)..."
        fi

        line_text="  ${status} · прошло ${timer}"
        if [[ "$IS_TTY" -eq 1 ]]; then
            printf '\r\033[K%s' "$line_text"
            printf '\033]0;Корсары — %s (%s)\007' "$status" "$timer"
        elif [[ "$status" != "$last_printed" ]]; then
            echo "$line_text"
            last_printed="$status"
        fi
        sleep 1
    done
) &
MONITOR_PID=$!

stage_rc=0
bash "$REPO_DIR/experiments/native-metal/run.sh" --stage-only > "$STAGE_OUT" 2>&1 || stage_rc=$?

kill "$MONITOR_PID" 2>/dev/null || true
wait "$MONITOR_PID" 2>/dev/null || true
MONITOR_PID=""
cat "$STAGE_OUT" >> "$LOG_FILE"

if [[ "$IS_TTY" -eq 1 ]]; then
    printf '\r\033[K'
fi

if [[ "$stage_rc" -ne 0 ]]; then
    stage_reason=$(grep -E "^FAIL " "$STAGE_OUT" | tail -n 1 || true)
    fail_update "$stage_rc" "$LINENO" "Сборка/установка завершилась с ошибкой (код $stage_rc)${stage_reason:+: $stage_reason}"
fi
log_msg "  OK: движок собран и установлен в $APP_PATH."

# 6. Verify delivery, clear quarantine, verify signature, and relaunch
echo ""
write_state "6/6 Проверка и запуск игры"
log_msg "[6/6] Проверка целостности и запуск игры..."

python3 "$REPO_DIR/tools/sync_metal_gameplay.py" check >> "$LOG_FILE" 2>&1
xattr -dr com.apple.quarantine "$APP_PATH" 2>/dev/null || true
codesign --verify --deep --strict "$APP_PATH" >> "$LOG_FILE" 2>&1

cleanup
set_title "Корсары — обновление завершено ($TARGET_REV)"
notify_macos "Корсары обновлены ($TARGET_REV)" "Запускаю игру..."

echo ""
echo "================================================================"
echo "  Готово! Установлено обновление (коммит $TARGET_REV)."
echo "  Запускаю Corsairs Iddictive Remaster..."
echo "  Это окно можно закрыть."
echo "================================================================"

open -a "$APP_PATH"
sleep 2
exit 0
