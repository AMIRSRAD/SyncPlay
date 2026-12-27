#pragma once
#include <string>

// SHA-1 of the first 2 MB, the file identity used on the wire since 1.x. Reads the disk:
// call it from a worker thread. Empty when the file cannot be read.
std::string PartialMediaHash(const std::string& utf8Path);
