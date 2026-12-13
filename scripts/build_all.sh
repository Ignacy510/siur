#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
W="${1:-2}"
H="${2:-2}"
INE_IP="${3:-127.0.0.1}"
INE_PORT="${4:-5000}"
BASE_CPU_PORT="${5:-6000}"
TOTAL=$((W * H))
IFS='.' read -r IP_A IP_B IP_C IP_D <<< "$INE_IP"

write_cfg() {
    cat > "$ROOT_DIR/arduino/src/node_config.h" <<EOF
#ifndef NODE_CONFIG_H
#define NODE_CONFIG_H
#define CPU_UDP_PORT $1
#define INE_IP_A $2
#define INE_IP_B $3
#define INE_IP_C $4
#define INE_IP_D $5
#define INE_UDP_PORT $6
#endif
EOF
}
trap 'write_cfg 6000 127 0 0 1 5000' EXIT

make -C "$ROOT_DIR/linux"
mkdir -p "$ROOT_DIR/build"
rm -f "$ROOT_DIR"/build/cpu_node_*.hex

cat > "$ROOT_DIR/build/mesh.conf" <<EOF
W=$W
H=$H
INE_IP=$INE_IP
INE_PORT=$INE_PORT
BASE_CPU_PORT=$BASE_CPU_PORT
EOF

for ((i = 0; i < TOTAL; i++)); do
    PORT=$((BASE_CPU_PORT + i))
    write_cfg "$PORT" "$IP_A" "$IP_B" "$IP_C" "$IP_D" "$INE_PORT"
    echo "--- Budowanie cpu_node_${i}.hex (UDP port $PORT) ---"
    (cd "$ROOT_DIR/arduino" && platformio run -s)
    cp "$ROOT_DIR/arduino/.pio/build/uno/firmware.hex" "$ROOT_DIR/build/cpu_node_${i}.hex"
done

echo "=== Gotowe! Zbudowano ine, io_node oraz $TOTAL plikow .hex w build/ ==="
