// Eco Island's voice lines cut out of the game's own speech, made at build time from the player's
// ISO (VAG/VAGWAD.<lang>, VAGDIR.AYB): no Sony audio ships with the mod. The spec is
// custom_assets/jak1/vag-clips.jsonc. The VAGWAD and VAGDIR files of $OUT/iso are the ISO's
// with the new lines appended (the same sector in every language) and new VAGDIR entries.
// (Until 2026-12-29 tools/levelgen/dragon_samos_vag.py, which wrote them into iso_data.)

#include "VagClips.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <stdexcept>

#include "common/log/log.h"
#include "common/util/FileUtil.h"
#include "common/util/json_util.h"

#include "fmt/format.h"

namespace {
constexpr double kPi = 3.14159265358979323846;  // M_PI isn't in MSVC's <cmath> by default
}

namespace {

using Pcm = std::vector<double>;

constexpr int F[5][2] = {{0, 0}, {60, 0}, {115, -52}, {98, -55}, {122, -60}};

int clamp16(int v) {
  return std::max(-32768, std::min(32767, v));
}

// Python's // (floor division)
int floordiv(int a, int b) {
  int q = a / b;
  if ((a % b != 0) && ((a < 0) != (b < 0)))
    q--;
  return q;
}

u32 be32(const u8* p) {
  return (u32(p[0]) << 24) | (u32(p[1]) << 16) | (u32(p[2]) << 8) | p[3];
}

void put_be32(u8* p, u32 v) {
  p[0] = v >> 24;
  p[1] = v >> 16;
  p[2] = v >> 8;
  p[3] = v;
}

u64 fnv1a64(const u8* p, size_t n) {
  u64 h = 0xcbf29ce484222325ull;
  for (size_t i = 0; i < n; i++) {
    h ^= p[i];
    h *= 0x100000001b3ull;
  }
  return h;
}

std::vector<int> adpcm_decode(const u8* b, size_t len) {
  std::vector<int> out;
  int s1 = 0, s2 = 0;
  for (size_t i = 0; i + 15 < len; i += 16) {
    int sh = b[i] & 15, f = std::min(b[i] >> 4, 4);
    int a = F[f][0], c = F[f][1];
    for (int j = 2; j < 16; j++) {
      for (int nib : {b[i + j] & 15, b[i + j] >> 4}) {
        int v = ((nib > 7 ? nib - 16 : nib) * 4096) >> sh;
        v = clamp16(v + ((s1 * a + s2 * c + 32) >> 6));
        out.push_back(v);
        s2 = s1;
        s1 = v;
      }
    }
  }
  return out;
}

// PS-ADPCM: per 28 samples the filter and shift with the least error, quantized against the
// decoder's own history. Ends as the game's streams do: the last sound block flagged 1, then a
// silent block flagged 7.
std::vector<u8> adpcm_encode(std::vector<int> x) {
  while (x.size() % 28)
    x.push_back(0);
  std::vector<u8> out;
  int s1 = 0, s2 = 0;
  for (size_t i = 0; i < x.size(); i += 28) {
    s64 best_err = -1;
    int bf = 0, bsh = 0, b1 = 0, b2 = 0;
    u8 bnib[28];
    for (int f = 0; f < 5; f++) {
      int a = F[f][0], c = F[f][1];
      for (int sh = 0; sh < 13; sh++) {
        int p1 = s1, p2 = s2;
        s64 err = 0;
        u8 nib[28];
        for (int k = 0; k < 28; k++) {
          int v = x[i + k];
          int pred = (p1 * a + p2 * c + 32) >> 6;
          // round half to even, as Python's round()
          int q = (int)std::nearbyint((double)((s64)(v - pred) * (1 << sh)) / 4096.0);
          q = std::max(-8, std::min(7, q));
          int d = clamp16(((q * 4096) >> sh) + pred);
          err += (s64)(d - v) * (d - v);
          nib[k] = q & 15;
          p2 = p1;
          p1 = d;
        }
        if (best_err < 0 || err < best_err) {
          best_err = err;
          bf = f;
          bsh = sh;
          b1 = p1;
          b2 = p2;
          std::copy(nib, nib + 28, bnib);
        }
      }
    }
    s1 = b1;
    s2 = b2;
    out.push_back((bf << 4) | bsh);
    out.push_back(0);
    for (int k = 0; k < 28; k += 2)
      out.push_back(bnib[k] | (bnib[k + 1] << 4));
  }
  out[out.size() - 15] = 1;
  out.push_back(0);
  out.push_back(7);
  out.resize(out.size() + 14, 0);
  return out;
}

// numpy.linspace(start, stop, n)
std::vector<double> linspace(double start, double stop, int n) {
  std::vector<double> v(std::max(n, 0));
  if (n == 1)
    v[0] = start;
  if (n > 1) {
    double step = (stop - start) / (n - 1);
    for (int i = 0; i < n; i++)
      v[i] = i * step + start;
    v[n - 1] = stop;
  }
  return v;
}

struct Dir {
  std::vector<u8> data;
  std::vector<std::pair<std::string, u32>> ents;
};

Dir read_dir(const fs::path& p) {
  Dir d;
  d.data = file_util::read_binary_file(p);
  u32 n;
  memcpy(&n, d.data.data(), 4);
  for (u32 i = 0; i < n; i++) {
    std::string nm((const char*)&d.data[4 + i * 12], 8);
    while (!nm.empty() && (nm.back() == ' ' || nm.back() == 0))
      nm.pop_back();
    u32 o;
    memcpy(&o, &d.data[12 + i * 12], 4);
    d.ents.push_back({nm, o});
  }
  return d;
}

struct Stream {
  std::vector<int> pcm;
  int rate = 0;
};

class Sources {
 public:
  Sources(const fs::path& wad, const Dir& dir, const json& hashes) : m_wad(wad), m_hashes(hashes) {
    for (auto& [nm, o] : dir.ents) {
      m_offs.push_back(o);
      m_ent[nm] = o;  // the last entry of a name, as the game finds it
    }
    std::sort(m_offs.begin(), m_offs.end());
    m_offs.erase(std::unique(m_offs.begin(), m_offs.end()), m_offs.end());
    m_wad_size = fs::file_size(wad);
  }

