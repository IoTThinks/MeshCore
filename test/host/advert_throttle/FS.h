#pragma once

#include <Stream.h>
#include <algorithm>
#include <map>
#include <string>

namespace fs {

// An in-memory implementation of the FS API with short writes and interrupted
// file rotation. It is also a Stream so the original JSON serializer runs.
class File : public Stream {
  std::string* data;
  size_t position = 0;
  size_t limit;
public:
  File(std::string* bytes, size_t maxBytes) : data(bytes), limit(maxBytes) {}
  explicit operator bool() const { return data != nullptr; }
  size_t size() const { return data->size(); }
  int available() override { return size() - position; }
  int read() override { return available() ? (unsigned char)(*data)[position++] : -1; }
  size_t read(uint8_t* buf, size_t n) {
    n = std::min(n, size() - position);
    memcpy(buf, data->data() + position, n);
    position += n;
    return n;
  }
  size_t write(uint8_t c) override {
    if (size() >= limit) return 0;
    data->push_back(char(c));
    return 1;
  }
  using Stream::write;
  using Stream::print;
  size_t print(int n, int) override { return print(std::to_string(n).c_str()); }
  size_t print(unsigned int n, int) override { return print(std::to_string(n).c_str()); }
  void close() { data = nullptr; }
};

class FS {
public:
  std::map<std::string, std::string> files;
  size_t writeLimit = SIZE_MAX;
  std::string failRename;
  File open(const char* path, const char* mode = "r") {
    if (*mode == 'w') files[path].clear();
    return File(exists(path) ? &files.at(path) : nullptr, writeLimit);
  }
  bool exists(const char* path) { return files.count(path); }
  bool remove(const char* path) { return files.erase(path); }
  bool rename(const char* from, const char* to) {
    if (failRename == from || !exists(from) || exists(to)) return false;
    files[to] = files.at(from);
    return remove(from);
  }
  void mkdir(const char*) {}
};

} // namespace fs
using fs::File;
