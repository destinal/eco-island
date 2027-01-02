// Mod Source recipes -> glb, from the player's own decompiled game files. See recipe.h and
// tools/modsrc/recipe.py (the writer, and the reference decoder this follows op for op).

#include "recipe.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <exception>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>
#include <unordered_map>

#if defined(__GLIBC__)
#include <malloc.h>
#endif

#include "common/log/log.h"
#include "common/util/Timer.h"

#include "third-party/fpng/fpng.h"
#include "third-party/json.hpp"
#include "third-party/stb_image/stb_image.h"
#include "third-party/zstd/lib/zstd.h"

using json = nlohmann::json;
using u8 = uint8_t;

namespace {

constexpr double QP = 1e-4, QU = 1.0 / 65536, QN = 1.0 / 16384;

[[noreturn]] void fail(const std::string& msg) {
  throw std::runtime_error(msg);
}

// (local, 2026-12-30, AI-assisted) lenient retry: a recipe whose game mesh / accessor isn't bit for
// bit the one it was made on (another disc version: black label, PAL...) is tried once more using
// the player's own data as it is, if the sizes still fit (every range check stays). Images and file
// patches stay exact: the images are keyed to the exact game picture, and a patch on another file
// would corrupt it. Set only between recipes (no recipe threads running): resolve_recipes retries
// those one at a time after the others.
struct SourceDiffers : std::runtime_error {
  using std::runtime_error::runtime_error;
};
bool g_lenient = false;
std::atomic<int> g_lenient_hits{0};
void source_differs(const std::string& msg) {
  if (!g_lenient)
    throw SourceDiffers(msg);
  g_lenient_hits++;
}

// ---------------------------------------------------------------- sha1 (source checks)
struct Sha1 {
  uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
  u8 buf[64];
  size_t nbuf = 0;
  uint64_t total = 0;
  static uint32_t rol(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }
  void block(const u8* p) {
    uint32_t w[80];
    for (int i = 0; i < 16; i++)
      w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 |
             p[4 * i + 3];
    for (int i = 16; i < 80; i++)
      w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; i++) {
      uint32_t f, k;
      if (i < 20) {
        f = (b & c) | (~b & d);
        k = 0x5A827999;
      } else if (i < 40) {
        f = b ^ c ^ d;
        k = 0x6ED9EBA1;
      } else if (i < 60) {
        f = (b & c) | (b & d) | (c & d);
        k = 0x8F1BBCDC;
      } else {
        f = b ^ c ^ d;
        k = 0xCA62C1D6;
      }
      uint32_t t = rol(a, 5) + f + e + k + w[i];
      e = d;
      d = c;
      c = rol(b, 30);
      b = a;
      a = t;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
  }
  void update(const void* data, size_t n) {
    const u8* p = (const u8*)data;
    total += n;
    while (n) {
      size_t k = std::min(n, 64 - nbuf);
      memcpy(buf + nbuf, p, k);
      nbuf += k;
      p += k;
      n -= k;
      if (nbuf == 64) {
        block(buf);
        nbuf = 0;
      }
    }
  }
  std::string hex16() {
    uint64_t bits = total * 8;
    u8 pad = 0x80;
    update(&pad, 1);
    u8 z = 0;
    while (nbuf != 56)
      update(&z, 1);
    u8 len[8];
    for (int i = 0; i < 8; i++)
      len[i] = (u8)(bits >> (56 - 8 * i));
    update(len, 8);
    char out[41];
    for (int i = 0; i < 5; i++)
      snprintf(out + 8 * i, 9, "%08x", h[i]);
    return std::string(out, 16);
  }
};

std::string sha16(const void* p, size_t n) {
  Sha1 s;
  s.update(p, n);
  return s.hex16();
}

// ---------------------------------------------------------------- base64
const char* B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string b64_encode(const std::vector<u8>& d) {
  std::string o;
  o.reserve((d.size() + 2) / 3 * 4);
  for (size_t i = 0; i < d.size(); i += 3) {
    uint32_t v =
        d[i] << 16 | (i + 1 < d.size() ? d[i + 1] << 8 : 0) | (i + 2 < d.size() ? d[i + 2] : 0);
    o += B64[(v >> 18) & 63];
    o += B64[(v >> 12) & 63];
    o += i + 1 < d.size() ? B64[(v >> 6) & 63] : '=';
    o += i + 2 < d.size() ? B64[v & 63] : '=';
  }
  return o;
}

std::vector<u8> b64_decode(const std::string& s) {
  int t[256];
  std::fill(t, t + 256, -1);
  for (int i = 0; i < 64; i++)
    t[(u8)B64[i]] = i;
  std::vector<u8> o;
  uint32_t v = 0;
  int bits = 0;
  for (char c : s) {
    if (t[(u8)c] < 0)
      continue;
    v = v << 6 | t[(u8)c];
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      o.push_back((u8)(v >> bits));
    }
  }
  return o;
}

// ---------------------------------------------------------------- glb
struct Glb {
  json js;
  std::vector<u8> bin;
};

Glb read_glb(const fs::path& p) {
  auto data = file_util::read_binary_file(p);
  if (data.size() < 12 || memcmp(data.data(), "glTF", 4) != 0)
    fail(fmt::format("{} is not a glb", p.string()));
  uint32_t total;
  memcpy(&total, data.data() + 8, 4);
  Glb g;
  size_t off = 12;
  while (off + 8 <= std::min<size_t>(total, data.size())) {
    uint32_t ln, typ;
    memcpy(&ln, data.data() + off, 4);
    memcpy(&typ, data.data() + off + 4, 4);
    off += 8;
    if (typ == 0x4E4F534A)
      g.js = json::parse(data.begin() + off, data.begin() + off + ln);
    else if (typ == 0x004E4942)
      g.bin.assign(data.begin() + off, data.begin() + off + ln);
    off += ln;
  }
  return g;
}

int ct_size(int ct) {
  switch (ct) {
    case 5120:
    case 5121:
      return 1;
    case 5122:
    case 5123:
      return 2;
    case 5125:
    case 5126:
      return 4;
  }
  fail(fmt::format("bad componentType {}", ct));
}

int type_nc(const std::string& t) {
  if (t == "SCALAR")
    return 1;
  if (t == "VEC2")
    return 2;
  if (t == "VEC3")
    return 3;
  if (t == "VEC4")
    return 4;
  if (t == "MAT4")
    return 16;
  fail("bad accessor type " + t);
}

struct Acc {
  int ct = 5126, nc = 1, n = 0;
  bool normalized = false;
  std::vector<u8> raw;  // packed rows
  size_t row() const { return (size_t)ct_size(ct) * nc; }
};

