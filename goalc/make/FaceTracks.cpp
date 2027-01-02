// (local, 2026-12-29, AI-assisted) Gol's, Maia's and Daxter's face blend-shape rows for their Deep
// Space lines and the win cutscene's kiss (goal_src/jak1/levels/zerog/zerog-face.gc, read by
// zerog-obs.gc), made at build time from the player's own ISO: the rows are the game's cutscene face
// data, which the extractor's "cutscenes" recipe pass dumps (OG_BLERC_DUMP) from the player's ISO.
// No Sony data ships with the mod. The spec, custom_assets/jak1/face-tracks.jsonc, only says which
// face-data frames each output frame takes and how they are mixed (loudness scale, smoothing, the
// ease in and out). Written by tools/levelgen/zerog_face_tracks.py, whose evaluate() is the same
// computation in Python: the two give the same bytes (the same double operations in the same order,
// numpy's pairwise sums for the means, round half to even).

#include "FaceTracks.h"

#include <cmath>
#include <cstring>
#include <map>
#include <stdexcept>

#include "common/log/log.h"
#include "common/util/FileUtil.h"
#include "common/util/json_util.h"

#include "fmt/format.h"

namespace {

using Rows = std::vector<std::vector<double>>;

u64 fnv1a64(const std::vector<u8>& b) {
  u64 h = 0xcbf29ce484222325ull;
  for (u8 c : b) {
    h ^= c;
    h *= 0x100000001b3ull;
  }
  return h;
}

// numpy's sum of N doubles (pairwise_sum, N <= 128): below 8 one by one from 0, else 8 running
// sums joined pairwise, then the rest one by one
double np_sum(const double* a, int n, int stride) {
  if (n < 8) {
    double r = 0.;
    for (int i = 0; i < n; i++) {
      r += a[i * stride];
    }
    return r;
  }
  double r[8];
  for (int j = 0; j < 8; j++) {
    r[j] = a[j * stride];
  }
  int i = 8;
  for (; i < n - (n % 8); i += 8) {
    for (int j = 0; j < 8; j++) {
      r[j] += a[(i + j) * stride];
    }
  }
  double res = ((r[0] + r[1]) + (r[2] + r[3])) + ((r[4] + r[5]) + (r[6] + r[7]));
  for (; i < n; i++) {
    res += a[i * stride];
  }
  return res;
}

void ease(Rows& rows, int a, int b, int n_in, int n_out) {
  const int n = b - a;
  for (int i = 0; i < std::min(n_in, n); i++) {
    const double k = double(i + 1) / double(n_in + 1);
    for (auto& v : rows[a + i]) {
      v = 64. + (v - 64.) * k;
    }
  }
  for (int i = 0; i < std::min(n_out, n); i++) {
    const double k = double(i + 1) / double(n_out + 1);
    for (auto& v : rows[a + n - 1 - i]) {
      v = 64. + (v - 64.) * k;
    }
  }
}

// Python's int(round(clip(v, 0, 255))): round half to even
int to_u8(double v) {
  v = std::min(255., std::max(0., v));
  return (int)std::nearbyint(v);
}

void emit(std::string& out, const std::string& name, const std::vector<int>& d) {
  out += fmt::format("(define {} (new 'static 'array uint8 {}", name, d.size());
  for (size_t i = 0; i < d.size(); i += 40) {
    out += "\n ";
    for (size_t j = i; j < std::min(d.size(), i + 40); j++) {
      out += fmt::format(" {}", d[j]);
    }
  }
  out += "))\n";
}

class FaceData {
 public:
  FaceData(const json& spec) : m_spec(spec) {
    for (const auto& d : spec.at("dirs")) {
      m_dirs.push_back(fs::path(file_util::get_file_path({d.get<std::string>()})));
    }
  }

