// A gzip file (RFC 1952) of the bytes given, in deflate's stored blocks: the build has no zlib, and any gzip reader
// (.NET's GZipStream, Python's gzip) reads stored blocks. The C# watcher's files were compressed; these are not.
#pragma once

#include <string>

namespace hades::watcher::gzip {

std::string Stored(const std::string &bytes);

}  // namespace hades::watcher::gzip