Acc accessor(const Glb& g, int ai) {
  const auto& a = g.js["accessors"][ai];
  Acc r;
  r.ct = a["componentType"];
  r.nc = type_nc(a["type"]);
  r.n = a["count"];
  r.normalized = a.value("normalized", false);
  r.raw.assign(r.row() * r.n, 0);
  if (!a.contains("bufferView"))
    return r;
  const auto& bv = g.js["bufferViews"][(int)a["bufferView"]];
  size_t off = bv.value("byteOffset", 0) + a.value("byteOffset", 0);
  size_t stride = bv.value("byteStride", (int)r.row());
  if (r.n && off + stride * (r.n - 1) + r.row() > g.bin.size())
    fail("accessor out of range");
  for (int i = 0; i < r.n; i++)
    memcpy(r.raw.data() + i * r.row(), g.bin.data() + off + stride * i, r.row());
  return r;
}

// one component, as the python reader gives it (normalized ints / max)
double comp(const Acc& a, size_t i) {
  const u8* p = a.raw.data() + i * ct_size(a.ct);
  switch (a.ct) {
    case 5126: {
      float f;
      memcpy(&f, p, 4);
      return f;
    }
    case 5121:
      return a.normalized ? (double)(float)((float)p[0] / 255.f) : p[0];
    case 5120:
      return a.normalized ? (double)(float)((float)(int8_t)p[0] / 127.f) : (int8_t)p[0];
    case 5123: {
      uint16_t v;
      memcpy(&v, p, 2);
      return a.normalized ? (double)(float)((float)v / 65535.f) : v;
    }
    case 5122: {
      int16_t v;
      memcpy(&v, p, 2);
      return a.normalized ? (double)(float)((float)v / 32767.f) : v;
    }
    case 5125: {
      uint32_t v;
      memcpy(&v, p, 4);
      return v;
    }
  }
  return 0;
}

int64_t icomp(const Acc& a, size_t i) {
  const u8* p = a.raw.data() + i * ct_size(a.ct);
  switch (a.ct) {
    case 5121:
      return p[0];
    case 5120:
      return (int8_t)p[0];
    case 5123: {
      uint16_t v;
      memcpy(&v, p, 2);
      return v;
    }
    case 5122: {
      int16_t v;
      memcpy(&v, p, 2);
      return v;
    }
    case 5125: {
      uint32_t v;
      memcpy(&v, p, 4);
      return v;
    }
  }
  fail("integer accessor expected");
}

std::map<int, std::vector<u8>> images(const Glb& g) {
  std::map<int, std::vector<u8>> out;
  if (!g.js.contains("images"))
    return out;
  for (int i = 0; i < (int)g.js["images"].size(); i++) {
    const auto& im = g.js["images"][i];
    if (im.contains("bufferView")) {
      const auto& bv = g.js["bufferViews"][(int)im["bufferView"]];
      size_t o = bv.value("byteOffset", 0), n = bv["byteLength"];
      out[i].assign(g.bin.begin() + o, g.bin.begin() + o + n);
    } else if (im.contains("uri")) {
      std::string u = im["uri"];
      if (u.rfind("data:", 0) == 0)
        out[i] = b64_decode(u.substr(u.find(',') + 1));
    }
  }
  return out;
}

void put_f32(std::vector<u8>& out, double v);

// the player's decompiler output + the game primitives read from it so far (shared by the recipes,
// which may run in parallel: the prims map is only used through the locked calls)
class SrcFiles {
 public:
  explicit SrcFiles(fs::path root) : m_root(std::move(root)) {}
  const fs::path& root() const { return m_root; }

  // the vertices of one game primitive (as floats) + the hash the recipe checks; kept for the whole
  // run, so each game file is read once, not once per group that uses it
  struct PrimVtx {
    std::vector<float> P, U, N;
    std::string hash;
  };
  using PrimMap = std::unordered_map<std::string, std::shared_ptr<const PrimVtx>>;
  static std::string prim_key(const std::string& rel, int m, int p) {
    return fmt::format("{}|{}|{}", rel, m, p);
  }
  bool has_prim(const std::string& k) {
    std::lock_guard<std::mutex> l(m_pm);
    return m_prims.count(k) != 0;
  }
  // never removed, so the pointer stays good for the whole run
  const PrimVtx* find_prim(const std::string& k) {
    std::lock_guard<std::mutex> l(m_pm);
    auto it = m_prims.find(k);
    return it == m_prims.end() ? nullptr : it->second.get();
  }
  void add_prims(PrimMap&& got) {
    std::lock_guard<std::mutex> l(m_pm);
    for (auto& kv : got)
      m_prims.emplace(kv.first, std::move(kv.second));
  }

 private:
  fs::path m_root;
  std::mutex m_pm;
  // many game primitives share one vertex block (accessor): those share one PrimVtx
  PrimMap m_prims;
};

void extract_prims(const Glb& sg,
                   const std::string& rel,
                   const std::vector<std::pair<int, int>>& want,
                   SrcFiles::PrimMap& prims) {
  using PrimVtx = SrcFiles::PrimVtx;
  std::map<std::tuple<int, int, int>, std::shared_ptr<const PrimVtx>> by_acc;
  for (const auto& [m, pi] : want) {
    auto k = SrcFiles::prim_key(rel, m, pi);
    if (prims.count(k))
      continue;
    const auto& prim = sg.js["meshes"][m]["primitives"][pi];
    const auto& at = prim["attributes"];
    std::tuple<int, int, int> ak{at["POSITION"].get<int>(), at.value("TEXCOORD_0", -1),
                                 at.value("NORMAL", -1)};
    if (auto it = by_acc.find(ak); it != by_acc.end()) {
      prims.emplace(k, it->second);
      continue;
    }
    auto pa = accessor(sg, at["POSITION"]);
    auto ua = accessor(sg, at["TEXCOORD_0"]);
    PrimVtx pv;
    std::vector<u8> hb2;
    for (size_t i = 0; i < (size_t)pa.n * 3; i++)
      put_f32(hb2, comp(pa, i));
    for (size_t i = 0; i < (size_t)ua.n * 2; i++)
      put_f32(hb2, comp(ua, i));
    pv.hash = sha16(hb2.data(), hb2.size());
    for (size_t i = 0; i < (size_t)pa.n * 3; i++)
      pv.P.push_back((float)comp(pa, i));
    for (size_t i = 0; i < (size_t)ua.n * 2; i++)
      pv.U.push_back((float)comp(ua, i));
    if (at.contains("NORMAL")) {
      auto na = accessor(sg, at["NORMAL"]);
      for (size_t i = 0; i < (size_t)na.n * 3; i++)
        pv.N.push_back((float)comp(na, i));
    } else {
      pv.N.assign((size_t)pa.n * 3, 0.f);
    }
    auto sp = std::make_shared<const PrimVtx>(std::move(pv));
    by_acc.emplace(ak, sp);
    prims.emplace(k, std::move(sp));
  }
}

