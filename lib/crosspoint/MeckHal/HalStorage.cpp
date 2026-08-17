// MECK-PORT: see HalStorage.h. Implementation over Arduino SD.h / fs::File.
//
// Semantics mirrored from crosspoint's HalStorage.cpp + freeink-sdk
// SDCardManager:
//   openFileForRead  -> O_RDONLY                  -> fs mode "r"
//   openFileForWrite -> O_RDWR|O_CREAT|O_TRUNC    -> fs mode "w+"
//     (the section builder reads back from its write handle: "w+" keeps that)
//   open(path, oflag) covers the remaining combinations below.
// The card itself is mounted once by Meck's main.cpp at boot; begin() only
// verifies it is present.
#include "HalStorage.h"

#include <SD.h>

#include <cassert>
#include <cstring>

HalStorage HalStorage::instance;

HalStorage::HalStorage() {
  // Recursive so the same task can re-enter StorageLock without self-deadlock
  // (out-param HalFile destructors close their file under the lock).
  storageMutex = xSemaphoreCreateRecursiveMutex();
  assert(storageMutex != nullptr);
}

bool HalStorage::begin() {
  initialized = (SD.cardType() != CARD_NONE);
  return initialized;
}

bool HalStorage::ready() const { return initialized; }

class HalStorage::StorageLock {
 public:
  StorageLock() { xSemaphoreTakeRecursive(HalStorage::getInstance().storageMutex, portMAX_DELAY); }
  ~StorageLock() { xSemaphoreGiveRecursive(HalStorage::getInstance().storageMutex); }
};

class HalFile::Impl {
 public:
  explicit Impl(fs::File&& f) : file(std::move(f)) {}
  ~Impl() {
    HalStorage::StorageLock lock;
    file.close();
  }
  fs::File file;
};

HalFile::HalFile() = default;
HalFile::HalFile(std::unique_ptr<Impl> impl) : impl(std::move(impl)) {}
HalFile::~HalFile() = default;
HalFile::HalFile(HalFile&&) = default;
HalFile& HalFile::operator=(HalFile&&) = default;

static const char* modeForOflag(const oflag_t oflag, bool fileExists) {
  const int rw = oflag & O_ACCMODE;  // O_RDONLY / O_WRONLY / O_RDWR
  if (rw == O_RDONLY) return FILE_READ;  // "r"
  if (rw == O_WRONLY) {
    if (oflag & O_APPEND) return FILE_APPEND;             // "a"
    if ((oflag & O_CREAT) || (oflag & O_TRUNC)) return "w";
    return "r+";  // write into existing file without truncation
  }
  // O_RDWR
  if (oflag & O_TRUNC) return "w+";
  if ((oflag & O_CREAT) && !fileExists) return "w+";  // create missing file
  return "r+";                                        // read/write, no truncate
}

HalFile HalStorage::open(const char* path, const oflag_t oflag) {
  StorageLock lock;
  const bool fileExists = SD.exists(path);
  fs::File f = SD.open(path, modeForOflag(oflag, fileExists));
  if (f && (oflag & O_AT_END)) f.seek(f.size());
  return HalFile(std::make_unique<HalFile::Impl>(std::move(f)));
}

std::vector<String> HalStorage::listFiles(const char* path, int maxFiles) {
  StorageLock lock;
  std::vector<String> ret;
  fs::File root = SD.open(path);
  if (!root || !root.isDirectory()) return ret;
  for (fs::File f = root.openNextFile(); f && (int)ret.size() < maxFiles; f = root.openNextFile()) {
    if (!f.isDirectory()) ret.push_back(String(f.name()));
    f.close();
  }
  root.close();
  return ret;
}

String HalStorage::readFile(const char* path) {
  StorageLock lock;
  fs::File f = SD.open(path, FILE_READ);
  if (!f) return String("");
  String content;
  constexpr size_t maxSize = 50000;  // match SDCardManager's 50KB cap
  size_t readSize = 0;
  while (f.available() && readSize < maxSize) {
    content += static_cast<char>(f.read());
    readSize++;
  }
  f.close();
  return content;
}

