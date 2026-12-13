#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
if [[ -f "$ROOT_DIR/build/mesh.conf" ]]; then
    # shellcheck disable=SC1091
    source "$ROOT_DIR/build/mesh.conf"
fi

W="${1:-${W:-2}}"
H="${2:-${H:-2}}"
INE_IP="${3:-${INE_IP:-127.0.0.1}}"
INE_PORT="${4:-${INE_PORT:-5000}}"
BASE_CPU_PORT="${5:-${BASE_CPU_PORT:-6000}}"
IO_LOCAL_PORT="${IO_LOCAL_PORT:-5099}"
TOTAL=$((W * H))

for ((i = 0; i < TOTAL; i++)); do
    if [[ ! -f "$ROOT_DIR/build/cpu_node_${i}.hex" ]]; then
        "$ROOT_DIR/scripts/build_all.sh" "$W" "$H" "$INE_IP" "$INE_PORT" "$BASE_CPU_PORT"
        break
    fi
done

"$ROOT_DIR/scripts/stop_demo.sh" >/dev/null 2>&1 || true
RUN_DIR="$ROOT_DIR/run"
mkdir -p "$RUN_DIR"

echo "=== Uruchamianie INE (${W}x${H}, UDP $INE_PORT) ==="
"$ROOT_DIR/linux/ine" "$W" "$H" "$INE_PORT" > "$RUN_DIR/ine.log" 2>&1 &
echo "$!" > "$RUN_DIR/ine.pid"
sleep 0.4
if ! kill -0 "$(cat "$RUN_DIR/ine.pid")" 2>/dev/null; then
    cat "$RUN_DIR/ine.log"
    exit 1
fi

echo "=== Uruchamianie $TOTAL instancji EBSimUnoEthCurses ==="
for ((i = 0; i < TOTAL; i++)); do
    NDIR="$RUN_DIR/node_${i}"
    mkdir -p "$NDIR"
    cp "$ROOT_DIR/arduino/emulino.eeprom" "$NDIR/emulino.eeprom"
    printf "# empty\n" > "$NDIR/infile.txt"
    cp "$ROOT_DIR/build/cpu_node_${i}.hex" "$NDIR/cpu_node_${i}.hex"

    python3 -c '
import os, pty, sys
ndir, ip, hexfile, logfile, pidfile = sys.argv[1:6]
os.setsid()
os.chdir(ndir)
pid, fd = pty.fork()
if pid == 0:
    os.environ["TERM"] = "xterm"
    os.execvp("EBSimUnoEthCurses", ["EBSimUnoEthCurses", "-ip", ip, hexfile])
with open(pidfile, "w") as pf:
    pf.write(f"{pid}\n")
with open(logfile, "ab", buffering=0) as lf:
    while True:
        try:
            data = os.read(fd, 4096)
            if not data:
                break
            lf.write(data)
        except OSError:
            break
os.waitpid(pid, 0)
' "$NDIR" "$INE_IP" "cpu_node_${i}.hex" "$NDIR/emu.log" "$NDIR/emu.pid" </dev/null >/dev/null 2>&1 &
done

echo "Oczekiwanie na rejestracje wszystkich $TOTAL wezlow CPU w INE..."
for _ in $(seq 1 50); do
    if grep -q "CPU: $TOTAL/$TOTAL" "$RUN_DIR/ine.log" 2>/dev/null; then
        break
    fi
    sleep 0.2
done

echo "Logi INE dostepne na biezaco przez: tail -f $RUN_DIR/ine.log"
if [[ "${NO_IO:-0}" == "1" ]]; then
    echo "Tryb NO_IO=1: INE i emulatory CPU dzialaja w tle."
    exit 0
fi

trap '"$ROOT_DIR/scripts/stop_demo.sh" >/dev/null 2>&1 || true' EXIT
echo "=== Uruchamianie I/O node ==="
"$ROOT_DIR/linux/io_node" "$INE_IP" "$INE_PORT" "$IO_LOCAL_PORT"
