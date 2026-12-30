// LOCAL EXPERIMENT (Eco Island): MP3 music, see mp3bank.h
#include "mp3bank.h"

#include <algorithm>
#include <cstring>

#include "common/log/log.h"

#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_STDIO
#include "third-party/dr_mp3/dr_mp3.h"

namespace snd {

namespace {
// The track's level against the .MUS music: at full music volume it plays at this fraction.
// 0.70 put gc-demo2.mp3 (RMS -12.6 dBFS) at the RMS of DRAGON.MUS through the same synth (-22 dBFS,
// both measured offline through snd::Player at music volume 0x400, 2026-12-29). gc-demo6 (2026-12-30,
// RMS -20.3 dBFS, peak 25424) is mixed ~7.7 dB quieter; the author chose to raise it only as far as it
// goes without clipping (no limiter): 1.28 puts its peak (25435 after the Hermite resample) at 32557,
// ~2.4 dB under the base-game level. Recheck the peak if DRAGON.MP3 changes.
constexpr float kMp3Gain = 1.28f;
constexpr int kRate = 48000;

std::vector<Mp3Handler*>& Active() {
  static std::vector<Mp3Handler*> active;
  return active;
}

s16 Clamp16(float v) {
  return static_cast<s16>(std::clamp(v, -32768.f, 32767.f));
}
}  // namespace

bool Mp3Bank::IsMp3(std::span<u8> data) {
  if (data.size() < 4) {
    return false;
  }
  if (data[0] == 'I' && data[1] == 'D' && data[2] == '3') {
    return true;
  }
  return data[0] == 0xFF && (data[1] & 0xE0) == 0xE0;
}

Mp3Bank* Mp3Bank::Read(std::span<u8> data) {
  drmp3_config cfg{};
  drmp3_uint64 frames = 0;
  drmp3_int16* raw =
      drmp3_open_memory_and_read_pcm_frames_s16(data.data(), data.size(), &cfg, &frames, nullptr);
  if (!raw || frames == 0 || cfg.channels == 0 || cfg.sampleRate == 0) {
    lg::error("mp3 music: can't decode");
    if (raw) {
      drmp3_free(raw, nullptr);
    }
    return nullptr;
  }

  const u32 ch = cfg.channels;
  auto in = [&](s64 i, int c) -> float {
    // loop-wrapped, so the seam interpolates into the track's start
    i %= (s64)frames;
    if (i < 0) {
      i += frames;
    }
    return raw[i * ch + (ch > 1 ? c : 0)];
  };

  auto* bank = new Mp3Bank();
  const double step = (double)cfg.sampleRate / kRate;
  const size_t out_frames = (size_t)((double)frames / step);
  bank->pcm.resize(out_frames);
  // 4-point Hermite resampling to the synth's 48 kHz
  for (size_t o = 0; o < out_frames; o++) {
    double pos = o * step;
    s64 i = (s64)pos;
    float t = (float)(pos - i);
    float lr[2];
    for (int c = 0; c < 2; c++) {
      float y0 = in(i - 1, c), y1 = in(i, c), y2 = in(i + 1, c), y3 = in(i + 2, c);
      float c1 = 0.5f * (y2 - y0);
      float c2 = y0 - 2.5f * y1 + 2.f * y2 - 0.5f * y3;
      float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
      lr[c] = ((c3 * t + c2) * t + c1) * t + y1;
    }
    bank->pcm[o].left = Clamp16(lr[0]);
    bank->pcm[o].right = Clamp16(lr[1]);
  }
  drmp3_free(raw, nullptr);

  lg::info("mp3 music: {} Hz {} ch, {:.1f} s", cfg.sampleRate, ch, (double)out_frames / kRate);
  return bank;
}

std::optional<std::unique_ptr<SoundHandler>> Mp3Bank::MakeHandler(VoiceManager& vm,
                                                                  u32 /*sound_id*/,
                                                                  s32 vol,
                                                                  s32 /*pan*/,
                                                                  s32 /*pm*/,
                                                                  s32 /*pb*/,
                                                                  s32 /*current_tick*/,
                                                                  u32 /*owner*/) {
  if (pcm.empty()) {
    return std::nullopt;
  }
  return std::make_unique<Mp3Handler>(*this, vm, vol);
}

std::optional<std::unique_ptr<SoundHandler>> Mp3Bank::MakeHandler(VoiceManager& vm,
                                                                  u32 /*sound_id*/,
                                                                  s32 vol,
                                                                  s32 /*pan*/,
                                                                  SndPlayParams& params,
                                                                  s32 /*current_tick*/,
                                                                  u32 /*owner*/) {
  if (pcm.empty()) {
    return std::nullopt;
  }
  return std::make_unique<Mp3Handler>(*this, vm, vol == -1 ? params.vol.value_or(0x400) : vol);
}

Mp3Handler::Mp3Handler(Mp3Bank& bank, VoiceManager& vm, s32 vol) : m_bank(bank), m_vm(vm) {
  SetVolPan(vol, 0);
  Active().push_back(this);
}

Mp3Handler::~Mp3Handler() {
  auto& a = Active();
  a.erase(std::remove(a.begin(), a.end(), this), a.end());
}

void Mp3Handler::SetVolPan(s32 vol, s32 /*pan*/) {
  if (vol == VOLUME_DONT_CHANGE) {
    return;
  }
  // same scale as the MIDI music's handler: 0x400 = full (0..0x7f), negative = raw 0..0x7f
  m_vol = std::clamp(vol >= 0 ? (0x7f * vol) >> 10 : -vol, 0, 0x7f);
}

bool Mp3Handler::Tick() {
  // the group's master volume, with the same square curve the synth's voices get
  float group = (float)m_vm.AdjustVolToGroup(0x7ffe, m_group) / 0x7ffe;
  m_target = kMp3Gain * group * ((float)m_vol / 0x7f);
  return m_done;
}

s16Output Mp3Handler::Sample() {
  if (m_paused || m_done) {
    return {};
  }
  m_gain += (m_target - m_gain) * (1.f / 256.f);
  const s16Output& s = m_bank.pcm[m_pos];
  if (++m_pos >= m_bank.pcm.size()) {
    m_pos = 0;  // loop
  }
  return {Clamp16(s.left * m_gain), Clamp16(s.right * m_gain)};
}

s16Output Mp3MixSample() {
  s16Output out{};
  for (auto* h : Active()) {
    out += h->Sample();
  }
  return out;
}

}  // namespace snd
