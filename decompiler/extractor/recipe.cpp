// Mod Source recipes -> glb, from the player's own decompiled game files. See recipe.h and
// tools/modsrc/recipe.py (the writer, and the reference decoder this follows op for op).

#include "recipe.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <list>
#include <array>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <atomic>
#include <exception>
#include <stdexcept>
#include <unordered_map>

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

// (local, 2026-12-30, AI-assisted) lenient retry: a recipe whose game mesh / accessor isn't bit for bit the
// one it was made on (another disc version: black label, PAL...) is tried once more using the player's own
// data as it is, if the sizes still fit (every range check stays). Images and file patches stay exact: the
// images are keyed to the exact game picture, and a patch on another file would corrupt it. Set only between
// recipes (no recipe threads running).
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
    uint32_t v = d[i] << 16 | (i + 1 < d.size() ? d[i + 1] << 8 : 0) | (i + 2 < d.size() ? d[i + 2] : 0);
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

double comp(const Acc& a, size_t i) {  // one component, as the python reader gives it (normalized ints / max)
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

class SrcFiles {
 public:
  explicit SrcFiles(fs::path root) : m_root(std::move(root)) {}
  const fs::path& root() const { return m_root; }
  const Glb& glb(const std::string& rel) {
    auto it = m_map.find(rel);
    if (it != m_map.end()) {
      m_lru.remove(rel);
      m_lru.push_front(rel);
      return it->second;
    }
    auto p = m_root / rel;
    if (!fs::exists(p))
      fail(fmt::format("game file {} is missing: run the decompile of your own ISO first", rel));
    m_map.emplace(rel, read_glb(p));
    m_lru.push_front(rel);
    while (m_lru.size() > 8) {
      m_map.erase(m_lru.back());
      m_lru.pop_back();
    }
    return m_map.at(rel);
  }

 private:
  fs::path m_root;
  std::unordered_map<std::string, Glb> m_map;
  std::list<std::string> m_lru;

 public:
  // vertices of a vtx op's source group, checked against the recipe once and kept for the whole run
  // (one image's group is used by many primitives of many recipes)
  // the vertices of one game primitive (as floats) + the hash the recipe checks; kept for the whole run,
  // so each game file is read once, not once per group that uses it
  struct PrimVtx {
    std::vector<float> P, U, N;
    std::string hash;
  };
  // many game primitives share one vertex block (accessor): those share one PrimVtx
  std::unordered_map<std::string, std::shared_ptr<const PrimVtx>> prims;
  static std::string prim_key(const std::string& rel, int m, int p) {
    return fmt::format("{}|{}|{}", rel, m, p);
  }
  void load_prims(const std::string& rel, const std::vector<std::pair<int, int>>& want);
  const PrimVtx& prim(const std::string& rel, int m, int p) {
    auto k = prim_key(rel, m, p);
    auto it = prims.find(k);
    if (it == prims.end()) {
      load_prims(rel, {{m, p}});
      it = prims.find(k);
    }
    return *it->second;
  }
};

void extract_prims(const Glb& sg,
                   const std::string& rel,
                   const std::vector<std::pair<int, int>>& want,
                   std::unordered_map<std::string, std::shared_ptr<const SrcFiles::PrimVtx>>& prims) {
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

void SrcFiles::load_prims(const std::string& rel, const std::vector<std::pair<int, int>>& want) {
  extract_prims(glb(rel), rel, want, prims);
}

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

// ---------------------------------------------------------------- blob arrays: [at, nbytes, dtype, shape]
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

const std::vector<u8>& src_image(SrcFiles& files,
                                 std::map<std::string, std::map<int, std::vector<u8>>>& cache,
                                 const json& src) {
  std::string rel = src[0];
  if (src.size() == 1) {  // a decompiler png (textures/<tpage>/<name>.png)
    if (!cache.count(rel))
      cache[rel][0] = file_util::read_binary_file(files.root() / rel);
    return cache[rel][0];
  }
  int ii = src[1];
  if (!cache.count(rel))
    cache[rel] = images(files.glb(rel));
  auto it = cache[rel].find(ii);
  if (it == cache[rel].end())
    fail(fmt::format("game file {} has no image {}", rel, ii));
  return it->second;
}

// a "pick" image (imgsrc.py pick_encode): every pixel is a game pixel (an index into a palette of positions
// in the concatenated source images) plus a residual, both stored in an order shuffled by a key made from the
// source pixels: the recipe holds no picture without the player's own game files
uint64_t mix64(uint64_t z) {
  z ^= z >> 30;
  z *= 0xBF58476D1CE4E5B9ull;
  z ^= z >> 27;
  z *= 0x94D049BB133111EBull;
  return z ^ (z >> 31);
}

std::vector<u8> build_pick(SrcFiles& files,
                           std::map<std::string, std::map<int, std::vector<u8>>>& cache,
                           const json& pk,
                           const std::vector<u8>& blob) {
  constexpr uint64_t G = 0x9E3779B97F4A7C15ull;
  std::vector<u8> flat;
  for (const auto& s : pk["srcs"]) {
    int w, h;
    auto px = decode_rgba(src_image(files, cache, s), w, h);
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
  std::vector<uint64_t> k(n);
  for (size_t t = 0; t < n; t++)
    k[t] = mix64(key + (uint64_t)(t + 1) * G);
  std::vector<uint32_t> perm(n);
  for (size_t t = 0; t < n; t++)
    perm[t] = (uint32_t)t;
  std::stable_sort(perm.begin(), perm.end(), [&](uint32_t a, uint32_t b) { return k[a] < k[b]; });
  Arr pal = get_arr(blob, pk["pal"]), idx = get_arr(blob, pk["idx"]), res = get_arr(blob, pk["res"]);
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

// an "img" op: the game image, its colour map, then (images painted from a game image) the residual,
// per channel mod 256 on the source nearest-resampled to the residual's size
std::vector<u8> build_img(SrcFiles& files,
                          std::map<std::string, std::map<int, std::vector<u8>>>& cache,
                          const json& op,
                          const std::vector<u8>& blob) {
  if (op.contains("pick"))
    return build_pick(files, cache, op["pick"], blob);
  const std::vector<u8>& png = src_image(files, cache, op["src"]);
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

// one vtx op -> its position / uv / normal views. Thread safe: reads files.prims (filled before), the op and
// the blob only.
VtxOut compute_vtx(SrcFiles& files, const json& op, const std::vector<u8>& blob) {
  // the source group = the listed game primitives one after another (looked up in place, not copied)
  std::vector<const SrcFiles::PrimVtx*> gp;
  std::vector<size_t> off{0};
  for (const auto& g : op["group"]) {
    auto pit = files.prims.find(SrcFiles::prim_key(g[0], g[1].get<int>(), g[2].get<int>()));
    if (pit == files.prims.end())
      fail("recipe: game primitive not loaded");
    const auto& pv = *pit->second;
    if (pv.hash != g[3].get<std::string>())
      source_differs(fmt::format("game file {} mesh {} differs from the one the recipe was made on",
                       g[0].get<std::string>(), g[1].get<int>()));
    gp.push_back(&pv);
    off.push_back(off.back() + pv.P.size() / 3);
  }
  Arr piece = get_arr(blob, op["piece"]), ref = get_arr(blob, op["ref"]), AF = get_arr(blob, op["aff"]);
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
  std::string kind = hdr.value("kind", "glb");
  if (kind != "glb") {
    std::vector<u8> out;
    if (kind == "png") {  // a texture painted from a game texture
      std::map<std::string, std::map<int, std::vector<u8>>> imgcache;
      out = build_img(files, imgcache, hdr["img"], blob);
    } else if (kind == "patch") {  // a game file with a few bytes changed (renamed art groups)
      std::string src = hdr["src"];
      // "iso:MUS/X.MUS" = a file of the player's extracted ISO (music banks), else decompiler output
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
          if (!files.prims.count(SrcFiles::prim_key(g[0], g[1].get<int>(), g[2].get<int>())))
            need[g[0]].emplace_back(g[1].get<int>(), g[2].get<int>());
    std::vector<std::pair<std::string, std::vector<std::pair<int, int>>>> nv(need.begin(), need.end());
    std::mutex pm;
    par_for(nv.size(), [&](size_t i) {
      const auto& [rel, want] = nv[i];
      auto path = files.root() / rel;
      if (!fs::exists(path))
        fail(fmt::format("game file {} is missing: run the decompile of your own ISO first", rel));
      Glb g = read_glb(path);
      std::unordered_map<std::string, std::shared_ptr<const SrcFiles::PrimVtx>> got;
      extract_prims(g, rel, want, got);
      std::lock_guard<std::mutex> l(pm);
      for (auto& kv : got)
        files.prims.emplace(kv.first, std::move(kv.second));
    });
  }
  std::map<std::string, std::map<int, std::vector<u8>>> imgcache;

  Timer tprof;
  std::map<std::string, double> prof;
  if (hdr.contains("images")) {
    for (auto& [k, op] : hdr["images"].items()) {
      std::vector<u8> png = build_img(files, imgcache, op, blob);
      js["images"][std::stoi(k)]["uri"] = "data:image/png;base64," + b64_encode(png);
    }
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
      set_part(vi, build_img(files, imgcache, op, blob));
    } else if (kind == "copy") {
      set_part(vi, accessor(files.glb(op["src"][0]), op["src"][1]).raw);
    } else if (kind == "remap") {
      auto a = accessor(files.glb(op["src"][0]), op["src"][1]);
      size_t n = (size_t)a.n * a.nc;
      std::vector<int64_t> sx(n);
      for (size_t i = 0; i < n; i++)
        sx[i] = icomp(a, i);
      if (sha16(sx.data(), n * 8) != op["hash"].get<std::string>())
        source_differs(fmt::format("game file {} accessor {} differs from the one the recipe was made on",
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
          auto a = accessor(files.glb(s[0]), s[1]);
          if (sha16(a.raw.data(), a.raw.size()) != s[2].get<std::string>())
            source_differs(fmt::format("game file {} accessor {} differs from the one the recipe was made on",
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
      set_part(js["accessors"][at["TEXCOORD_0"].get<int>()]["bufferView"].get<int>(), std::move(uo));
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

  // lay the views out as the glTF JSON says (offsets kept; a view of another size is appended)
  std::vector<u8> binc((size_t)js["buffers"][0]["byteLength"], 0);
  for (size_t vi = 0; vi < js["bufferViews"].size(); vi++) {
    if (!have[vi])
      fail(fmt::format("bufferView {}: nothing built ({})", vi, views[vi]["op"].get<std::string>()));
    auto& bv = js["bufferViews"][vi];
    const auto& p = parts[vi];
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
  std::vector<u8> out;
  auto u32 = [&](uint32_t v) {
    u8 b[4];
    memcpy(b, &v, 4);
    out.insert(out.end(), b, b + 4);
  };
  u32(0x46546C67);
  u32(2);
  u32((uint32_t)(12 + 8 + jb.size() + 8 + binc.size()));
  u32((uint32_t)jb.size());
  u32(0x4E4F534A);
  out.insert(out.end(), jb.begin(), jb.end());
  u32((uint32_t)binc.size());
  u32(0x004E4942);
  out.insert(out.end(), binc.begin(), binc.end());
  auto tmp = out_glb;
  tmp += ".part";
  file_util::write_binary_file(tmp, out.data(), out.size());
  fs::rename(tmp, out_glb);
  prof["layout+write"] = tlay.getSeconds();
  if (getenv("OG_RCP_PROF"))
    for (const auto& [k, v] : prof)
      lg::info("  {}: {:.2f} s", k, v);
}

void resolve_recipe(const fs::path& recipe, const fs::path& out_glb, const fs::path& decompiler_out) {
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
  std::sort(todo.begin(), todo.end());
  SrcFiles files(decompiler_out);
  Timer total;
  for (size_t i = 0; i < todo.size(); i++) {
    const auto& [p, out] = todo[i];
    auto name = p.filename().string();
    Timer t;
    try {
      resolve_recipe(p, out, files);
      made++;
      lg::info("[{}/{}] {} ({:.1f} s)", i + 1, todo.size(), out.filename().string(), t.getSeconds());
    } catch (const SourceDiffers& ex) {
      // another disc version: once more with the player's own mesh as it is (see g_lenient)
      const std::string why = ex.what();
      bool ok = false;
      {
        g_lenient = true;
        g_lenient_hits = 0;
        try {
          resolve_recipe(p, out, files);
          ok = true;
          made++;
          lenient++;
          lg::warn("[{}/{}] {}: your game files are a different version ({}); built from yours as they "
                   "are, so it may look a little different", i + 1, todo.size(), out.filename().string(), why);
        } catch (const std::exception& ex2) {
          lg::error("{} could not be rebuilt from your game files: {} (then: {})", name, why, ex2.what());
        }
        g_lenient = false;
      }
      if (!ok)
        bad++;
    } catch (const std::exception& ex) {
      lg::error("{} could not be rebuilt from your game files: {}", name, ex.what());
      bad++;
    }
  }
  if (!todo.empty())
    lg::info("recipes took {:.0f} s", total.getSeconds());
  lg::info("rebuilt {} files from your game files ({} failed)", made, bad);
  if (lenient)
    lg::warn("{} of them from a different version of the game files than the mod was made on", lenient);
  return bad;
}
