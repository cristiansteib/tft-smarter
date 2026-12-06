#!/usr/bin/env python3
"""Builds the ESP32 release image: the whole flash from address 0 as one file (see internal/espflash.Split).

    python3 tools/esp32-image.py OUT.bin   (after `pio run -d firmware/esp32`)
"""
import glob
import os
import sys

build = "firmware/esp32/.pio/build/esp32dev"
boot_app0 = glob.glob(os.path.expanduser("~/.platformio/packages/framework-arduinoespressif32*/tools/partitions/boot_app0.bin"))
pieces = {
    0x1000: open(f"{build}/bootloader.bin", "rb").read(),
    0x8000: open(f"{build}/partitions.bin", "rb").read(),
    0xE000: open(boot_app0[0], "rb").read(),
    0x10000: open(f"{build}/firmware.bin", "rb").read(),
}
img = bytearray(b"\xff" * (0x10000 + len(pieces[0x10000])))
for off, data in pieces.items():
    img[off:off + len(data)] = data
open(sys.argv[1], "wb").write(img)
print(f"{sys.argv[1]}: {len(img)} bytes")
