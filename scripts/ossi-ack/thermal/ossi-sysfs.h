// SPDX-License-Identifier: Apache-2.0
#ifndef OSSI_SYSFS_H
#define OSSI_SYSFS_H

#include <charconv>
#include <dirent.h>
#include <fstream>
#include <string>
#include <unordered_map>

namespace ossi {

inline std::string text(const std::string& path) {
    std::ifstream in(path);
    std::string line;
    return std::getline(in, line) ? line : std::string{};
}

using Paths = std::unordered_map<std::string, std::string>;
inline Paths paths(const std::string& root, const std::string& prefix) {
    Paths result;
    DIR* dir = opendir(root.c_str());
    if (!dir) return result;
    while (dirent* entry = readdir(dir)) {
        std::string name = entry->d_name;
        if (name.size() <= prefix.size() || name.compare(0, prefix.size(), prefix) != 0)
            continue;
        if (name.find_first_not_of("0123456789", prefix.size()) != std::string::npos) continue;
        std::string full = root + "/" + name;
        std::string type = text(full + "/type");
        if (!type.empty()) result[type] = full;
    }
    closedir(dir);
    return result;
}

inline bool number(const std::string& path, int* value) {
    std::string s = text(path);
    int parsed = 0;
    auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), parsed);
    if (ec != std::errc() || ptr != s.data() + s.size()) return false;
    *value = parsed;
    return true;
}

}  // namespace ossi

#endif