  const Stream& get(const std::string& name) {
    auto it = m_cache.find(name);
    if (it != m_cache.end())
      return it->second;
    auto e = m_ent.find(name);
    if (e == m_ent.end())
      throw std::runtime_error(fmt::format("the game's speech has no stream {}", name));
    u32 o = e->second;
    auto nx = std::upper_bound(m_offs.begin(), m_offs.end(), o);
    u64 end = nx == m_offs.end() ? m_wad_size : (u64)*nx * 2048;
    std::vector<u8> b(end - (u64)o * 2048);
    std::ifstream f(m_wad, std::ios::binary);
    f.seekg((u64)o * 2048);
    f.read((char*)b.data(), b.size());
    u32 size = be32(&b[12]);
    if (b.size() < 48 || 48 + size > b.size())
      throw std::runtime_error(fmt::format("stream {} is damaged", name));
    if (m_hashes.contains(name)) {
      auto h = fmt::format("{:016x}", fnv1a64(b.data(), 48 + size));
      if (h != m_hashes[name].get<std::string>())
        throw std::runtime_error(fmt::format(
            "stream {} differs from the one the cuts were timed on (other game version?)", name));
    }
    Stream s;
    s.rate = be32(&b[16]);
    s.pcm = adpcm_decode(b.data() + 48, size);
    return m_cache[name] = std::move(s);
  }

