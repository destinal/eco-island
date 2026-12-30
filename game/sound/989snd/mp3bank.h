// LOCAL EXPERIMENT (Eco Island): MP3 music. A level's music can be an .mp3 instead of a .MUS bank:
// the overlord's FS_LoadMusic tries <name>.mp3 first, and the loader turns MP3 data into an Mp3Bank.
// Its one sound loops the whole track, in the music volume group, so the game's music volume, fades,
// pause and music-volume-movie dips all work on it as on a .MUS. Flava (variations) don't apply.
#pragma once

#include <span>
#include <vector>

#include "soundbank.h"
#include "vagvoice.h"

#include "common/common_types.h"

#include "game/sound/common/sound_types.h"

namespace snd {

class Mp3Bank : public SoundBank {
 public:
  // true if the data looks like an MP3 file (ID3 tag or an MPEG audio frame sync)
  static bool IsMp3(std::span<u8> data);
  // decodes the whole file to 48 kHz stereo; nullptr if it can't be decoded
  static Mp3Bank* Read(std::span<u8> data);

  // the music is played with this one (snd_PlaySoundVolPanPMPB); the base class's version
  // would pass the volume on in params with vol = -1
  std::optional<std::unique_ptr<SoundHandler>> MakeHandler(VoiceManager& vm,
                                                           u32 sound_id,
                                                           s32 vol,
                                                           s32 pan,
                                                           s32 pm,
                                                           s32 pb,
                                                           s32 current_tick,
                                                           u32 owner) override;
  std::optional<std::unique_ptr<SoundHandler>> MakeHandler(VoiceManager& vm,
                                                           u32 sound_id,
                                                           s32 vol,
                                                           s32 pan,
                                                           SndPlayParams& params,
                                                           s32 current_tick,
                                                           u32 owner) override;

  std::vector<s16Output> pcm;  // 48000 Hz stereo, one loop of the track
};

class Mp3Handler : public SoundHandler {
 public:
  Mp3Handler(Mp3Bank& bank, VoiceManager& vm, s32 vol);
  ~Mp3Handler() override;

  bool Tick() override;
  SoundBank& Bank() override { return m_bank; }
  void Pause() override { m_paused = true; }
  void Unpause() override { m_paused = false; }
  u8 Group() override { return m_group; }
  void Stop() override { m_done = true; }
  void SetVolPan(s32 vol, s32 pan) override;
  void SetPMod(s32 /*mod*/) override {}
  u32 SoundID() const override { return 0; }

  s16Output Sample();

 private:
  Mp3Bank& m_bank;
  VoiceManager& m_vm;
  u8 m_group{1};  // the music group (the overlord's SetMusicVol drives groups 1 and 2)
  s32 m_vol{0x7f};
  bool m_paused{false};
  bool m_done{false};
  size_t m_pos{0};
  float m_gain{0.f};    // current, ramps toward m_target to avoid zipper noise
  float m_target{0.f};  // set every handler tick (240 Hz) from the group's master volume
};

// sum of every playing MP3 for this output sample (called by Player::Tick under its lock)
s16Output Mp3MixSample();

}  // namespace snd