bool HalStorage::readFileToStream(const char* path, Print& out, size_t chunkSize) {
  StorageLock lock;
  fs::File f = SD.open(path, FILE_READ);
  if (!f) return false;
  constexpr size_t localBufSize = 256;
  uint8_t buf[localBufSize];
  const size_t toRead = (chunkSize == 0) ? localBufSize : (chunkSize < localBufSize ? chunkSize : localBufSize);
  while (f.available()) {
    const int r = f.read(buf, toRead);
    if (r > 0) {
      out.write(buf, static_cast<size_t>(r));
    } else {
      break;
    }
  }
  f.close();
  return true;
}

size_t HalStorage::readFileToBuffer(const char* path, char* buffer, size_t bufferSize, size_t maxBytes) {
  StorageLock lock;
  if (!buffer || bufferSize == 0) return 0;
  fs::File f = SD.open(path, FILE_READ);
  if (!f) {
    buffer[0] = '\0';
    return 0;
  }
  const size_t maxToRead = (maxBytes == 0) ? (bufferSize - 1) : std::min(maxBytes, bufferSize - 1);
  size_t total = 0;
  while (f.available() && total < maxToRead) {
    const int r = f.read(reinterpret_cast<uint8_t*>(buffer) + total, maxToRead - total);
    if (r <= 0) break;
    total += static_cast<size_t>(r);
  }
  f.close();
  buffer[total] = '\0';
  return total;
}

bool HalStorage::writeFile(const char* path, const String& content) {
  StorageLock lock;
  fs::File f = SD.open(path, "w");
  if (!f) return false;
  const size_t written = f.print(content);
  f.close();
  return written == content.length();
}

bool HalStorage::ensureDirectoryExists(const char* path) {
  StorageLock lock;
  if (SD.exists(path)) {
    fs::File dir = SD.open(path);
    const bool isDir = dir && dir.isDirectory();
    if (dir) dir.close();
    return isDir;
  }
  return SD.mkdir(path);
}

bool HalStorage::mkdir(const char* path, const bool pFlag) {
  StorageLock lock;
  if (!pFlag) return SD.mkdir(path);
  // pFlag: create missing parents, SdFat-style
  std::string p(path);
  if (p.empty()) return false;
  size_t pos = 1;
  while ((pos = p.find('/', pos)) != std::string::npos) {
    const std::string parent = p.substr(0, pos);
    if (!SD.exists(parent.c_str())) {
      if (!SD.mkdir(parent.c_str())) return false;
    }
    pos++;
  }
  if (SD.exists(path)) return true;
  return SD.mkdir(path);
}

bool HalStorage::exists(const char* path) {
  StorageLock lock;
  return SD.exists(path);
}

bool HalStorage::remove(const char* path) {
  StorageLock lock;
  return SD.remove(path);
}

bool HalStorage::rename(const char* oldPath, const char* newPath) {
  StorageLock lock;
  return SD.rename(oldPath, newPath);
}

bool HalStorage::rmdir(const char* path) {
  StorageLock lock;
  return SD.rmdir(path);
}

bool HalStorage::removeDir(const char* path) {
  // Recursive delete of a directory's contents, then the directory itself
  // (mirrors SDCardManager::removeDir semantics).
  StorageLock lock;
  fs::File dir = SD.open(path);
  if (!dir || !dir.isDirectory()) {
    if (dir) dir.close();
    return false;
  }
  for (fs::File f = dir.openNextFile(); f; f = dir.openNextFile()) {
    std::string child = std::string(path) + "/" + f.name();
    const bool isDir = f.isDirectory();
    f.close();
    if (isDir) {
      if (!removeDir(child.c_str())) return false;
    } else {
      if (!SD.remove(child.c_str())) return false;
    }
  }
  dir.close();
  return SD.rmdir(path);
}

bool HalStorage::openFileForRead(const char* moduleName, const char* path, HalFile& file) {
  StorageLock lock;
  fs::File f = SD.open(path, FILE_READ);
  const bool ok = static_cast<bool>(f);
  if (!ok && Serial) Serial.printf("[%lu] [%s] Failed to open file for reading: %s\n", millis(), moduleName, path);
  file = HalFile(std::make_unique<HalFile::Impl>(std::move(f)));
  return ok;
}

bool HalStorage::openFileForRead(const char* moduleName, const std::string& path, HalFile& file) {
  return openFileForRead(moduleName, path.c_str(), file);
}

bool HalStorage::openFileForRead(const char* moduleName, const String& path, HalFile& file) {
  return openFileForRead(moduleName, path.c_str(), file);
}

