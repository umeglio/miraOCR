#!/usr/bin/env bash
# Toolchain di sviluppo miraOCR; nessuna dipendenza runtime della libreria.
# Installazione esplicita: --check e --dry-run non modificano il sistema.
# Apple CLT: https://developer.apple.com/documentation/xcode/installing-the-command-line-tools/
# CMake/Ninja: https://cmake.org/download/ https://ninja-build.org/
set -euo pipefail

usage() {
    cat <<'HELP'
Uso: bash tools/setup_build_unix.sh --check|--dry-run|--install
  --check    mostra gli strumenti presenti; non installa nulla
  --dry-run  mostra i comandi necessari; non installa nulla
  --install  usa il gestore pacchetti locale per scaricare la toolchain

Richiesti: compilatore C++17, CMake >= 3.21, Ninja.
Python non serve alla libreria né alla compilazione C++ ordinaria.
Su macOS, xcode-select --install apre un dialogo Apple e richiede la licenza.
HELP
}

if (( $# != 1 )); then usage; exit 2; fi
case $1 in
    --check) mode=check ;;
    --dry-run) mode=dry-run ;;
    --install) mode=install ;;
    -h|--help) usage; exit 0 ;;
    *) usage; exit 2 ;;
esac

system=$(uname -s)
case $system in
    Linux|Darwin) ;;
    *) printf 'Sistema non supportato: %s. Su Windows usare setup_build_windows.ps1.\n' "$system" >&2; exit 2 ;;
esac

print_command() {
    printf '+'
    for arg in "$@"; do printf ' %q' "$arg"; done
    printf '\n'
}

run_user() {
    print_command "$@"
    if [[ $mode != dry-run ]]; then "$@"; fi
}

run_admin() {
    if (( EUID == 0 )); then
        run_user "$@"
    elif [[ $mode == dry-run ]]; then
        print_command sudo "$@"
    elif command -v sudo >/dev/null 2>&1; then
        run_user sudo "$@"
    else
        printf 'Servono privilegi amministrativi per installare la toolchain.\n' >&2
        exit 2
    fi
}

mac_developer_tools_ready() {
    command -v xcode-select >/dev/null 2>&1 &&
    xcode-select --print-path >/dev/null 2>&1 &&
    command -v xcrun >/dev/null 2>&1 &&
    xcrun --find clang++ >/dev/null 2>&1
}

refresh_status() {
    cxx_ok=0
    cxx_name=
    cmake_ok=0
    ninja_ok=0
    cmake_label=assente

    if [[ $system != Darwin ]] || mac_developer_tools_ready; then
        local candidate
        if [[ $system == Darwin ]]; then
            candidates=(clang++ c++)
        else
            candidates=(g++ clang++ c++)
        fi
        for candidate in "${candidates[@]}"; do
            if command -v "$candidate" >/dev/null 2>&1 &&
               printf '#include <thread>\nint main(){std::thread t([]{});t.join();}\n' |
                   "$candidate" -std=c++17 -pthread -x c++ -fsyntax-only - >/dev/null 2>&1; then
                cxx_ok=1
                cxx_name=$candidate
                break
            fi
        done
    fi

    if command -v cmake >/dev/null 2>&1; then
        if cmake_label=$(cmake --version 2>/dev/null); then
            cmake_label=${cmake_label%%$'\n'*}
            if [[ $cmake_label =~ ([0-9]+)\.([0-9]+) ]]; then
                local major=${BASH_REMATCH[1]} minor=${BASH_REMATCH[2]}
                if (( major > 3 || (major == 3 && minor >= 21) )); then cmake_ok=1; fi
            fi
        else
            cmake_label='comando presente ma non funzionante'
        fi
    fi
    if command -v ninja >/dev/null 2>&1 &&
       ninja --version >/dev/null 2>&1; then ninja_ok=1; fi
}

show_status() {
    printf 'Sistema: %s\n' "$system"
    if [[ $system == Darwin ]] && ! mac_developer_tools_ready; then
        printf 'Apple Command Line Tools: mancanti o non selezionati\n'
    fi
    if (( cxx_ok )); then
        local line
        line=$("$cxx_name" --version 2>/dev/null || true)
        printf 'C++17: %s (%s)\n' "$cxx_name" "${line%%$'\n'*}"
    else
        printf 'C++17: non verificato\n'
    fi
    printf 'CMake >= 3.21: %s (%s)\n' "$( (( cmake_ok )) && printf OK || printf MANCANTE )" "$cmake_label"
    if (( ninja_ok )); then
        printf 'Ninja: OK (%s)\n' "$(ninja --version)"
    else
        printf 'Ninja: MANCANTE\n'
    fi
    if command -v python3 >/dev/null 2>&1; then
        printf 'Python 3 (test opzionali): %s\n' "$(python3 --version 2>&1 || true)"
    else
        printf 'Python 3 (test opzionali): assente\n'
    fi
}

