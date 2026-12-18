"""
An empty LittleFS image for Sonoff panels whose firmware still keeps its web UI on LittleFS.

Firmware builds have had no LittleFS image since the web UI moved into the app image, so usually none is staged. But the
older firmware that a panel is updated *from* always installs one after the new firmware, and that is also where it keeps
its Wi-Fi and MQTT settings. It erases the partition first and, before NSPanelManager-firmware 12bcc8a, writes whatever the
manager answers, an error page included. It then mounts the result to write its settings back. With an empty image that
works; without one the panel comes back unconfigured, as a Wi-Fi access point.

The image is the superblock pair of a file system the size of the panel's "spiffs" partition (0x8F000 bytes, the same in
every Sonoff build). The panel has erased the rest, which is all an empty file system needs. Made with littlefs-python:
LittleFS(block_size=4096, block_count=143, read_size=128, prog_size=128, cache_size=512, lookahead_size=128, name_max=64,
disk_version=0x00020000)
"""

_BLOCK_SIZE = 4096
_SUPERBLOCK = "f00ffff7" + b"littlefs".hex() + "2fe00010" + "00000200" + "00100000" + "8f000000" + "40000000" + "ffffff7f" + "fe030000" + "701ffc48"
# Each block: revision, superblock entry, checksum.
_BLOCKS = (("00000000", "b34489f7"), ("01000000", "6fa838ca"))

EMPTY_LITTLEFS = b"".join(bytes.fromhex(revision + _SUPERBLOCK + checksum).ljust(_BLOCK_SIZE, b"\xff") for revision, checksum in _BLOCKS)
