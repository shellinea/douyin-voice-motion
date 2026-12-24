"""Generate per-packet digests from the pinned DOA image."""
import hashlib
import sys
from pathlib import Path

image = Path(sys.argv[1]).read_bytes()
if hashlib.sha256(image).hexdigest() != "688b79fc128bcb17418616dc3ccb2e8c67782d07440b406009948eb669065521":
    raise SystemExit("D1306 DOA 2.0.3 image hash mismatch")
with Path(sys.argv[2]).open("w", encoding="ascii") as out:
    print(f"#define D1306_IMAGE_SIZE {len(image)}U", file=out)
    print('_Static_assert(OTA_INVALID_HEAD_LENGTH == 32768 && OTA_PACK_LENGTH == 4096, "D1306 packet layout");', file=out)
    print("static const uint8_t packet_sha256[][32] = {", file=out)
    for offset in range(32768, len(image), 4096):
        digest = hashlib.sha256(image[offset:offset + 4096]).digest()
        print("    {" + ",".join(map(str, digest)) + "},", file=out)
    print("};", file=out)