 private:
  fs::path m_wad;
  json m_hashes;
  std::vector<u32> m_offs;
  std::map<std::string, u32> m_ent;
  std::map<std::string, Stream> m_cache;
  u64 m_wad_size = 0;
};

// Pitch-synchronous overlap-add (TD-PSOLA): X made K times as long and SEMI semitones higher. The
// voice's own periods (two-period Hann grains at its pitch marks) are laid down again at the new
// spacing, so the formants stay where they were.
Pcm psola(const Pcm& x, int R, double k, double semi) {
  const int n = (int)x.size();
  const double alpha = std::pow(2.0, semi / 12.0);
  const int pmin = R / 450, pmax = R / 75, unv = R / 200;
  // the period every 5 ms by normalized autocorrelation (0 = unvoiced)
  const int hop = R / 200, W = 2 * pmax;
  std::vector<int> per;
  for (int c = 0; c < n; c += hop) {
    int a = std::max(0, c - W / 2), b = std::min(n, c + W / 2);
    double e0 = 0;
    for (int i = a; i < b; i++)
      e0 += x[i] * x[i];
    int bt = 0;
    double br = 0;
    std::vector<double> rs(pmax + 1, 0.0);
    if (b - a > pmax + pmin && e0 / (b - a) > 200.0 * 200.0) {
      for (int t = pmin; t <= pmax; t++) {
        double s = 0, e1 = 0, e2 = 0;
        for (int i = a; i + t < b; i++) {
          s += x[i] * x[i + t];
          e1 += x[i] * x[i];
          e2 += x[i + t] * x[i + t];
        }
        double r = s / std::sqrt(e1 * e2 + 1);
        rs[t] = r;
        if (r > br) {
          br = r;
          bt = t;
        }
      }
      // the shortest period nearly as good as the best (not a multiple of it): the first local
      // peak within 90% of the best
      for (int t = pmin + 1; t < bt; t++) {
        if (rs[t] >= 0.9 * br && rs[t] >= rs[t - 1] && rs[t] >= rs[t + 1]) {
          bt = t;
          break;
        }
      }
    }
    per.push_back(br > 0.5 ? bt : 0);
  }
  auto period_at = [&](int t) {
    int i = std::max(0, std::min((int)per.size() - 1, (t + hop / 2) / hop));
    return per[i];
  };
  // analysis marks: one per period. In voiced stretches each is where the period before it
  // repeats best (the same point of every cycle), the first on the waveform's peak.
  std::vector<int> marks, mper;
  for (int t = 0; t < n;) {
    int p = period_at(t);
    int m = t;
    if (p) {
      int lo = std::max(1, t - p / 6), hi = std::min(n - 1, t + p / 6);
      bool track = !marks.empty() && mper.back() && marks.back() >= p && t + p < n;
      double best = -2;
      for (int i = lo; i <= hi; i++) {
        double v;
        if (track) {
          int pm = marks.back();
          double s = 0, e1 = 0, e2 = 0;
          for (int q = -p / 2; q < p / 2; q++) {
            if (i + q >= n || pm + q < 0) continue;
            s += x[pm + q] * x[i + q];
            e1 += x[pm + q] * x[pm + q];
            e2 += x[i + q] * x[i + q];
          }
          v = s / std::sqrt(e1 * e2 + 1);
        } else {
          v = x[i] / 32768.0;
        }
        if (v > best) {
          best = v;
          m = i;
        }
      }
      if (!marks.empty() && m <= marks.back())
        m = t;
    }
    marks.push_back(m);
    mper.push_back(p);
    t = m + (p ? p : unv);
  }
  const int nout = (int)std::lround(n * k);
  Pcm y(nout, 0.0), wsum(nout, 0.0);
  size_t mi = 0;
  for (double s = 0; s < nout;) {
    double ta = s / k;
    while (mi + 1 < marks.size() && std::abs(marks[mi + 1] - ta) <= std::abs(marks[mi] - ta))
      mi++;
    int p = mper[mi] ? mper[mi] : unv;
    int c = marks[mi], o = (int)std::lround(s);
    for (int i = -p; i <= p; i++) {
      double w = 0.5 + 0.5 * std::cos(kPi * i / p);
      int si = c + i, di = o + i;
      if (si < 0 || si >= n || di < 0 || di >= nout)
        continue;
      y[di] += x[si] * w;
      wsum[di] += w;
    }
    s += mper[mi] ? p / alpha : p;
  }
  for (int i = 0; i < nout; i++)
    y[i] /= std::max(wsum[i], 1.0);
  return y;
}

double num(const json& j, size_t i, double def) {
  return j.size() > i ? j[i].get<double>() : def;
}

std::vector<int> to_int(const Pcm& y) {
  std::vector<int> o;
  for (double v : y)
    o.push_back((int)std::max(-32767.0, std::min(32767.0, v)));
  return o;
}

std::vector<int> make_splice(Sources& srcs, const json& parts, int& R) {
  const double xf = 0.022, look = 0.009;
  Pcm y;
  for (auto& p : parts) {
    const Stream& st = srcs.get(p[0].get<std::string>());
    R = st.rate;
    Pcm src(st.pcm.begin(), st.pcm.end());
    double g = p[3], join = p[4];
    double k = num(p, 5, 1.0), fo = num(p, 6, 0.09), semi = num(p, 7, 0.0);
    int n = (int)(xf * R), i = (int)(p[1].get<double>() * R), j = (int)(p[2].get<double>() * R);
    if (p.size() > 5 && (k != 1.0 || semi != 0)) {
      int m = (int)(look * R) + 8;
      src = psola(Pcm(src.begin() + (i - m), src.begin() + j), R, k, semi);
      i = (int)(m * k);
      j = (int)src.size();
    }
    if (join > 0) {
      Pcm tail(y.end() - n, y.end());
      double bc = 0;
      int blag = 0;
      bool first = true;
      for (int lag = -(int)(look * R); lag < (int)(look * R); lag += 2) {
        double s = 0, e1 = 0, e2 = 0;
        for (int q = 0; q < n; q++) {
          double v = src[i + lag + q] * g;
          s += tail[q] * v;
          e1 += tail[q] * tail[q];
          e2 += v * v;
        }
        double c = s / std::sqrt(e1 * e2 + 1);
        if (first || c > bc) {
          bc = c;
          blag = lag;
          first = false;
        }
      }
      Pcm seg;
      for (int q = i + blag; q < j; q++)
        seg.push_back(src[q] * g);
      auto kk = linspace(0, 1, n);
      y.resize(y.size() - n);
      for (int q = 0; q < n; q++)
        y.push_back(tail[q] * (1 - kk[q]) + seg[q] * kk[q]);
      y.insert(y.end(), seg.begin() + n, seg.end());
    } else {
      Pcm seg;
      for (int q = i; q < j; q++)
        seg.push_back(src[q] * g);
      if (join < 0) {
        int f = (int)(0.02 * R), h = (int)(fo * R);
        auto fi = linspace(0, 1, f);
        for (int q = 0; q < f; q++)
          seg[q] *= fi[q];
        auto co = linspace(0, kPi / 2, h);
        for (int q = 0; q < h; q++)
          y[y.size() - h + q] *= std::cos(co[q]);
        Pcm gap((int)(-join * R), 0.0);
        if (p.size() > 8) {  // the pause filled with this source's room tone, not dead silence
          int r = (int)(p[8].get<double>() * R);
          for (size_t q = 0; q < gap.size(); q++)
            gap[q] = src[r + q];
          auto fo2 = linspace(1, 0, f);
          for (int q = 0; q < f; q++) {
            gap[q] *= fi[q];
            gap[gap.size() - f + q] *= fo2[q];
          }
        }
        y.insert(y.end(), gap.begin(), gap.end());
      }
      y.insert(y.end(), seg.begin(), seg.end());
    }
  }
  int f = (int)(0.012 * R);
  auto a = linspace(0, 1, f), b = linspace(1, 0, f);
  for (int q = 0; q < f; q++) {
    y[q] *= a[q];
    y[y.size() - f + q] *= b[q];
  }
  return to_int(y);
}

std::vector<int> make_clip(Sources& srcs, const json& spec, const json& clip, int& R) {
  const Stream& st = srcs.get(clip[0].get<std::string>());
  R = st.rate;
  int fd = (int)(spec["fade"].get<double>() * R);
  std::vector<int> y;
  int k = 0;
  for (auto& c : clip[1]) {
    int a = std::max(0, std::min((int)st.pcm.size(), (int)(c[0].get<double>() * R)));
    int b = std::max(a, std::min((int)st.pcm.size(), (int)(c[1].get<double>() * R)));
    std::vector<int> seg(st.pcm.begin() + a, st.pcm.begin() + b);
    int fe = c.size() > 2 ? (int)(c[2].get<double>() * R) : fd;
    for (int i = 0; i < fd; i++)
      seg[i] = floordiv(seg[i] * i, fd);
    for (int i = 0; i < fe; i++)
      seg[seg.size() - 1 - i] = floordiv(seg[seg.size() - 1 - i] * i, fe);
    if (k++)
      y.resize(y.size() + (int)(spec["gap"].get<double>() * R), 0);
    y.insert(y.end(), seg.begin(), seg.end());
  }
  return y;
}

}  // namespace

