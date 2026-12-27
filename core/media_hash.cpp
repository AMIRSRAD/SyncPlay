#include "media_hash.h"

#include <cstdint>
#include <fstream>
#include <vector>

#include "sha1.h"
#include "utf.h"

std::string PartialMediaHash(const std::string& utf8Path) {
    std::ifstream file(PathFromUtf8(utf8Path), std::ios::binary);
    if (!file)
        return {};
    std::vector<uint8_t> data(2 * 1024 * 1024);
    file.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
    if (file.gcount() <= 0)
        return {};
    data.resize(static_cast<size_t>(file.gcount()));
    return Sha1Hex(data);
}