all_ready() {
    (( cxx_ok && cmake_ok && ninja_ok ))
}

show_direct_compilation() {
    local compiler=c++
    if [[ $system == Darwin ]]; then compiler=clang++; fi
    printf '\nCompilazione diretta dalla radice di miraOCR, anche senza CMake/Ninja:\n'
    printf '  %s -std=c++17 -O3 -pthread -c miraOCR.cpp -o miraOCR.o\n' "$compiler"
    printf '  %s -std=c++17 -O3 -pthread -I. miraOCR.cpp examples/scan_server.cpp -o miraocr_web\n' "$compiler"
}

detect_linux_manager() {
    local manager
    for manager in apt-get dnf pacman zypper apk; do
        if command -v "$manager" >/dev/null 2>&1; then
            printf '%s\n' "$manager"
            return 0
        fi
    done
    return 1
}

install_linux() {
    local manager
    if ! manager=$(detect_linux_manager); then
        printf 'Nessun gestore supportato (apt-get, dnf, pacman, zypper, apk).\n' >&2
        show_direct_compilation
        return 2
    fi
    printf 'Gestore Linux: %s\n' "$manager"
    case $manager in
        apt-get)
            run_admin apt-get update
            run_admin apt-get install -y --no-install-recommends build-essential cmake ninja-build
            ;;
        dnf)
            run_admin dnf install -y gcc-c++ cmake ninja-build
            ;;
        pacman)
            # Niente aggiornamento generale automatico; pacman puo' chiedere conferma.
            run_admin pacman -S --needed gcc cmake ninja
            ;;
        zypper)
            run_admin zypper install gcc-c++ cmake ninja
            ;;
        apk)
            run_admin apk add build-base cmake ninja
            ;;
    esac
}

install_macos() {
    if ! mac_developer_tools_ready; then
        if ! run_user xcode-select --install; then
            printf 'xcode-select non ha avviato il download: verificare Aggiornamento Software di macOS.\n' >&2
        fi
        printf 'Completare il dialogo Apple e accettare la licenza, poi rilanciare lo script.\n'
        if [[ $mode == install ]]; then
            show_direct_compilation
            return 3
        fi
    fi

    local packages=()
    if (( ! cmake_ok )); then packages+=(cmake); fi
    if (( ! ninja_ok )); then packages+=(ninja); fi
    if (( ${#packages[@]} == 0 )); then return 0; fi

    if command -v brew >/dev/null 2>&1; then
        run_user brew install "${packages[@]}"
    elif command -v port >/dev/null 2>&1; then
        run_admin port install "${packages[@]}"
    else
        printf 'Nessun Homebrew/MacPorts gia installato.\n' >&2
        printf 'Installer ufficiali: https://cmake.org/download/ e https://github.com/ninja-build/ninja/releases\n' >&2
        printf 'Non eseguo script remoti non verificati. Dopo CLT si puo compilare direttamente.\n' >&2
        show_direct_compilation
        if [[ $mode == install ]]; then return 3; fi
    fi
}

refresh_status
show_status
if [[ $mode == check ]]; then
    if all_ready; then exit 0; else exit 1; fi
fi
if all_ready; then
    printf 'Toolchain gia pronta; nessun download necessario.\n'
    exit 0
fi

if [[ $system == Darwin ]]; then
    install_macos
else
    install_linux
fi

if [[ $mode == dry-run ]]; then
    printf 'Dry-run terminato: nessuna modifica eseguita.\n'
    exit 0
fi

refresh_status
show_status
if all_ready; then
    printf 'Toolchain miraOCR pronta.\n'
    exit 0
fi
if (( ! cxx_ok || ! cmake_ok || ! ninja_ok )); then
    printf 'Toolchain incompleta oppure CMake della distribuzione sotto 3.21.\n' >&2
    if (( ! cmake_ok )); then
        printf 'Per CMake aggiornato: https://cmake.org/download/ oppure repository/backports della distribuzione.\n' >&2
    fi
    show_direct_compilation
fi
exit 1
