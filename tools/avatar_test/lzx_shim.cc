// LzxDecompress for the test tool: libmspack's lzxd from third_party/mspack,
// with in-memory files (same setup as src/xenia/cpu/lzx.cc).
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C" {
#include "mspack.h"
#include "lzx.h"
}

#include "xenia/ui/avatar/avatar_data.h"

extern "C" void xenia_log(const char* fmt, ...) {
  va_list args;
  va_start(args, fmt);
  std::vfprintf(stderr, fmt, args);
  va_end(args);
  std::fputc('\n', stderr);
}

namespace {
struct MemFile {
  mspack_system sys;
  void* buffer;
  off_t size;
  off_t offset;
};
int MemRead(mspack_file* file, void* buffer, int chars) {
  auto f = reinterpret_cast<MemFile*>(file);
  off_t n = std::min<off_t>(chars, f->size - f->offset);
  std::memcpy(buffer, static_cast<uint8_t*>(f->buffer) + f->offset, size_t(n));
  f->offset += n;
  return int(n);
}
int MemWrite(mspack_file* file, void* buffer, int chars) {
  auto f = reinterpret_cast<MemFile*>(file);
  off_t n = std::min<off_t>(chars, f->size - f->offset);
  std::memcpy(static_cast<uint8_t*>(f->buffer) + f->offset, buffer, size_t(n));
  f->offset += n;
  return int(n);
}
void* MemAlloc(mspack_system*, size_t n) { return std::calloc(n, 1); }
void MemFree(void* p) { std::free(p); }
void MemCopy(void* src, void* dst, size_t n) { std::memcpy(dst, src, n); }
}  // namespace

namespace xe {
namespace ui {
namespace avatar {

bool LzxDecompress(const uint8_t* src, size_t src_size, uint8_t* dst, size_t dst_size,
                   uint32_t window_bytes) {
  int bits = 0;
  while ((1u << bits) < window_bytes) ++bits;
  mspack_system sys = {};
  sys.read = MemRead;
  sys.write = MemWrite;
  sys.alloc = MemAlloc;
  sys.free = MemFree;
  sys.copy = MemCopy;
  MemFile in{sys, const_cast<uint8_t*>(src), off_t(src_size), 0};
  MemFile out{sys, dst, off_t(dst_size), 0};
  lzxd_stream* s = lzxd_init(&sys, reinterpret_cast<mspack_file*>(&in),
                             reinterpret_cast<mspack_file*>(&out), bits, 0, 0x8000,
                             off_t(dst_size), 0);
  if (!s) return false;
  int r = lzxd_decompress(s, off_t(dst_size));
  lzxd_free(s);
  return r == MSPACK_ERR_OK && out.offset == off_t(dst_size);
}

}  // namespace avatar
}  // namespace ui
}  // namespace xe