// hand freed memory back to the system (glibc keeps it in per-thread pools otherwise)
void give_back_memory() {
#if defined(__GLIBC__)
  malloc_trim(0);
#endif
}

// a read game file (its glTF JSON parsed) can take a few hundred MB: at most this many at once in
// the whole process, however many recipes / threads run (OG_RCP_OPEN), so the memory stays that of
// a few files
class OpenSlot {
 public:
  OpenSlot() {
    std::unique_lock<std::mutex> l(m());
    cv().wait(l, [] { return used() < cap(); });
    used()++;
  }
  ~OpenSlot() {
    {
      std::lock_guard<std::mutex> l(m());
      used()--;
    }
    cv().notify_one();
  }
  OpenSlot(const OpenSlot&) = delete;
  OpenSlot& operator=(const OpenSlot&) = delete;

 private:
  static std::mutex& m() {
    static std::mutex x;
    return x;
  }
  static std::condition_variable& cv() {
    static std::condition_variable x;
    return x;
  }
  static int& used() {
    static int x = 0;
    return x;
  }
  static int cap() {
    static int x = [] {
      const char* e = getenv("OG_RCP_OPEN");
      return e ? std::max(1, atoi(e)) : 6;
    }();
    return x;
  }
};

int rcp_threads() {
  if (const char* e = getenv("OG_RCP_THREADS"))
    return std::max(1, atoi(e));
  return (int)std::clamp(std::thread::hardware_concurrency(), 1u, 16u);
}

// f(i) for i in [0, n) on rcp_threads() threads; the first exception is rethrown here
template <typename F>
void par_for(size_t n, F f) {
  std::atomic<size_t> next{0};
  std::exception_ptr err;
  std::mutex em;
  auto work = [&]() {
    for (size_t i; (i = next++) < n;) {
      try {
        f(i);
      } catch (...) {
        std::lock_guard<std::mutex> l(em);
        if (!err)
          err = std::current_exception();
        next = n;
      }
    }
  };
  int nt = (int)std::min<size_t>(rcp_threads(), n);
  std::vector<std::thread> th;
  for (int t = 1; t < nt; t++)
    th.emplace_back(work);
  work();
  for (auto& t : th)
    t.join();
  if (err)
    std::rethrow_exception(err);
}

// ------------------------------------------------- blob arrays: [at, nbytes, dtype, shape]
struct Arr {
  enum T { F64, F32, I64, I32, U32, I16, U16, I8, U8 };
  const u8* p = nullptr;
  size_t nbytes = 0;
  std::string dt;
  T t = U8;
  size_t sz = 1;
  void set_type(const std::string& d) {
    dt = d;
    static const std::pair<const char*, std::pair<T, size_t>> k[] = {
        {"float64", {F64, 8}}, {"float32", {F32, 4}}, {"int64", {I64, 8}},
        {"int32", {I32, 4}},   {"uint32", {U32, 4}},  {"int16", {I16, 2}},
        {"uint16", {U16, 2}},  {"int8", {I8, 1}},     {"uint8", {U8, 1}}};
    for (const auto& [n, v] : k)
      if (d == n) {
        t = v.first;
        sz = v.second;
        return;
      }
    fail("bad recipe dtype " + d);
  }
  size_t count() const { return nbytes / sz; }
  size_t item() const { return sz; }
  template <typename X>
  X rd(size_t i) const {
    X v;
    memcpy(&v, p + i * sizeof(X), sizeof(X));
    return v;
  }
  double f(size_t i) const {
    if (t == F64)
      return rd<double>(i);
    if (t == F32)
      return rd<float>(i);
    return (double)i64(i);
  }
  int64_t i64(size_t i) const {
    switch (t) {
      case I64:
        return rd<int64_t>(i);
      case I32:
        return rd<int32_t>(i);
      case U32:
        return rd<uint32_t>(i);
      case I16:
        return rd<int16_t>(i);
      case U16:
        return rd<uint16_t>(i);
      case I8:
        return rd<int8_t>(i);
      case U8:
        return rd<uint8_t>(i);
      default:
        return (int64_t)f(i);
    }
  }
};

Arr get_arr(const std::vector<u8>& blob, const json& spec) {
  Arr a;
  size_t at = spec[0], n = spec[1];
  if (at + n > blob.size())
    fail("recipe blob out of range");
  a.p = blob.data() + at;
  a.nbytes = n;
  a.set_type(spec[2]);
  return a;
}

std::vector<u8> zstd_all(const u8* p, size_t n) {
  auto sz = ZSTD_getFrameContentSize(p, n);
  if (sz == ZSTD_CONTENTSIZE_ERROR || sz == ZSTD_CONTENTSIZE_UNKNOWN)
    fail("recipe: bad zstd frame");
  std::vector<u8> out(sz);
  auto r = ZSTD_decompress(out.data(), sz, p, n);
  if (ZSTD_isError(r) || r != sz)
    fail("recipe: zstd error");
  return out;
}

// ---------------------------------------------------------------- images
// RGBA pixels through a recipe colour map (sorted source colours -> ours)
void lut_pixels(std::vector<u8>& rgba, const json& lut) {
  std::vector<uint32_t> u = lut[0].get<std::vector<uint32_t>>();
  std::vector<uint32_t> v = lut[1].get<std::vector<uint32_t>>();
  for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
    u8* q = rgba.data() + i;
    uint32_t k = (uint32_t)q[0] << 24 | (uint32_t)q[1] << 16 | (uint32_t)q[2] << 8 | q[3];
    auto it = std::lower_bound(u.begin(), u.end(), k);
    if (it == u.end() || *it != k)
      fail("a game image differs from the one the recipe was made on (other game version?)");
    uint32_t o = v[it - u.begin()];
    q[0] = o >> 24;
    q[1] = (o >> 16) & 255;
    q[2] = (o >> 8) & 255;
    q[3] = o & 255;
  }
}

std::vector<u8> decode_rgba(const std::vector<u8>& png, int& w, int& h) {
  int c;
  u8* px = stbi_load_from_memory(png.data(), (int)png.size(), &w, &h, &c, 4);
  if (!px)
    fail("game image would not load");
  std::vector<u8> rgba(px, px + (size_t)w * h * 4);
  stbi_image_free(px);
  return rgba;
}

