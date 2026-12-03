#!/usr/bin/env python3
"""Moves a Clamshell SD card's images into the subfolders the 3DS can read.

  python3 tools/shard_media.py /Volumes/<card>/3ds/clamshell/collection.media

A 3DS can't find files past roughly the 7,400th in one folder of Anki's media
(about 33,000 FAT entries), so Clamshell keeps each file in one of 256
subfolders named by a hash of the file name (core/media_path.h). Clamshell
reads both layouts; this moves files already on the card, including the ones
the console can't reach. Run it with the card in a computer. Safe to run again.
"""
import os
import sys


def subfolder(name):
    h = 1469598103934665603  # FNV-1a, as core/media_path.h
    for c in name.encode("utf-8"):
        h = ((h ^ c) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return "%02x" % (h >> 56)


def main():
    if len(sys.argv) != 2 or not os.path.isdir(sys.argv[1]):
        sys.exit(__doc__)
    media = sys.argv[1]
    moved = kept = 0
    names = [n for n in os.listdir(media) if os.path.isfile(os.path.join(media, n))]
    for i, name in enumerate(names):
        if name.startswith("."):
            continue  # .partial, macOS ._ files
        sub = os.path.join(media, subfolder(name))
        os.makedirs(sub, exist_ok=True)
        dst = os.path.join(sub, name)
        if os.path.exists(dst):
            kept += 1  # already moved (a newer download): leave the flat copy alone
            continue
        os.rename(os.path.join(media, name), dst)
        moved += 1
        if moved % 1000 == 0:
            print(f"  {moved} moved ({i + 1} of {len(names)})", flush=True)
    print(f"moved {moved} files into subfolders; {kept} were already there")


if __name__ == "__main__":
    main()