  const std::vector<u8>& file(int f, const std::string& ext) {
    const std::string name = m_spec.at("files").at(f).get<std::string>() + ext;
    auto it = m_cache.find(name);
    if (it != m_cache.end()) {
      return it->second;
    }
    // the install's recipe pass names the files by the FNV-1a 64 of the stem (short paths for Windows), dev
    // dumps by the stem itself
    const std::string stem = m_spec.at("files").at(f).get<std::string>();
    const std::string short_name =
        fmt::format("{:016x}{}", fnv1a64(std::vector<u8>(stem.begin(), stem.end())), ext);
    for (const auto& d : m_dirs) {
      const fs::path p = fs::exists(d / name) ? d / name : d / short_name;
      if (fs::exists(p)) {
        auto data = file_util::read_binary_file(p);
        if (m_spec.contains("hashes") && m_spec["hashes"].contains(name) &&
            fmt::format("{:016x}", fnv1a64(data)) != m_spec["hashes"][name].get<std::string>()) {
          lg::warn("face-tracks: {} is not the one the tracks were made on (other game version?)",
                   name);
        }
        return m_cache[name] = std::move(data);
      }
    }
    throw std::runtime_error(fmt::format(
        "face-tracks: face data {} missing: extract your ISO again (its cutscenes recipe pass)", name));
  }

  // a face-data frame (64 = none for each target), or the plain face
  std::vector<double> row(const json& r, int w) {
    if (r.is_null()) {
      return std::vector<double>(w, 64.);
    }
    const auto& b = file(r[0].get<int>(), ".blerc");
    const int fr = r[1].get<int>();
    u32 nf = 0;
    if (b.size() >= 4) {
      memcpy(&nf, b.data(), 4);
    }
    if (fr < 0 || (u32)fr >= nf || b.size() < 4 + (size_t)(fr + 1) * w) {
      throw std::runtime_error("face-tracks: a face-data frame is missing (other game version?)");
    }
    std::vector<double> out(w);
    for (int t = 0; t < w; t++) {
      out[t] = b[4 + fr * w + t];
    }
    return out;
  }

  // an eye-anim-data frame (left + right, 16 bytes)
  std::vector<u8> eye(const json& r) {
    const auto& b = file(r[0].get<int>(), ".eye");
    const int fr = r[1].get<int>();
    s16 mx = -1;
    if (b.size() >= 2) {
      memcpy(&mx, b.data(), 2);
    }
    if (fr < 0 || fr > mx || b.size() < 8 + (size_t)(fr + 1) * 16) {
      throw std::runtime_error("face-tracks: an eye frame is missing (other game version?)");
    }
    return std::vector<u8>(b.begin() + 8 + fr * 16, b.begin() + 8 + fr * 16 + 16);
  }

 private:
  const json& m_spec;
  std::vector<fs::path> m_dirs;
  std::map<std::string, std::vector<u8>> m_cache;
};

std::string join(const std::vector<std::string>& v) {
  std::string out;
  for (size_t i = 0; i < v.size(); i++) {
    out += (i ? " " : "") + v[i];
  }
  return out;
}

}  // namespace

FaceTracksTool::FaceTracksTool() : Tool("face-tracks") {}