std::vector<u8> encode_png(const std::vector<u8>& rgba, int w, int h) {
  std::vector<u8> out;
  if (!fpng::fpng_encode_image_to_memory(rgba.data(), w, h, 4, out))
    fail("png encode failed");
  return out;
}

// game file -> its images (a decompiler png: [0] = the file)
using ImgCache = std::map<std::string, std::map<int, std::vector<u8>>>;

// the source images of these img ops into the cache, each game file read once (in parallel), so
// building the images after can run in parallel too (src_image only looks up)
void preload_images(SrcFiles& files, ImgCache& cache, const std::vector<const json*>& ops) {
  std::map<std::string, bool> want;  // file -> is a decompiler png (textures/<tpage>/<name>.png)
  auto add = [&](const json& src) {
    std::string rel = src[0];
    if (!cache.count(rel))
      want[rel] = src.size() == 1;
  };
  for (const json* op : ops) {
    if (op->contains("pick")) {
      for (const auto& s : (*op)["pick"]["srcs"])
        add(s);
    } else {
      add((*op)["src"]);
    }
  }
  std::vector<std::pair<std::string, bool>> todo(want.begin(), want.end());
  std::mutex m;
  par_for(todo.size(), [&](size_t i) {
    const auto& [rel, png] = todo[i];
    std::map<int, std::vector<u8>> got;
    if (png) {
      got[0] = file_util::read_binary_file(files.root() / rel);
    } else {
      auto path = files.root() / rel;
      if (!fs::exists(path))
        fail(fmt::format("game file {} is missing: run the decompile of your own ISO first", rel));
      OpenSlot slot;
      got = images(read_glb(path));
    }
    std::lock_guard<std::mutex> l(m);
    cache[rel] = std::move(got);
  });
}

const std::vector<u8>& src_image(const ImgCache& cache, const json& src) {
  std::string rel = src[0];
  auto f = cache.find(rel);
  if (f == cache.end())
    fail(fmt::format("internal: game file {} was not loaded", rel));
  int ii = src.size() == 1 ? 0 : src[1].get<int>();
  auto it = f->second.find(ii);
  if (it == f->second.end())
    fail(fmt::format("game file {} has no image {}", rel, ii));
  return it->second;
}

// a "pick" image (imgsrc.py pick_encode): every pixel is a game pixel (an index into a palette of
// positions in the concatenated source images) plus a residual, both stored in an order shuffled by
// a key made from the source pixels: the recipe holds no picture without the player's own game
// files
uint64_t mix64(uint64_t z) {
  z ^= z >> 30;
  z *= 0xBF58476D1CE4E5B9ull;
  z ^= z >> 27;
  z *= 0x94D049BB133111EBull;
  return z ^ (z >> 31);
}

std::vector<u8> build_pick(const ImgCache& cache, const json& pk, const std::vector<u8>& blob) {
  constexpr uint64_t G = 0x9E3779B97F4A7C15ull;
  std::vector<u8> flat;
  for (const auto& s : pk["srcs"]) {
    int w, h;
    auto px = decode_rgba(src_image(cache, s), w, h);
    flat.insert(flat.end(), px.begin(), px.end());
  }
  size_t N = flat.size() / 4;
  uint64_t tot = 0;
  for (size_t i = 0; i < N; i++) {
    const u8* q = &flat[i * 4];
    uint64_t v = (uint64_t)q[0] | (uint64_t)q[1] << 8 | (uint64_t)q[2] << 16 | (uint64_t)q[3] << 24;
    tot += mix64(v + ((uint64_t)i << 32) + G);
  }
  int w = pk["w"], h = pk["h"];
  uint64_t key = mix64(tot ^ ((uint64_t)w << 32 | (uint64_t)h));
  if (fmt::format("{:016x}", mix64(mix64(key ^ 0x5EED5EEDull))) != pk["chk"].get<std::string>())
    fail("a game image differs from the one the recipe was made on (other game version?)");
  size_t n = (size_t)w * h;
  // the order of the keys, ties by position (= a stable sort of the positions by key); sorting
  // (key, position) pairs in place is several times faster than sorting positions that look their
  // keys up
  std::vector<std::pair<uint64_t, uint32_t>> kp(n);
  for (size_t t = 0; t < n; t++)
    kp[t] = {mix64(key + (uint64_t)(t + 1) * G), (uint32_t)t};
  std::sort(kp.begin(), kp.end());
  std::vector<uint32_t> perm(n);
  for (size_t t = 0; t < n; t++)
    perm[t] = kp[t].second;
  std::vector<std::pair<uint64_t, uint32_t>>().swap(kp);
  Arr pal = get_arr(blob, pk["pal"]), idx = get_arr(blob, pk["idx"]),
      res = get_arr(blob, pk["res"]);
  if (idx.count() != n || res.nbytes != n * 4)
    fail("recipe pick image has the wrong size");
  std::vector<u8> out(n * 4);
  for (size_t t = 0; t < n; t++) {
    size_t pi = (size_t)idx.i64(t);
    if (pi >= pal.count())
      fail("recipe pick index out of range");
    size_t sp = (size_t)pal.i64(pi);
    if (sp >= N)
      fail("recipe pick palette out of range");
    for (int c = 0; c < 4; c++)
      out[(size_t)perm[t] * 4 + c] = (u8)(flat[sp * 4 + c] + res.p[t * 4 + c]);
  }
  return encode_png(out, w, h);
}

// an "img" op: the game image, its colour map, then (images painted from a game image) the
// residual, per channel mod 256 on the source nearest-resampled to the residual's size
std::vector<u8> build_img(const ImgCache& cache, const json& op, const std::vector<u8>& blob) {
  if (op.contains("pick"))
    return build_pick(cache, op["pick"], blob);
  const std::vector<u8>& png = src_image(cache, op["src"]);
  if (!op.contains("lut") && !op.contains("res"))
    return png;
  int w, h;
  std::vector<u8> a = decode_rgba(png, w, h);
  if (op.contains("res")) {
    const json& spec = op["res"];
    int rh = spec[3][0], rw = spec[3][1];
    Arr r = get_arr(blob, spec);
    if (r.nbytes != (size_t)rw * rh * 4)
      fail("recipe image residual has the wrong size");
    std::vector<u8> b((size_t)rw * rh * 4);
    for (int y = 0; y < rh; y++) {
      int sy = (int)(((int64_t)y * h) / rh);
      for (int x = 0; x < rw; x++) {
        int sx = (int)(((int64_t)x * w) / rw);
        memcpy(&b[((size_t)y * rw + x) * 4], &a[((size_t)sy * w + sx) * 4], 4);
      }
    }
    if (op.contains("lut"))
      lut_pixels(b, op["lut"]);
    for (size_t i = 0; i < b.size(); i++)
      b[i] = (u8)(b[i] + r.p[i]);
    return encode_png(b, rw, rh);
  }
  lut_pixels(a, op["lut"]);
  return encode_png(a, w, h);
}

