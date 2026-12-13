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

echo "=== [1/3] Kompilacja programow linuksowych (ine, io_node) ==="
make -C "$ROOT_DIR/linux"

echo "=== [2/3] Przygotowanie katalogu build/ ==="
mkdir -p "$ROOT_DIR/build"
rm -f "$ROOT_DIR"/build/cpu_node_*.hex

cat > "$ROOT_DIR/build/mesh.conf" <<EOF
W=$W
H=$H
INE_IP=$INE_IP
INE_PORT=$INE_PORT
BASE_CPU_PORT=$BASE_CPU_PORT
EOF

echo "=== [3/3] Kompilacja $TOTAL obrazow Arduino (.hex) dla siatki ${W}x${H} ==="
for ((i = 0; i < TOTAL; i++)); do
    PORT=$((BASE_CPU_PORT + i))
    cat > "$ROOT_DIR/arduino/src/node_config.h" <<EOF
#ifndef NODE_CONFIG_H
#define NODE_CONFIG_H
#define CPU_UDP_PORT $PORT
#define INE_IP_A $IP_A
#define INE_IP_B $IP_B
#define INE_IP_C $IP_C
#define INE_IP_D $IP_D
#define INE_UDP_PORT $INE_PORT
#endif
EOF
    echo "--- Budowanie cpu_node_${i}.hex (UDP port $PORT) ---"
    (cd "$ROOT_DIR/arduino" && platformio run -s)
    cp "$ROOT_DIR/arduino/.pio/build/uno/firmware.hex" "$ROOT_DIR/build/cpu_node_${i}.hex"
done

# Przywrocenie domyslnego node_config.h
cat > "$ROOT_DIR/arduino/src/node_config.h" <<EOF
#ifndef NODE_CONFIG_H
#define NODE_CONFIG_H
#ifndef CPU_UDP_PORT
#define CPU_UDP_PORT 6000
#endif
#ifndef INE_IP_A
#define INE_IP_A 127
#endif
#ifndef INE_IP_B
#define INE_IP_B 0
#endif
#ifndef INE_IP_C
#define INE_IP_C 0
#endif
#ifndef INE_IP_D
#define INE_IP_D 1
#endif
#ifndef INE_UDP_PORT
#define INE_UDP_PORT 5000
#endif
#endif
EOF

echo "=== Gotowe! Zbudowano ine, io_node oraz $TOTAL plikow .hex w build/ ==="