// input: the spec; output: the GOAL file
bool FaceTracksTool::run(const ToolInput& task, const PathMap& /*path_map*/) {
  if (task.input.size() != 1 || task.output.size() != 1) {
    throw std::runtime_error(fmt::format("Invalid inputs to {} tool", name()));
  }
  const fs::path spec_path = fs::path(file_util::get_file_path({task.input.at(0)}));
  const json spec = parse_commented_json(file_util::read_text_file(spec_path), spec_path.string());
  FaceData fd(spec);

  std::vector<std::string> names, widths, starts, counts;
  std::vector<int> data;
  // (local, 2026-12-31) a spec without "tracks" (face-tracks-dragon.jsonc) gives only its kiss-style clips
  const bool has_tracks = spec.contains("tracks");
  for (const auto& tr : has_tracks ? spec.at("tracks") : json::array()) {
    const int w = tr.at("width").get<int>();
    const auto& src = tr.at("src");
    const int n = (int)src.size();
    Rows out(n);
    std::vector<double> pose;
    std::vector<int> mouth;
    if (tr.contains("pose")) {
      int t = 0;
      for (const auto& p : tr["pose"]) {
        pose.push_back((fd.row(p[0], w)[t] + fd.row(p[1], w)[t]) / 2.);
        t++;
      }
      mouth = tr.at("mouth").get<std::vector<int>>();
    }
    for (int i = 0; i < n; i++) {
      auto x = fd.row(src[i], w);
      if (!pose.empty()) {
        out[i] = pose;
        for (int t : mouth) {
          out[i][t] = x[t];
        }
      } else {
        out[i] = x;
      }
      if (tr.contains("level")) {
        const double lv = tr["level"][i].get<double>();
        for (auto& v : out[i]) {
          v = 64. + (v - 64.) * lv;
        }
      }
    }
    if (tr.contains("smooth")) {
      // each target's window mean over frames i-k .. i+k
      std::vector<double> flat((size_t)n * w);
      for (int i = 0; i < n; i++) {
        for (int t = 0; t < w; t++) {
          flat[(size_t)i * w + t] = out[i][t];
        }
      }
      int t = 0;
      for (const auto& kk : tr["smooth"]) {
        const int k = kk.get<int>();
        for (int i = 0; i < n; i++) {
          const int a = std::max(0, i - k), b = std::min(n, i + k + 1);
          out[i][t] = np_sum(&flat[(size_t)a * w + t], b - a, w) / double(b - a);
        }
        t++;
      }
    }
    for (const auto& e : tr.at("ease")) {
      ease(out, e[0].get<int>(), e[1].get<int>(), e[2].get<int>(), e[3].get<int>());
    }
    names.push_back("\"" + tr.at("name").get<std::string>() + "\"");
    widths.push_back(std::to_string(w));
    starts.push_back(std::to_string(data.size()));
    counts.push_back(std::to_string(n));
    for (const auto& r : out) {
      for (double v : r) {
        data.push_back(to_u8(v));
      }
    }
  }

  std::string txt =
      ";;-*-Lisp-*-\n"
      "(in-package goal)\n"
      ";; GENERATED by the face-tracks make step (goalc/make/FaceTracks.cpp, "
      "custom_assets/jak1/face-tracks.jsonc) from your ISO's own face data: do not edit, do not "
      "commit.\n"
      ";; Gol's and Maia's face blend-shape rows per 30 fps frame of each of their lines (zerog-obs.gc "
      "zrg-face-update).\n";
  if (has_tracks) {
    txt += "(define *zrg-face-names* (new 'static 'boxed-array :type string " + join(names) + "))\n";
    txt += "(define *zrg-face-width* (new 'static 'boxed-array :type int32 " + join(widths) + "))\n";
    txt += "(define *zrg-face-start* (new 'static 'boxed-array :type int32 " + join(starts) + "))\n";
    txt += "(define *zrg-face-count* (new 'static 'boxed-array :type int32 " + join(counts) + "))\n";
    emit(txt, "*zrg-face-data*", data);
  }
  txt +=
      ";; the win cutscene's kiss: face rows (targets per clip frame) and eye blocks "
      "(merc-eye-anim-block) by clip frame\n";
  for (const auto& k : spec.at("kiss")) {
    const int w = k.at("width").get<int>();
    std::vector<int> face, eye;
    for (const auto& r : k.at("face")) {
      for (double v : fd.row(r, w)) {
        face.push_back((int)v);
      }
    }
    // merc-eye-anim-block: int16 max-frame, 6 pad, then the frames
    const int mx = (int)k.at("eye").size() - 1;
    eye = {mx & 0xff, (mx >> 8) & 0xff, 0, 0, 0, 0, 0, 0};
    for (const auto& r : k.at("eye")) {
      for (u8 c : fd.eye(r)) {
        eye.push_back(c);
      }
    }
    const auto nm = k.at("name").get<std::string>();
    // the globals' prefix: "zrg-kiss" (Deep Space's kiss) unless the spec says ("drg-clip": Eco Island's)
    const auto pre = spec.value("prefix", std::string("zrg-kiss"));
    emit(txt, fmt::format("*{}-{}-face*", pre, nm), face);
    emit(txt, fmt::format("*{}-{}-eye*", pre, nm), eye);
  }

  const fs::path out_path = fs::path(file_util::get_file_path({task.output.at(0)}));
  file_util::create_dir_if_needed_for_file(out_path);
  if (!txt.empty() && txt.back() == '\n') {
    txt.pop_back();  // write_text_file adds the final newline
  }
  file_util::write_text_file(out_path, txt);
  lg::print("face-tracks: {} tracks, {} kiss clips\n", names.size(), spec.at("kiss").size());
  return true;
}
