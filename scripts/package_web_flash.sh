#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${ROOT_DIR}/build"
OUT_DIR="${ROOT_DIR}/web-flash/firmware"
MERGED_BIN="${OUT_DIR}/lua_writer_deck_merged.bin"

if [[ ! -f "${BUILD_DIR}/flasher_args.json" ]]; then
    echo "Error: ${BUILD_DIR}/flasher_args.json not found. Run 'idf.py build' first." >&2
    exit 1
fi

mkdir -p "${OUT_DIR}"

# Use ESP-IDF's generated flasher_args.json to produce a single 0x0-aligned image
# suitable for both ESP Web Tools (Web-Serial) and `esptool.py write_flash 0x0`.
mapfile -t FLASH_ARGS < <(
    python3 -c '
import json, sys
with open(sys.argv[1], "r", encoding="utf-8") as f:
    data = json.load(f)
for arg in data.get("write_flash_args", []):
    print(arg)
for offset, path in sorted(data.get("flash_files", {}).items(), key=lambda kv: int(kv[0], 16)):
    print(offset)
    print(path)
' "${BUILD_DIR}/flasher_args.json"
)

# esptool v5+ renamed `merge_bin` to `merge-bin`; support both v4 (IDF 5.x) and v5 (IDF 6.x).
MERGE_CMD="merge_bin"
if python3 -m esptool merge-bin --help >/dev/null 2>&1; then
    MERGE_CMD="merge-bin"
fi

(
    cd "${BUILD_DIR}"
    python3 -m esptool --chip esp32s3 "${MERGE_CMD}" \
        -o "${MERGED_BIN}" \
        "${FLASH_ARGS[@]}"
)

echo "Created Web-Serial merged image: ${MERGED_BIN}"
ls -lh "${MERGED_BIN}"