void put_f32(std::vector<u8>& out, double v) {
  float f = (float)v;
  u8 b[4];
  memcpy(b, &f, 4);
  out.insert(out.end(), b, b + 4);
}

bool inv3(const double m[3][3], double o[3][3]) {
  double det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) -
               m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
               m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
  if (det == 0)
    return false;
  double id = 1.0 / det;
  o[0][0] = (m[1][1] * m[2][2] - m[1][2] * m[2][1]) * id;
  o[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) * id;
  o[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) * id;
  o[1][0] = (m[1][2] * m[2][0] - m[1][0] * m[2][2]) * id;
  o[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) * id;
  o[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) * id;
  o[2][0] = (m[1][0] * m[2][1] - m[1][1] * m[2][0]) * id;
  o[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) * id;
  o[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) * id;
  return true;
}

}  // namespace

struct VtxOut {
  std::vector<u8> po, uo, no;
  bool has_n = false;
};

// one vtx op -> its position / uv / normal views. Thread safe: reads the prims (loaded before), the
// op and the blob only.
VtxOut compute_vtx(SrcFiles& files, const json& op, const std::vector<u8>& blob) {
  // the source group = the listed game primitives one after another (looked up in place, not
  // copied)
  std::vector<const SrcFiles::PrimVtx*> gp;
  std::vector<size_t> off{0};
  for (const auto& g : op["group"]) {
    const SrcFiles::PrimVtx* pp =
        files.find_prim(SrcFiles::prim_key(g[0], g[1].get<int>(), g[2].get<int>()));
    if (!pp)
      fail("recipe: game primitive not loaded");
    const auto& pv = *pp;
    if (pv.hash != g[3].get<std::string>())
      source_differs(fmt::format("game file {} mesh {} differs from the one the recipe was made on",
                                 g[0].get<std::string>(), g[1].get<int>()));
    gp.push_back(&pv);
    off.push_back(off.back() + pv.P.size() / 3);
  }
  Arr piece = get_arr(blob, op["piece"]), ref = get_arr(blob, op["ref"]),
      AF = get_arr(blob, op["aff"]);
  Arr rp = get_arr(blob, op["rp"]), ru = get_arr(blob, op["ru"]);
  bool has_n = op.contains("rn");
  Arr rn;
  if (has_n)
    rn = get_arr(blob, op["rn"]);
  size_t nv = ref.count(), npc = AF.count() / 12;
  std::vector<std::array<std::array<double, 3>, 3>> invt(npc);
  if (has_n) {
    for (size_t k = 0; k < npc; k++) {
      double m[3][3], o[3][3];
      for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
          m[i][j] = AF.f(k * 12 + i * 4 + j);
      if (!inv3(m, o))
        fail("recipe: singular piece");
      for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
          invt[k][i][j] = o[j][i];
    }
  }
  std::vector<u8> po, uo, no;
  size_t nsrc = off.back();
  for (size_t v = 0; v < nv; v++) {
    int64_t s = ref.i64(v), k = piece.i64(v);
    if (s < 0 || (size_t)s >= nsrc || k < 0 || (size_t)k >= npc)
      fail("recipe vertex out of range");
    size_t gi = (size_t)(std::upper_bound(off.begin(), off.end(), (size_t)s) - off.begin()) - 1;
    const auto& SP = gp[gi]->P;
    const auto& SU = gp[gi]->U;
    const auto& SN = gp[gi]->N;
    size_t ls = (size_t)s - off[gi];
    for (int i = 0; i < 3; i++) {
      double x = 0;
      for (int j = 0; j < 3; j++)
        x += AF.f(k * 12 + i * 4 + j) * (double)SP[ls * 3 + j];
      put_f32(po, x + AF.f(k * 12 + i * 4 + 3) + rp.f(v * 3 + i) * QP);
    }
    for (int i = 0; i < 2; i++)
      put_f32(uo, (double)SU[ls * 2 + i] + ru.f(v * 2 + i) * QU);
    if (has_n) {
      double n[3], L = 0;
      for (int i = 0; i < 3; i++) {
        n[i] = 0;
        for (int j = 0; j < 3; j++)
          n[i] += invt[k][i][j] * (double)SN[ls * 3 + j];
        L += n[i] * n[i];
      }
      L = std::max(std::sqrt(L), 1e-12);
      for (int i = 0; i < 3; i++)
        put_f32(no, n[i] / L + rn.f(v * 3 + i) * QN);
    }
  }
  VtxOut r;
  r.po = std::move(po);
  r.uo = std::move(uo);
  r.no = std::move(no);
  r.has_n = has_n;
  return r;
}

