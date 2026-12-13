#!/usr/bin/env bash
set -uo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
RUN_DIR="$ROOT_DIR/run"

if [[ -d "$RUN_DIR" ]]; then
    for pf in "$RUN_DIR"/node_*/emu.pid "$RUN_DIR/ine.pid"; do
        if [[ -f "$pf" ]]; then
            PID="$(cat "$pf" 2>/dev/null || true)"
            if [[ -n "$PID" ]]; then
                kill -TERM "$PID" 2>/dev/null || true
            fi
            rm -f "$pf"
        fi
    done
fi

sleep 0.2
pkill -f "EBSimUnoEthCurses" 2>/dev/null || true
pkill -x "ine" 2>/dev/null || true
pkill -x "io_node" 2>/dev/null || true
echo "Zatrzymano wszystkie procesy demo."
