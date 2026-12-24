#!/usr/bin/env bash
# Measure CAN frame -> service event latency on a SocketCAN interface (Linux only).
# Create the interface first with scripts/setup_vcan.sh. If can-utils is installed,
# candump records the bus so the frames can be counted independently.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."

IFACE="${1:-vcan0}"
FRAMES="${2:-5000}"
BUILD_DIR="${BUILD_DIR:-build-release}"
RUNTIME_DIR="$(mktemp -d /tmp/cabin-vcan-XXXXXX)"
mkdir -p results

PIDS=()
cleanup() {
  for pid in "${PIDS[@]:-}"; do kill "${pid}" 2>/dev/null || true; done
  wait 2>/dev/null || true
  rm -rf "${RUNTIME_DIR}"
}
trap cleanup EXIT

export CABIN_LOG_LEVEL=error
"${BUILD_DIR}/cabind" --runtime-dir "${RUNTIME_DIR}" & PIDS+=("$!")
sleep 0.5
"${BUILD_DIR}/signald" --source "socketcan:${IFACE}" --runtime-dir "${RUNTIME_DIR}" & PIDS+=("$!")
sleep 0.5
if command -v candump >/dev/null 2>&1; then
  candump -L "${IFACE}" > "${RUNTIME_DIR}/bus.log" & PIDS+=("$!")
  sleep 0.2
fi

"${BUILD_DIR}/bench_can" "${IFACE}" "${RUNTIME_DIR}" "${FRAMES}" | tee results/can_latency.json

if [[ -f "${RUNTIME_DIR}/bus.log" ]]; then
  sleep 0.5
  recorded="$(grep -c ' 120#' "${RUNTIME_DIR}/bus.log" || true)"
  echo "candump recorded ${recorded} of ${FRAMES} frames"
  [[ "${recorded}" -eq "${FRAMES}" ]]
fi