VagClipsTool::VagClipsTool() : Tool("vag-clips") {}

// inputs: the spec, then $ISO/VAG/VAGDIR.AYB and $ISO/VAG/VAGWAD.<lang> in the spec's "langs"
// order; outputs: $OUT/iso/VAGDIR.AYB and $OUT/iso/VAGWAD.<lang> in the same order.
bool VagClipsTool::run(const ToolInput& task, const PathMap& /*path_map*/) {
  if (task.input.size() != task.output.size() + 1 || task.output.size() < 2) {
    throw std::runtime_error(fmt::format("Invalid inputs to {} tool", name()));
  }
  auto path = [](const std::string& p) { return fs::path(file_util::get_file_path({p})); };
  const fs::path spec_path = path(task.input.at(0));
  const json spec =
      parse_commented_json(file_util::read_text_file(spec_path), spec_path.string());
  const auto langs = spec["langs"].get<std::vector<std::string>>();
  if (langs.size() + 1 != task.output.size())
    throw std::runtime_error("vag-clips: the step's files don't match the spec's languages");

  // start from the game's own files (new files: an old output may be a link to the ISO's)
  for (size_t i = 0; i < task.output.size(); i++) {
    auto out = path(task.output[i]);
    fs::create_directories(out.parent_path());
    fs::remove(out);
    fs::copy_file(path(task.input[1 + i]), out);
  }
  const fs::path out_dir = path(task.output[0]);
  Dir dir = read_dir(path(task.input[1]));
  const auto src_lang = spec.value("source_lang", std::string("ENG"));
  size_t src_i = std::find(langs.begin(), langs.end(), src_lang) - langs.begin();
  if (src_i == langs.size())
    throw std::runtime_error("vag-clips: no source language file");
  Sources srcs(path(task.input[2 + src_i]), dir,
               spec.contains("source_hashes") ? spec["source_hashes"] : json::object());
  const u32 vag_count = spec.value("vag_count", 868);
  const json loud = spec.value("loud", json::object());

  std::vector<std::pair<std::string, const json*>> todo;
  for (auto& [nm, c] : spec["clips"].items())
    todo.push_back({nm, &c});
  size_t nclips = todo.size();
  for (auto& [nm, c] : spec["splices"].items())
    todo.push_back({nm, &c});

  u64 wad_size = fs::file_size(path(task.output[1]));
  for (size_t i = 2; i < task.output.size(); i++) {
    if (fs::file_size(path(task.output[i])) != wad_size)
      throw std::runtime_error("vag-clips: the VAGWAD files differ in size");
  }
  if (wad_size % 2048)
    throw std::runtime_error("vag-clips: VAGWAD isn't sector aligned");

  std::vector<u8> all;  // appended to every language
  int made = 0;
  for (size_t t = 0; t < todo.size(); t++) {
    const auto& nm = todo[t].first;
    std::vector<int> y;
    int R = 0;
    try {
      y = t < nclips ? make_clip(srcs, spec, *todo[t].second, R)
                     : make_splice(srcs, *todo[t].second, R);
    } catch (std::exception& e) {
      lg::warn("vag-clips: {} left out: {}", nm, e.what());
      continue;
    }
    if (loud.contains(nm)) {
      double k = loud[nm];
      for (auto& v : y)
        v = (int)(std::tanh((double)v / 32767 * k) / std::tanh(k) * 32000);
    }
    auto data = adpcm_encode(y);
    std::vector<u8> blob(48, 0);
    memcpy(blob.data(), "VAGp", 4);
    put_be32(&blob[4], 0x20);
    put_be32(&blob[12], data.size());
    put_be32(&blob[16], R);
    for (size_t c = 0; c < nm.size() && c < 16; c++)
      blob[32 + c] = std::tolower(nm[c]);
    blob.insert(blob.end(), data.begin(), data.end());
    blob.resize((blob.size() + 2047) / 2048 * 2048, 0);
    u32 sector = (wad_size + all.size()) / 2048;
    all.insert(all.end(), blob.begin(), blob.end());

    // the table keeps its size (zero padded): the entry goes in the first free slot, or replaces
    // one of the same name
    u8 e[12];
    memset(e, ' ', 8);
    memcpy(e, nm.data(), std::min<size_t>(8, nm.size()));
    memcpy(e + 8, &sector, 4);
    auto old = std::find_if(dir.ents.begin(), dir.ents.end(),
                            [&](auto& x) { return x.first == nm; });
    if (old != dir.ents.end()) {
      size_t i = old - dir.ents.begin();
      memcpy(&dir.data[4 + i * 12], e, 12);
      old->second = sector;
    } else {
      u32 n = dir.ents.size();
      if (n >= vag_count || dir.data.size() < 16 + n * 12 ||
          std::any_of(&dir.data[4 + n * 12], &dir.data[16 + n * 12], [](u8 c) { return c; }))
        throw std::runtime_error("vag-clips: VAGDIR is full");
      memcpy(&dir.data[4 + n * 12], e, 12);
      n++;
      memcpy(dir.data.data(), &n, 4);
      dir.ents.push_back({nm, sector});
    }
    made++;
  }
  for (size_t i = 1; i < task.output.size(); i++) {
    std::ofstream f(path(task.output[i]), std::ios::binary | std::ios::app);
    f.write((const char*)all.data(), all.size());
  }
  file_util::write_binary_file(out_dir, dir.data.data(), dir.data.size());
  lg::info("vag-clips: {} of {} voice lines cut from the game's speech", made, todo.size());
  return true;
}
