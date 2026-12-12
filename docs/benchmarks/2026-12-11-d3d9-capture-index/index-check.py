from pathlib import Path
import os
temp = Path(os.environ["TEMP"])
def fnv(data):
    h = 0xcbf29ce484222325
    for b in data:
        h ^= b
        h = (h * 0x100000001b3) & 0xFFFFFFFFFFFFFFFF
    return h
for index in (1, 2):
    root = temp / f"vultra-d3d9-index-{index}"
    rgba = (root / "rtv_before.bin").read_bytes()
    bgra = bytearray(rgba)
    for i in range(0, len(bgra), 4):
        bgra[i], bgra[i+2] = bgra[i+2], bgra[i]
    print(index, "before(BGRA-reconstructed)", hex(fnv(bytes(bgra))))