void resolve_recipe(const fs::path& recipe, const fs::path& out_glb, SrcFiles& files) {
  auto data = file_util::read_binary_file(recipe);
  if (data.size() < 16 || memcmp(data.data(), "JAKRCP1\0", 8) != 0)
    fail(recipe.string() + " is not a recipe");
  uint32_t lh, lb;
  memcpy(&lh, data.data() + 8, 4);
  memcpy(&lb, data.data() + 12, 4);
  if (16ull + lh + lb > data.size())
    fail("recipe truncated");
  auto hb = zstd_all(data.data() + 16, lh);
  json hdr = json::parse(hb.begin(), hb.end());
  auto blob = zstd_all(data.data() + 16 + lh, lb);
  std::vector<u8>().swap(data);  // the packed recipe is not needed any more
  std::vector<u8>().swap(hb);
  std::string kind = hdr.value("kind", "glb");
  if (kind != "glb") {
    std::vector<u8> out;
    if (kind == "png") {  // a texture painted from a game texture
      ImgCache imgcache;
      preload_images(files, imgcache, {&hdr["img"]});
      out = build_img(imgcache, hdr["img"], blob);
    } else if (kind == "patch") {  // a game file with a few bytes changed (renamed art groups)
      std::string src = hdr["src"];
      // "iso:MUS/X.MUS" = a file of the player's extracted ISO (music banks), else decompiler
      // output
      auto sp = src.rfind("iso:", 0) == 0
                    ? file_util::get_iso_dir_for_game(GameVersion::Jak1) / src.substr(4)
                    : files.root() / src;
      if (!fs::exists(sp))
        fail("your game files have no " + src);
      out = file_util::read_binary_file(sp);
      if (sha16(out.data(), out.size()) != hdr["hash"].get<std::string>())
        fail(src + " differs from the one the recipe was made on (other game version?)");
      for (const auto& e : hdr["edits"]) {
        size_t o = e[0];
        std::string hx = e[1];
        if (o + hx.size() / 2 > out.size())
          out.resize(o + hx.size() / 2);
        for (size_t i = 0; i + 1 < hx.size(); i += 2)
          out[o + i / 2] = (u8)std::stoi(hx.substr(i, 2), nullptr, 16);
      }
      out.resize((size_t)hdr["size"]);
    } else {
      fail("unknown recipe kind " + kind);
    }
    auto tmp = out_glb;
    tmp += ".part";
    file_util::write_binary_file(tmp, out.data(), out.size());
    fs::rename(tmp, out_glb);
    return;
  }
  json& js = hdr["gltf"];
  const json& views = hdr["views"];
  // read each game file the vertex ops use once, in file order
  {
    std::map<std::string, std::vector<std::pair<int, int>>> need;
    for (const auto& op : views)
      if (op["op"] == "vtx")
        for (const auto& g : op["group"])
          if (!files.has_prim(SrcFiles::prim_key(g[0], g[1].get<int>(), g[2].get<int>())))
            need[g[0]].emplace_back(g[1].get<int>(), g[2].get<int>());
    std::vector<std::pair<std::string, std::vector<std::pair<int, int>>>> nv(need.begin(),
                                                                             need.end());
    par_for(nv.size(), [&](size_t i) {
      const auto& [rel, want] = nv[i];
      auto path = files.root() / rel;
      if (!fs::exists(path))
        fail(fmt::format("game file {} is missing: run the decompile of your own ISO first", rel));
      OpenSlot slot;
      Glb g = read_glb(path);
      SrcFiles::PrimMap got;
      extract_prims(g, rel, want, got);
      files.add_prims(std::move(got));
    });
  }
  // every accessor the copy / remap / runs ops read, each game file read once (in parallel): a big
  // recipe reads thousands of accessors from a few dozen files, too many for the file cache to keep
  std::map<std::pair<std::string, int>, Acc> accs;
  {
    std::map<std::string, std::set<int>> need;
    std::set<std::string> pool_kinds;
    for (const auto& op : views) {
      const std::string k = op["op"];
      if (k == "copy" || k == "remap")
        need[op["src"][0]].insert(op["src"][1].get<int>());
      else if (k == "runs")
        pool_kinds.insert(op["kind"].get<std::string>());
    }
    for (const auto& pk : pool_kinds)
      for (const auto& s : hdr["pools"][pk])
        need[s[0]].insert(s[1].get<int>());
    std::vector<std::pair<std::string, std::set<int>>> nv(need.begin(), need.end());
    std::mutex am;
    par_for(nv.size(), [&](size_t i) {
      const auto& [rel, want] = nv[i];
      auto path = files.root() / rel;
      if (!fs::exists(path))
        fail(fmt::format("game file {} is missing: run the decompile of your own ISO first", rel));
      OpenSlot slot;
      Glb g = read_glb(path);
      std::vector<std::pair<int, Acc>> got;
      for (int ai : want)
        got.emplace_back(ai, accessor(g, ai));
      std::lock_guard<std::mutex> l(am);
      for (auto& [ai, a] : got)
        accs.emplace(std::make_pair(rel, ai), std::move(a));
    });
  }
  auto acc = [&](const json& rel, const json& ai) -> const Acc& {
    return accs.at(std::make_pair(rel.get<std::string>(), ai.get<int>()));
  };
  Timer tprof;
  std::map<std::string, double> prof;
  // every image (the glTF's and the img views), in parallel; the same image twice is built once
  std::map<std::string, std::vector<u8>> img_done;   // op (as json text) -> png
  std::unordered_map<size_t, std::string> img_view;  // img view -> its op text
  {
    std::vector<const json*> ops;
    if (hdr.contains("images"))
      for (const auto& op : hdr["images"])
        ops.push_back(&op);
    for (size_t vi = 0; vi < views.size(); vi++)
      if (views[vi]["op"] == "img") {
        ops.push_back(&views[vi]);
        img_view[vi] = views[vi].dump();
      }
    ImgCache imgcache;
    preload_images(files, imgcache, ops);
    std::vector<std::pair<std::string, const json*>> todo;
    for (const json* op : ops) {
      auto k = op->dump();
      if (!img_done.count(k)) {
        img_done[k];
        todo.emplace_back(k, op);
      }
    }
    std::vector<std::vector<u8>> res(todo.size());
    par_for(todo.size(), [&](size_t i) { res[i] = build_img(imgcache, *todo[i].second, blob); });
    for (size_t i = 0; i < todo.size(); i++)
      img_done[todo[i].first] = std::move(res[i]);
  }
  if (hdr.contains("images")) {
    for (auto& [k, op] : hdr["images"].items())
      js["images"][std::stoi(k)]["uri"] =
          "data:image/png;base64," + b64_encode(img_done.at(op.dump()));
  }

  std::map<std::string, std::pair<std::vector<u8>, size_t>> pools;  // kind -> rows, row bytes
  std::vector<std::vector<u8>> parts(views.size());
  std::vector<bool> have(views.size(), false);
  auto set_part = [&](size_t vi, std::vector<u8> p) {
    parts.at(vi) = std::move(p);
    have.at(vi) = true;
  };

  prof["images"] = tprof.getSeconds();
  Timer tv;
  std::unordered_map<size_t, VtxOut> vtx_out;
  {
    std::vector<size_t> vv;
    for (size_t vi = 0; vi < views.size(); vi++)
      if (views[vi]["op"] == "vtx")
        vv.push_back(vi);
    std::vector<VtxOut> res(vv.size());
    std::vector<double> tt(vv.size());
    par_for(vv.size(), [&](size_t i) {
      Timer t1;
      res[i] = compute_vtx(files, views[vv[i]], blob);
      tt[i] = t1.getSeconds();
    });
    if (getenv("OG_RCP_PROF")) {
      std::vector<size_t> ord(vv.size());
      for (size_t i = 0; i < ord.size(); i++)
        ord[i] = i;
      std::sort(ord.begin(), ord.end(), [&](size_t x, size_t y) { return tt[x] > tt[y]; });
      for (size_t q = 0; q < std::min<size_t>(5, ord.size()); q++)
        lg::info("  vtx view {}: {:.2f} s, {} group prims, {} bytes out", vv[ord[q]], tt[ord[q]],
                 views[vv[ord[q]]]["group"].size(), res[ord[q]].po.size());
    }
    for (size_t i = 0; i < vv.size(); i++)
      vtx_out[vv[i]] = std::move(res[i]);
  }
  prof["vtx (parallel)"] = tv.getSeconds();
  for (size_t vi = 0; vi < views.size(); vi++) {
    const json& op = views[vi];
    const std::string kind = op["op"];
    Timer top;
    if (kind == "lit") {
      size_t at = op["at"], n = op["n"];
      if (at + n > blob.size())
        fail("recipe blob out of range");
      set_part(vi, std::vector<u8>(blob.begin() + at, blob.begin() + at + n));
    } else if (kind == "img") {
      set_part(vi, img_done.at(img_view.at(vi)));
    } else if (kind == "copy") {
      set_part(vi, acc(op["src"][0], op["src"][1]).raw);
    } else if (kind == "remap") {
      const Acc& a = acc(op["src"][0], op["src"][1]);
      size_t n = (size_t)a.n * a.nc;
      std::vector<int64_t> sx(n);
      for (size_t i = 0; i < n; i++)
        sx[i] = icomp(a, i);
      if (sha16(sx.data(), n * 8) != op["hash"].get<std::string>())
        source_differs(
            fmt::format("game file {} accessor {} differs from the one the recipe was made on",
                        op["src"][0].get<std::string>(), op["src"][1].get<int>()));
      std::unordered_map<int64_t, int64_t> lut;
      for (const auto& pr : op["map"])
        lut[pr[0].get<int64_t>()] = pr[1].get<int64_t>();
      int ct = op["ct"], cs = ct_size(ct);
      std::vector<u8> out(n * cs);
      for (size_t i = 0; i < n; i++) {
        auto lit = lut.find(sx[i]);
        if (lit == lut.end())
          fail(fmt::format("game file {} accessor {} has a value the recipe doesn't know",
                           op["src"][0].get<std::string>(), op["src"][1].get<int>()));
        int64_t v = lit->second;
        memcpy(out.data() + i * cs, &v, cs);  // little endian: low bytes
      }
      set_part(vi, std::move(out));
    } else if (kind == "runs") {
      std::string pk = op["kind"];
      if (!pools.count(pk)) {
        std::vector<u8> rows;
        size_t rb = 0;
        for (const auto& s : hdr["pools"][pk]) {
          const Acc& a = acc(s[0], s[1]);
          if (sha16(a.raw.data(), a.raw.size()) != s[2].get<std::string>())
            source_differs(
                fmt::format("game file {} accessor {} differs from the one the recipe was made on",
                            s[0].get<std::string>(), s[1].get<int>()));
          rows.insert(rows.end(), a.raw.begin(), a.raw.end());
          rb = a.row();
        }
        pools[pk] = {std::move(rows), rb};
      }
      const auto& [P, rb] = pools[pk];
      size_t nrows = P.size() / std::max<size_t>(rb, 1);
      Arr lit = get_arr(blob, op["lit"]);
      Arr runs = get_arr(blob, op["runs"]);
      Arr nidx, ndel;
      if (op.value("nnear", 0) > 0) {
        nidx = get_arr(blob, op["nidx"]);
        ndel = get_arr(blob, op["ndel"]);
      }
      std::vector<u8> out;
      size_t li = 0, ni = 0, nc = rb / 4;
      for (size_t r = 0; 2 * r + 1 < runs.count(); r++) {
        int64_t st = runs.i64(2 * r), n = runs.i64(2 * r + 1);
        if (st == -2) {
          for (int64_t j = 0; j < n; j++, ni++) {
            int64_t k = nidx.i64(ni);
            bool neg = k < 0;
            size_t row = neg ? ~k : k;
            if (row >= nrows)
              fail("recipe row out of range");
            for (size_t c = 0; c < nc; c++) {
              float f;
              memcpy(&f, P.data() + row * rb + 4 * c, 4);
              if (neg)
                f = -f;
              int32_t bits;
              memcpy(&bits, &f, 4);
              int32_t q = (int32_t)(uint32_t)((int64_t)bits + ndel.i64(ni * nc + c));
              u8 b[4];
              memcpy(b, &q, 4);
              out.insert(out.end(), b, b + 4);
            }
          }
        } else if (st < 0) {
          size_t nb = (size_t)n * rb;
          if (li + nb > lit.nbytes)
            fail("recipe literal rows out of range");
          out.insert(out.end(), lit.p + li, lit.p + li + nb);
          li += nb;
        } else {
          if ((size_t)(st + n) > nrows)
            fail("recipe row out of range");
          out.insert(out.end(), P.begin() + st * rb, P.begin() + (st + n) * rb);
        }
      }
      set_part(vi, std::move(out));
    } else if (kind == "vtx") {
      auto& r = vtx_out[vi];
      auto po = std::move(r.po), uo = std::move(r.uo), no = std::move(r.no);
      bool has_n = r.has_n;
      int mi = op["prim"][0], pi = op["prim"][1];
      const auto& at = js["meshes"][mi]["primitives"][pi]["attributes"];
      set_part(vi, std::move(po));
      set_part(js["accessors"][at["TEXCOORD_0"].get<int>()]["bufferView"].get<int>(),
               std::move(uo));
      if (has_n)
        set_part(js["accessors"][at["NORMAL"].get<int>()]["bufferView"].get<int>(), std::move(no));
    } else if (kind == "vtx-part") {
      // filled by its vtx
    } else {
      fail("recipe op " + kind + " unknown (a newer recipe? update the mod's tools)");
    }
    prof[kind] += top.getSeconds();
  }
  Timer tlay;
  // free what the ops needed before the output is laid out (keeps the peak memory down)
  std::vector<u8>().swap(blob);
  accs.clear();
  img_done.clear();

  // lay the views out as the glTF JSON says (offsets kept; a view of another size is appended)
  std::vector<u8> binc((size_t)js["buffers"][0]["byteLength"], 0);
  for (size_t vi = 0; vi < js["bufferViews"].size(); vi++) {
    if (!have[vi])
      fail(
          fmt::format("bufferView {}: nothing built ({})", vi, views[vi]["op"].get<std::string>()));
    auto& bv = js["bufferViews"][vi];
    std::vector<u8> p = std::move(parts[vi]);  // freed once copied
    size_t o = bv.value("byteOffset", 0);
    if (bv.contains("byteLength") && p.size() != bv["byteLength"].get<size_t>()) {
      o = binc.size();
      binc.insert(binc.end(), p.begin(), p.end());
      while (binc.size() % 4)
        binc.push_back(0);
      bv["byteOffset"] = o;
      bv["byteLength"] = p.size();
    } else {
      if (o + p.size() > binc.size())
        fail("bufferView out of range");
      std::copy(p.begin(), p.end(), binc.begin() + o);
    }
  }
  js["buffers"][0]["byteLength"] = binc.size();
  std::string jb = js.dump();
  while (jb.size() % 4)
    jb += ' ';
  // the glb header + JSON chunk, then the binary chunk straight from binc (no extra copy of the
  // whole file)
  std::vector<u8> head;
  auto u32 = [&](uint32_t v) {
    u8 b[4];
    memcpy(b, &v, 4);
    head.insert(head.end(), b, b + 4);
  };
  u32(0x46546C67);
  u32(2);
  u32((uint32_t)(12 + 8 + jb.size() + 8 + binc.size()));
  u32((uint32_t)jb.size());
  u32(0x4E4F534A);
  head.insert(head.end(), jb.begin(), jb.end());
  u32((uint32_t)binc.size());
  u32(0x004E4942);
  auto tmp = out_glb;
  tmp += ".part";
  {
    FILE* fp = file_util::open_file(tmp.string().c_str(), "wb");
    if (!fp)
      fail("couldn't open file " + tmp.string());
    bool ok = fwrite(head.data(), head.size(), 1, fp) == 1 &&
              (binc.empty() || fwrite(binc.data(), binc.size(), 1, fp) == 1);
    ok = (fclose(fp) == 0) && ok;
    if (!ok)
      fail("couldn't write file " + tmp.string() + " (disk full?)");
  }
  fs::rename(tmp, out_glb);
  prof["layout+write"] = tlay.getSeconds();
  if (getenv("OG_RCP_PROF"))
    for (const auto& [k, v] : prof)
      lg::info("  {}: {:.2f} s", k, v);
}