bool HalStorage::openFileForWrite(const char* moduleName, const char* path, HalFile& file) {
  StorageLock lock;
  fs::File f = SD.open(path, "w+");  // O_RDWR|O_CREAT|O_TRUNC: builder reads back from its write handle
  const bool ok = static_cast<bool>(f);
  if (!ok && Serial) Serial.printf("[%lu] [%s] Failed to open file for writing: %s\n", millis(), moduleName, path);
  file = HalFile(std::make_unique<HalFile::Impl>(std::move(f)));
  return ok;
}

bool HalStorage::openFileForWrite(const char* moduleName, const std::string& path, HalFile& file) {
  return openFileForWrite(moduleName, path.c_str(), file);
}

bool HalStorage::openFileForWrite(const char* moduleName, const String& path, HalFile& file) {
  return openFileForWrite(moduleName, path.c_str(), file);
}

// HalFile implementation. fs::File on the ESP32 VFS ultimately serializes at
// the driver, but we keep crosspoint's lock discipline so behavior matches.

#define HAL_FILE_WRAPPED_CALL(expr) \
  HalStorage::StorageLock lock;     \
  assert(impl != nullptr);          \
  return expr;

void HalFile::flush() {
  HalStorage::StorageLock lock;
  assert(impl != nullptr);
  impl->file.flush();
}
size_t HalFile::getName(char* name, size_t len) {
  HalStorage::StorageLock lock;
  assert(impl != nullptr);
  const char* n = impl->file.name();  // core 2.x: basename, matching SdFat getName
  if (!n || len == 0) return 0;
  const size_t l = strlen(n);
  const size_t copy = (l < len - 1) ? l : len - 1;
  memcpy(name, n, copy);
  name[copy] = '\0';
  return copy;
}
size_t HalFile::size() { HAL_FILE_WRAPPED_CALL(impl->file.size()) }
size_t HalFile::fileSize() { HAL_FILE_WRAPPED_CALL(impl->file.size()) }
uint64_t HalFile::fileSize64() { HAL_FILE_WRAPPED_CALL(impl->file.size()) }
bool HalFile::seek(size_t pos) { HAL_FILE_WRAPPED_CALL(impl->file.seek(pos)) }
bool HalFile::seek64(uint64_t pos) { HAL_FILE_WRAPPED_CALL(impl->file.seek(static_cast<uint32_t>(pos))) }
bool HalFile::seekCur(int64_t offset) { HAL_FILE_WRAPPED_CALL(impl->file.seek(offset, fs::SeekCur)) }
bool HalFile::seekSet(size_t offset) { HAL_FILE_WRAPPED_CALL(impl->file.seek(offset, fs::SeekSet)) }
int HalFile::available() const { HAL_FILE_WRAPPED_CALL(impl->file.available()) }
size_t HalFile::position() const { HAL_FILE_WRAPPED_CALL(impl->file.position()) }
int HalFile::read(void* buf, size_t count) {
  HAL_FILE_WRAPPED_CALL(impl->file.read(static_cast<uint8_t*>(buf), count))
}
int HalFile::read() { HAL_FILE_WRAPPED_CALL(impl->file.read()) }
size_t HalFile::write(const void* buf, size_t count) {
  HAL_FILE_WRAPPED_CALL(impl->file.write(static_cast<const uint8_t*>(buf), count))
}
size_t HalFile::write(uint8_t b) { HAL_FILE_WRAPPED_CALL(impl->file.write(b)) }
bool HalFile::rename(const char*) {
  // fs::File has no handle-level rename; nothing in the vendored engine calls
  // this (grep-verified) — HalStorage::rename covers path renames.
  return false;
}
bool HalFile::isDirectory() const { HAL_FILE_WRAPPED_CALL(impl->file.isDirectory()) }
void HalFile::rewindDirectory() {
  HalStorage::StorageLock lock;
  assert(impl != nullptr);
  impl->file.rewindDirectory();
}
bool HalFile::close() {
  HalStorage::StorageLock lock;
  assert(impl != nullptr);
  impl->file.close();
  return true;
}
HalFile HalFile::openNextFile() {
  HalStorage::StorageLock lock;
  assert(impl != nullptr);
  return HalFile(std::make_unique<Impl>(impl->file.openNextFile()));
}
bool HalFile::isOpen() const { return impl != nullptr && static_cast<bool>(impl->file); }
HalFile::operator bool() const { return isOpen(); }
