// Where an image from the collection lives on the SD card.
//
// Anki keeps every file in one flat collection.media folder. On a 3DS that
// fails for large collections: the console can't find files past roughly the
// 33,000th folder entry (about 7,400 files with Anki's long names), and every
// lookup reads the folder from the start (about 3 s at that size). So Clamshell
// keeps each file in one of 256 subfolders, chosen by a hash of its name:
// collection.media/3f/<name>. Files from older versions may still sit in the
// flat folder; readers look there when the subfolder hasn't got one.
// tools/shard_media.py moves an existing folder over on a computer.
#pragma once
#include <sys/stat.h>

#include <cstdint>
#include <cstdio>
#include <string>

namespace anki {

inline std::string media_subfolder(const std::string& name) {
    uint64_t h = 1469598103934665603ull;  // FNV-1a, as tools/shard_media.py
    for (unsigned char c : name) h = (h ^ c) * 1099511628211ull;
    char sub[4];
    snprintf(sub, sizeof sub, "%02x", (unsigned)(h >> 56));
    return sub;
}

// Where a file is written: <media_dir>/<subfolder>/<name>.
inline std::string media_write_path(const std::string& media_dir, const std::string& name) {
    return media_dir + "/" + media_subfolder(name) + "/" + name;
}

// Where to read a file: in its subfolder if it's there, else the flat folder.
inline std::string media_read_path(const std::string& media_dir, const std::string& name) {
    std::string p = media_write_path(media_dir, name);
    struct stat st;
    if (stat(p.c_str(), &st) == 0) return p;
    return media_dir + "/" + name;
}

}  // namespace anki