void resolve_recipe(const fs::path& recipe,
                    const fs::path& out_glb,
                    const fs::path& decompiler_out) {
  SrcFiles files(decompiler_out);
  resolve_recipe(recipe, out_glb, files);
}

int resolve_recipes(const fs::path& assets_dir, const fs::path& decompiler_out, bool force) {
  if (!fs::exists(assets_dir))
    return 0;
  fpng::fpng_init();
  int bad = 0, made = 0, lenient = 0;
  std::vector<std::pair<fs::path, fs::path>> todo;
  for (const auto& e : fs::recursive_directory_iterator(assets_dir)) {
    if (!e.is_regular_file())
      continue;
    auto p = e.path();
    auto name = p.filename().string();
    if (name.size() < 5 || name.substr(name.size() - 4) != ".rcp")
      continue;
    auto out = p.parent_path() / name.substr(0, name.size() - 4);
    if (!force && fs::exists(out) && fs::last_write_time(out) >= fs::last_write_time(p))
      continue;
    todo.emplace_back(p, out);
  }
  if (!todo.empty())
    lg::info("rebuilding {} mod files from your game files (the first install takes a few minutes)",
             todo.size());
  // a few recipes at a time (each also runs its own reads / images in parallel), the biggest first
  // so a big one doesn't start last. OG_RCP_FILES sets how many (1 = one after another).
  std::sort(todo.begin(), todo.end(), [](const auto& x, const auto& y) {
    auto sx = fs::file_size(x.first), sy = fs::file_size(y.first);
    return sx != sy ? sx > sy : x.first < y.first;
  });
  int nfiles = 3;
  if (const char* e = getenv("OG_RCP_FILES"))
    nfiles = std::max(1, atoi(e));
  // a huge recipe (the Eco Island level: a 40 MB recipe, a 450 MB model) needs gigabytes of memory
  // by itself, so recipes this big (packed) are built first, one at a time, with a vertex cache of
  // their own that is freed after. OG_RCP_BIG (MB) changes the size.
  uintmax_t big = 20ull << 20;
  if (const char* e = getenv("OG_RCP_BIG"))
    big = (uintmax_t)std::max(1, atoi(e)) << 20;
  size_t nbig = 0;  // todo is sorted biggest first, so the big ones are at the front
  while (nbig < todo.size() && fs::file_size(todo[nbig].first) >= big)
    nbig++;
  SrcFiles files(decompiler_out);  // the vertex cache the other recipes share
  auto build = [&](size_t i) {
    const auto& [p, out] = todo[i];
    if (i < nbig) {
      {
        SrcFiles own(decompiler_out);
        resolve_recipe(p, out, own);
      }
      give_back_memory();
    } else {
      resolve_recipe(p, out, files);
    }
  };
  Timer total;
  std::atomic<size_t> next{0}, done{0};
  std::atomic<int> a_made{0}, a_bad{0};
  std::mutex lm;
  std::vector<std::pair<size_t, std::string>> retry;  // another disc version: index, first error
  // build recipe i and log how it went
  auto one = [&](size_t i) {
    const auto& [p, out] = todo[i];
    Timer t;
    try {
      build(i);
      a_made++;
      lg::info("[{}/{}] {} ({:.1f} s)", ++done, todo.size(), out.filename().string(),
               t.getSeconds());
    } catch (const SourceDiffers& ex) {
      std::lock_guard<std::mutex> l(lm);
      retry.emplace_back(i, ex.what());
    } catch (const std::exception& ex) {
      done++;
      a_bad++;
      lg::error("{} could not be rebuilt from your game files: {}", p.filename().string(),
                ex.what());
    }
  };
  for (size_t i = 0; i < nbig; i++)
    one(i);
  next = nbig;
  auto work = [&]() {
    for (size_t i; (i = next++) < todo.size();)
      one(i);
  };
  {
    std::vector<std::thread> th;
    for (int k = 1; k < std::min<int>(nfiles, (int)(todo.size() - nbig)); k++)
      th.emplace_back(work);
    work();
    for (auto& t : th)
      t.join();
  }
  made = a_made;
  bad = a_bad;
  // once more with the player's own mesh as it is (see g_lenient), one at a time (g_lenient is
  // global)
  std::sort(retry.begin(), retry.end());
  for (const auto& [i, why] : retry) {
    const auto& [p, out] = todo[i];
    auto name = p.filename().string();
    g_lenient = true;
    g_lenient_hits = 0;
    try {
      build(i);
      made++;
      lenient++;
      lg::warn(
          "[{}/{}] {}: your game files are a different version ({}); built from yours as they "
          "are, so it may look a little different",
          ++done, todo.size(), out.filename().string(), why);
    } catch (const std::exception& ex2) {
      done++;
      bad++;
      lg::error("{} could not be rebuilt from your game files: {} (then: {})", name, why,
                ex2.what());
    }
    g_lenient = false;
  }
  if (!todo.empty())
    lg::info("recipes took {:.0f} s", total.getSeconds());
  lg::info("rebuilt {} files from your game files ({} failed)", made, bad);
  if (lenient)
    lg::warn("{} of them from a different version of the game files than the mod was made on",
             lenient);
  return bad;
}
