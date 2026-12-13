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
        echo "Brak $ROOT_DIR/build/cpu_node_${i}.hex - uruchamiam build_all.sh..."
        "$ROOT_DIR/scripts/build_all.sh" "$W" "$H" "$INE_IP" "$INE_PORT" "$BASE_CPU_PORT"
        break
    fi
done

"$ROOT_DIR/scripts/stop_demo.sh" >/dev/null 2>&1 || true

RUN_DIR="$ROOT_DIR/run"
mkdir -p "$RUN_DIR"

echo "=== Uruchamianie INE (${W}x${H}, UDP $INE_PORT) ==="
"$ROOT_DIR/linux/ine" "$W" "$H" "$INE_PORT" > "$RUN_DIR/ine.log" 2>&1 &
INE_PID=$!
echo "$INE_PID" > "$RUN_DIR/ine.pid"
sleep 0.4

if ! kill -0 "$INE_PID" 2>/dev/null; then
    echo "Blad startu INE! Log:"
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

    python3 - "$NDIR" "$INE_IP" "cpu_node_${i}.hex" "$NDIR/emu.log" "$NDIR/emu.pid" <<'PYEOF'
import os, pty, select, signal, sys

ndir, ip, hexfile, logfile, pidfile = sys.argv[1:6]
pid = os.fork()
if pid > 0:
    sys.exit(0)

os.setsid()
devnull = os.open(os.devnull, os.O_RDWR)
os.dup2(devnull, 0)
os.dup2(devnull, 1)
os.dup2(devnull, 2)
if devnull > 2:
    os.close(devnull)
child_pid, master_fd = pty.fork()
if child_pid == 0:
    os.chdir(ndir)
    os.environ["TERM"] = "xterm"
    os.execvp("EBSimUnoEthCurses", ["EBSimUnoEthCurses", "-ip", ip, hexfile])

with open(pidfile, "w") as pf:
    pf.write(str(child_pid) + "\n")

def handle_term(signum, frame):
    try:
        os.kill(child_pid, signal.SIGTERM)
    except OSError:
        pass
    sys.exit(0)

signal.signal(signal.SIGTERM, handle_term)
signal.signal(signal.SIGINT, handle_term)

with open(logfile, "ab", buffering=0) as lf:
    while True:
        r, _, _ = select.select([master_fd], [], [], 0.2)
        if r:
            try:
                data = os.read(master_fd, 4096)
                if not data:
                    break
                lf.write(data)
            except OSError:
                break
        wpid, _ = os.waitpid(child_pid, os.WNOHANG)
        if wpid != 0:
            break
PYEOF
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
