// ge_music_player.cpp - see ge_music_player.h.

#include "ge_music_player.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <system_error>
#include <thread>
#include <vector>

#include <rex/audio/compressed_audio.h>

namespace ge::music {

// The levels were measured on the decoded recordings (RMS over the whole track).
const Track kTracks[kTrackCount] = {
    {"Runway", "", "Runway", -19.8f, false},
    {"Runway Plane", "runwayending", "Runway, the plane taking off", -19.1f, true},
    {"The Basement", "basement", "multiplayer", -21.0f, false},
    {"Bungeee", "bungee", "Dam and Surface 1, action; Surface 2, background", -25.6f, false},
    {"Jungle", "", "Jungle", -33.7f, false},
    {"Runway X", "", "multiplayer", -19.1f, false},
    {"Surface 1", "surface", "Surface 1", -17.9f, false},
    {"Multiplayer Death", "", "a death in multiplayer", -22.4f, true},
    {"Captured (Surface)", "surface2ending", "Surface 2, captured", -17.8f, true},
    {"Captured (Statue)", "statueending", "Statue, captured", -28.6f, true},
    {"Frigate (beta)", "frigateoutro frigateending", "Frigate, leaving", -22.8f, true},
    {"Mission Select", "folders missionfolders menu", "the menus", -22.7f, false},
    {"James Bond Theme", "bondtheme jamesbond intro", "the opening", -17.0f, false},
    {"Train", "", "Train", -21.4f, false},
    {"Depot", "", "Depot", -19.7f, false},
    {"Citadel", "", "multiplayer", -19.8f, false},
    {"Unsquare Water Dance", "", "multiplayer", -28.2f, false},
    {"Facility", "", "Facility", -22.8f, false},
    {"Control", "", "Control", -19.9f, false},
    {"Dam", "", "Dam", -20.5f, false},
    {"Frigate", "", "Frigate", -19.5f, false},
    {"Archives", "", "Archives", -25.8f, false},
    {"Silo", "", "Silo", -16.7f, false},
    {"Surface 2 X", "", "multiplayer", -18.8f, false},
    {"Streets", "", "Streets", -20.6f, false},
    {"Bunker 1", "bunker bunkeri", "Bunker 1", -23.9f, false},
    {"Bunker 2", "bunkerii", "Bunker 2", -21.2f, false},
    {"Statue", "statuepark", "Statue", -23.2f, false},
    {"Elevator (Control)", "controlelevator", "Control, the lift", -29.2f, false},
    {"Cradle", "antennacradle", "Cradle", -21.0f, false},
    {"Elevator (Caverns)", "cavernselevator", "Caverns, the lift", -25.3f, false},
    {"Egyptian", "egypt egyptiantemple", "Egyptian", -18.8f, false},
    {"007 Watch Theme", "watchtheme watch watchmusic pause", "the watch (pause)", -23.3f, false},
    {"Aztec", "azteccomplex", "Aztec", -20.7f, false},
    {"Caverns", "watercaverns", "Caverns", -21.7f, false},
    {"Mission Death", "death", "a death in a mission", -15.7f, false},
    {"Surface 2", "", "Surface 2", -22.2f, false},
    {"Train X", "", "Train, action", -19.3f, false},
    {"Facility X", "", "Facility, action", -19.8f, false},
    {"Depot X", "", "Depot, action", -18.9f, false},
    {"Control X", "", "multiplayer", -16.8f, false},
    {"Caverns X", "", "multiplayer", -18.1f, false},
    {"Dam X", "", "multiplayer", -21.3f, false},
    {"Frigate X", "", "multiplayer", -19.0f, false},
    {"Archives X", "", "Archives, action", -19.1f, false},
    {"Silo X", "", "Silo, action", -18.1f, false},
    {"Streets X", "", "Streets, action", -24.2f, false},
    {"Bunker 1 X", "", "Bunker 1, action", -22.6f, false},
    {"Bunker 2 X", "", "Bunker 2, action", -20.2f, false},
    {"Jungle X", "", "Jungle, action", -16.7f, false},
    {"Nintendo and Rareware", "nintendorareware rareware rarelogo", "the logos", -15.3f, false},
    {"Statue X", "", "Statue, action", -18.6f, false},
    {"Aztec X", "", "Aztec, action", -19.3f, false},
    {"Egyptian X", "egyptx", "Egyptian, action", -14.4f, false},
    {"Cradle X", "", "Cradle, action", -18.6f, false},
    {"Ending Theme", "credits ending", "the credits", -18.1f, false},
};

std::string Normalise(std::string_view name) {
  std::string out;
  for (const char c : name) {
    const auto u = static_cast<unsigned char>(c);
    if (u < 128 && std::isalnum(u)) out += static_cast<char>(std::tolower(u));
  }
  return out;
}

namespace {

int ExactTrack(const std::string& key) {
  if (key.empty()) return -1;
  for (int i = 0; i < kTrackCount; ++i) {
    if (Normalise(kTracks[i].name) == key) return i;
    std::istringstream words(kTracks[i].aliases);
    for (std::string alias; words >> alias;) {
      if (alias == key) return i;
    }
  }
  return -1;
}

}  // namespace

int TrackForName(std::string_view stem) {
  std::string key = Normalise(stem);
  if (const int track = ExactTrack(key); track >= 0) return track;
  // "08 - Dam", "GoldenEye 007 - 08 Dam", "08Goldeneye 64 - Dam".
  for (bool again = true; again;) {
    again = false;
    const size_t digits = std::min(key.find_first_not_of("0123456789"), key.size());
    if (digits) {
      key.erase(0, digits);
      again = true;
    }
    if (key.starts_with("goldeneye")) {
      key.erase(0, 9);
      again = true;
    }
    if (const int track = ExactTrack(key); track >= 0) return track;
  }
  return -1;
}

bool PlayableEnding(const std::filesystem::path& file) {
  // (string() throws on an older Windows for letters its code page does not have.)
  const std::u8string u8 = file.extension().u8string();
  std::string ending(u8.begin(), u8.end());
  for (char& c : ending) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  if (ending == ".wav") return true;
  using rex::audio::CompressedFormat;
  if (ending == ".mp3") return rex::audio::CanDecode(CompressedFormat::kMp3);
  if (ending == ".flac") return rex::audio::CanDecode(CompressedFormat::kFlac);
  if (ending == ".ogg") return rex::audio::CanDecode(CompressedFormat::kVorbis);
  return false;
}

std::filesystem::path FindFile(const std::filesystem::path& folder, int track) {
  std::filesystem::path found;
  std::error_code ec;
  std::filesystem::directory_iterator it(folder, ec), end;
  for (; !ec && it != end; it.increment(ec)) {
    std::error_code file_ec;
    if (!it->is_regular_file(file_ec) || !PlayableEnding(it->path())) continue;
    const std::u8string stem = it->path().stem().u8string();
    if (TrackForName({reinterpret_cast<const char*>(stem.data()), stem.size()}) != track) continue;
    // Two files for one track: always the same one, whatever order the folder is in.
    if (found.empty() || it->path().filename() < found.filename()) found = it->path();
  }
  return found;
}

namespace {

constexpr int kRate = 48000;

std::FILE* OpenFile(const std::filesystem::path& path) {
#ifdef _WIN32
  return _wfopen(path.c_str(), L"rb");
#else
  return std::fopen(path.c_str(), "rb");
#endif
}
bool SeekFile(std::FILE* f, int64_t at, int whence) {
#ifdef _WIN32
  return _fseeki64(f, at, whence) == 0;
#else
  return fseeko(f, static_cast<off_t>(at), whence) == 0;
#endif
}
int64_t TellFile(std::FILE* f) {
#ifdef _WIN32
  return _ftelli64(f);
#else
  return static_cast<int64_t>(ftello(f));
#endif
}

// Stereo float frames at the file's own rate.
class Decoder {
 public:
  virtual ~Decoder() = default;
  virtual size_t Read(float* out, size_t frames) = 0;  // 0 at the end
  virtual bool Seek(uint64_t frame) = 0;
  uint32_t rate = 0;
  uint64_t loop_start = 0;  // frames, from the file's own loop points
  uint64_t loop_end = 0;    // 0 = the end of the file
};

// Interleaved frames of any channel count to stereo, in place in `out`.
void ToStereo(const float* in, uint32_t channels, float* out, size_t frames) {
  for (size_t i = 0; i < frames; ++i) {
    const float* s = in + i * channels;
    const float left = s[0], right = channels > 1 ? s[1] : s[0];
    out[2 * i] = left;
    out[2 * i + 1] = right;
  }
}

class WavDecoder : public Decoder {
 public:
  static std::unique_ptr<Decoder> Open(const std::filesystem::path& path) {
    auto d = std::make_unique<WavDecoder>();
    d->file_ = OpenFile(path);
    return d->file_ && d->ReadHeader() ? std::move(d) : nullptr;
  }
  ~WavDecoder() override {
    if (file_) std::fclose(file_);
  }
  size_t Read(float* out, size_t frames) override {
    frames = static_cast<size_t>(std::min<uint64_t>(frames, frames_ - at_));
    if (!frames) return 0;
    const uint32_t bytes = channels_ * bits_ / 8;
    raw_.resize(frames * bytes);
    frames = std::fread(raw_.data(), bytes, frames, file_);
    at_ += frames;
    if (!frames) at_ = frames_;
    samples_.resize(frames * channels_);
    const uint8_t* p = raw_.data();
    for (float& s : samples_) {
      s = Sample(p);
      p += bits_ / 8;
    }
    ToStereo(samples_.data(), channels_, out, frames);
    return frames;
  }
  bool Seek(uint64_t frame) override {
    at_ = std::min(frame, frames_);
    return SeekFile(file_, data_ + static_cast<int64_t>(at_ * (channels_ * bits_ / 8)), SEEK_SET);
  }

 private:
  static uint32_t U32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | uint32_t{p[3]} << 24; }
  static uint32_t U16(const uint8_t* p) { return p[0] | p[1] << 8; }
  float Sample(const uint8_t* p) const {
    float v = 0;
    if (float_) {
      if (bits_ == 64) {
        double d;
        std::memcpy(&d, p, 8);
        v = static_cast<float>(d);
      } else {
        std::memcpy(&v, p, 4);
      }
      return std::isfinite(v) ? std::clamp(v, -4.0f, 4.0f) : 0.0f;
    }
    switch (bits_) {
      case 8: return (static_cast<int>(p[0]) - 128) / 128.0f;
      case 16: return static_cast<int16_t>(U16(p)) / 32768.0f;
      case 24: return static_cast<int32_t>((p[0] << 8 | p[1] << 16 | uint32_t{p[2]} << 24)) / 2147483648.0f;
      default: return static_cast<int32_t>(U32(p)) / 2147483648.0f;
    }
  }
  bool ReadHeader() {
    uint8_t h[12];
    if (std::fread(h, 1, 12, file_) != 12 || std::memcmp(h, "RIFF", 4) || std::memcmp(h + 8, "WAVE", 4)) return false;
    if (!SeekFile(file_, 0, SEEK_END)) return false;
    const int64_t size = TellFile(file_);
    uint64_t data_bytes = 0;
    for (int64_t at = 12; at + 8 <= size;) {
      uint8_t c[8];
      if (!SeekFile(file_, at, SEEK_SET) || std::fread(c, 1, 8, file_) != 8) break;
      const uint64_t length = U32(c + 4);
      const int64_t body = at + 8;
      if (!std::memcmp(c, "fmt ", 4)) {
        uint8_t f[40] = {};
        if (length < 16 || std::fread(f, 1, static_cast<size_t>(std::min<uint64_t>(length, 40)), file_) < 16) return false;
        uint32_t tag = U16(f);
        if (tag == 0xFFFE && length >= 26) tag = U16(f + 24);  // extensible: the real one
        channels_ = U16(f + 2);
        rate = U32(f + 4);
        bits_ = U16(f + 14);
        float_ = tag == 3;
        if (tag != 1 && tag != 3) return false;
      } else if (!std::memcmp(c, "data", 4) && !data_) {
        data_ = body;
        // A size left open by a streaming writer: up to the end of the file.
        data_bytes = std::min<uint64_t>(length, static_cast<uint64_t>(size - body));
      } else if (!std::memcmp(c, "smpl", 4) && length >= 60) {
        uint8_t s[60];
        if (std::fread(s, 1, 60, file_) == 60 && U32(s + 28) > 0) {
          loop_start = U32(s + 44);
          loop_end = uint64_t{U32(s + 48)} + 1;  // the last frame played
        }
      }
      at = body + static_cast<int64_t>(length + (length & 1));
    }
    const bool bits_ok = float_ ? bits_ == 32 || bits_ == 64 : bits_ == 8 || bits_ == 16 || bits_ == 24 || bits_ == 32;
    if (!data_ || !channels_ || channels_ > 16 || !bits_ok) return false;
    frames_ = data_bytes / (channels_ * bits_ / 8);
    return frames_ > 0 && Seek(0);
  }

  std::FILE* file_ = nullptr;
  int64_t data_ = 0;
  uint64_t frames_ = 0, at_ = 0;
  uint32_t channels_ = 0, bits_ = 0;
  bool float_ = false;
  std::vector<uint8_t> raw_;
  std::vector<float> samples_;
};

// LOOPSTART, LOOPLENGTH and LOOPEND comments (samples), as game music carries them.
struct LoopComments {
  uint64_t start = 0, length = 0, end = 0;
  bool any = false;
  void Add(const char* text, size_t size) {
    const std::string line(text, size);
    const size_t eq = line.find('=');
    if (eq == std::string::npos) return;
    const std::string key = Normalise(line.substr(0, eq));
    const uint64_t value = std::strtoull(line.c_str() + eq + 1, nullptr, 10);
    if (key == "loopstart") start = value, any = true;
    if (key == "looplength") length = value;
    if (key == "loopend") end = value;
  }
  void Apply(Decoder& d) const {
    if (!any) return;
    d.loop_start = start;
    d.loop_end = length ? start + length : end;
  }
};

// MP3, FLAC and Ogg Vorbis: the SDK's reader (rex/audio/compressed_audio.h), over
// the libavcodec it has for the game's own sound.
class PackedDecoder : public Decoder {
 public:
  static std::unique_ptr<Decoder> Open(const std::filesystem::path& path) {
    std::FILE* file = OpenFile(path);
    if (!file) return nullptr;
    std::vector<uint8_t> bytes;
    if (SeekFile(file, 0, SEEK_END)) {
      const int64_t size = TellFile(file);
      if (size > 0 && size <= kLargest && SeekFile(file, 0, SEEK_SET)) {
        bytes.resize(static_cast<size_t>(size));
        bytes.resize(std::fread(bytes.data(), 1, bytes.size(), file));
      }
    }
    std::fclose(file);
    if (bytes.empty()) return nullptr;
    auto d = std::make_unique<PackedDecoder>();
    d->audio_ = rex::audio::CompressedAudio::Open(std::move(bytes));
    if (!d->audio_) return nullptr;
    d->rate = d->audio_->rate();
    LoopComments loops;
    for (const std::string& line : d->audio_->comments()) loops.Add(line.data(), line.size());
    loops.Apply(*d);
    return d;
  }
  size_t Read(float* out, size_t frames) override { return audio_->Read(out, frames); }
  bool Seek(uint64_t frame) override { return audio_->Seek(frame); }

 private:
  static constexpr int64_t kLargest = int64_t{512} << 20;  // kept in memory while it plays
  std::unique_ptr<rex::audio::CompressedAudio> audio_;
};

// By content, so a file with the wrong ending still plays.
std::unique_ptr<Decoder> OpenDecoder(const std::filesystem::path& path) {
  std::unique_ptr<Decoder> d = WavDecoder::Open(path);
  if (!d) d = PackedDecoder::Open(path);
  return d && d->rate >= 4000 && d->rate <= 768000 ? std::move(d) : nullptr;
}

// Any rate to 48 kHz: a windowed sinc, its position kept exactly so that long
// tracks and loops do not drift.
class Resampler {
 public:
  explicit Resampler(uint32_t rate) : rate_(rate) {
    if (rate == kRate) return;
    cut_ = std::min(1.0, static_cast<double>(kRate) / rate) * 0.95;
    half_ = static_cast<int>(std::ceil(16 / cut_));
    table_.resize(static_cast<size_t>(kPhases + 1) * half_ * 2);
    for (int p = 0; p <= kPhases; ++p) {
      float* row = Row(p);
      double sum = 0;
      for (int i = 0; i < half_ * 2; ++i) {
        const double x = i - (half_ - 1) - static_cast<double>(p) / kPhases;
        const double w = 0.42 + 0.5 * std::cos(kPi * x / half_) + 0.08 * std::cos(2 * kPi * x / half_);
        const double s = x == 0 ? cut_ : std::sin(kPi * x * cut_) / (kPi * x);
        row[i] = static_cast<float>(std::abs(x) >= half_ ? 0 : s * w);
        sum += row[i];
      }
      for (int i = 0; i < half_ * 2; ++i) row[i] = static_cast<float>(row[i] / sum);
    }
    in_.assign(static_cast<size_t>(half_ - 1) * 2, 0.0f);
  }
  // Takes `frames` more stereo frames and appends what they make to `out`.
  void Feed(const float* data, size_t frames, std::vector<float>& out) {
    if (table_.empty()) {
      out.insert(out.end(), data, data + frames * 2);
      return;
    }
    in_.insert(in_.end(), data, data + frames * 2);
    const size_t have = in_.size() / 2;
    size_t at = 0;
    for (;; ) {
      if (at + half_ * 2 > have) break;
      const uint64_t phase = static_cast<uint64_t>(frac_) * kPhases;
      const float* a = Row(static_cast<int>(phase / kRate));
      const float* b = a + half_ * 2;
      const float t = static_cast<float>(phase % kRate) / kRate;
      const float* s = in_.data() + at * 2;
      float left = 0, right = 0;
      for (int i = 0; i < half_ * 2; ++i) {
        const float k = a[i] + (b[i] - a[i]) * t;
        left += s[2 * i] * k;
        right += s[2 * i + 1] * k;
      }
      out.push_back(left);
      out.push_back(right);
      frac_ += rate_;
      at += frac_ / kRate;
      frac_ %= kRate;
    }
    at = std::min(at, have);  // a step longer than what is left cannot happen: a row is longer
    in_.erase(in_.begin(), in_.begin() + static_cast<ptrdiff_t>(at * 2));
  }

 private:
  static constexpr int kPhases = 256;
  static constexpr double kPi = 3.14159265358979323846;
  float* Row(int p) { return table_.data() + static_cast<size_t>(p) * half_ * 2; }
  uint32_t rate_;
  uint32_t frac_ = 0;  // of a source frame, in 48000ths
  double cut_ = 1;
  int half_ = 0;
  std::vector<float> table_, in_;
};

std::string PathKey(const std::filesystem::path& file) {
  std::error_code ec;
  const uint64_t size = std::filesystem::file_size(file, ec);
  const auto time = std::filesystem::last_write_time(file, ec).time_since_epoch().count();
  const std::u8string name = file.filename().u8string();
  return std::to_string(size) + ' ' + std::to_string(static_cast<int64_t>(time)) + ' ' +
         std::string(name.begin(), name.end());
}

}  // namespace

class Voice {
 public:
  std::filesystem::path file;
  float level = 0;
  bool once = false;

  // The feeding thread's own.
  std::unique_ptr<Decoder> decoder;
  std::unique_ptr<Resampler> resampler;
  uint64_t at = 0;            // frames read since the start of the file
  uint64_t since_loop = 0;    // frames read since the last loop (none: the file is broken)
  std::vector<float> chunk, converted;

  std::atomic<bool> ready{false};  // the loudness is known
  std::atomic<float> gain{1.0f};

  std::mutex lock;  // the rest
  std::vector<float> ring = std::vector<float>(kRate * 2);  // one second
  size_t head = 0, count = 0;                                // floats
  bool ended = false;                                        // nothing more comes
  bool paused = false;
  std::atomic<bool> stopped{false};
  float ramp = 1.0f;  // 0..1: fades over one frame at a stop or pause, so it does not click
};

namespace {

// Never destroyed: the threads may still run while the program ends.
struct Shared {
  std::mutex lock;
  std::vector<VoicePtr> voices;
  std::condition_variable wake;
  bool running = false;
  std::atomic<float> volume{0.335f};

  std::mutex level_lock;
  std::filesystem::path level_file;
  std::map<std::string, float> levels;  // PathKey -> dB
};
Shared& S() {
  static Shared* shared = new Shared;
  return *shared;
}

// The loudness of a whole file: RMS in dB, silence left out.
float Measure(const std::filesystem::path& file, const Voice& voice) {
  const std::unique_ptr<Decoder> d = OpenDecoder(file);
  if (!d) return -20.0f;
  std::vector<float> buffer(static_cast<size_t>(d->rate / 5) * 2);
  double sum = 0;
  uint64_t count = 0;
  while (const size_t frames = d->Read(buffer.data(), buffer.size() / 2)) {
    double part = 0;
    for (size_t i = 0; i < frames * 2; ++i) part += static_cast<double>(buffer[i]) * buffer[i];
    if (part / static_cast<double>(frames * 2) > 1e-5) {  // -50 dB
      sum += part;
      count += frames * 2;
    }
    if (voice.stopped) break;  // only a hint; an early end is not stored
  }
  return count ? static_cast<float>(10 * std::log10(sum / static_cast<double>(count))) : -60.0f;
}

void SetGain(Voice& voice, float level) {
  voice.gain = std::pow(10.0f, std::clamp(voice.level - level, -40.0f, 18.0f) / 20.0f);
  voice.ready = true;
}

void FindLevel(const VoicePtr& voice) {
  const std::string key = PathKey(voice->file);
  {
    std::lock_guard guard(S().level_lock);
    if (const auto it = S().levels.find(key); it != S().levels.end()) {
      SetGain(*voice, it->second);
      return;
    }
  }
  // The first time only, and off the feeding thread: a long file takes a moment.
  std::thread([voice, key] {
    const float level = Measure(voice->file, *voice);
    SetGain(*voice, level);
    S().wake.notify_all();
    std::lock_guard guard(S().level_lock);
    if (voice->stopped || S().level_file.empty()) return;
    S().levels[key] = level;
    std::ofstream out(S().level_file, std::ios::binary | std::ios::app);
    out << level << ' ' << key << '\n';
  }).detach();
}

// Fills a voice's ring. False when there was nothing to do.
bool Feed(Voice& v) {
  size_t room;
  {
    std::lock_guard guard(v.lock);
    if (v.stopped || v.ended) return false;
    room = v.ring.size() - v.count;
  }
  if (room < v.ring.size() / 4) return false;
  bool ended = false;
  v.converted.clear();
  constexpr size_t kChunk = 2048;
  v.chunk.resize(kChunk * 2);
  // Half the room at a time: a chunk may go past the target by its own length.
  while (v.converted.size() < room / 2 && !ended) {
    size_t want = kChunk;
    const uint32_t up = kRate / v.decoder->rate + 1;
    want = std::max<size_t>(64, want / up);
    Decoder& d = *v.decoder;
    const uint64_t end = v.once ? 0 : d.loop_end;
    if (end && v.at < end) want = static_cast<size_t>(std::min<uint64_t>(want, end - v.at));
    const size_t got = end && v.at >= end ? 0 : d.Read(v.chunk.data(), want);
    if (got) {
      v.resampler->Feed(v.chunk.data(), got, v.converted);
      v.at += got;
      v.since_loop += got;
      continue;
    }
    const uint64_t start = !end || d.loop_start < end ? d.loop_start : 0;
    if (v.once || !v.since_loop) {
      ended = true;
    } else if (start < v.at && d.Seek(start)) {
      v.at = start;
      v.since_loop = 0;
    } else if (d.Seek(0)) {
      v.at = 0;
      v.since_loop = 0;
    } else {
      ended = true;
    }
  }
  std::lock_guard guard(v.lock);
  const size_t n = std::min(v.converted.size(), v.ring.size() - v.count);
  size_t to = (v.head + v.count) % v.ring.size();
  for (size_t i = 0; i < n; ++i) {
    v.ring[to] = v.converted[i];
    if (++to == v.ring.size()) to = 0;
  }
  v.count += n;
  v.ended = ended;
  return true;
}

void FeedMain() {
  Shared& s = S();
  for (;;) {
    std::vector<VoicePtr> voices;
    {
      std::unique_lock guard(s.lock);
      if (s.voices.empty()) {
        s.wake.wait(guard, [&] { return !s.voices.empty(); });
      } else {
        s.wake.wait_for(guard, std::chrono::milliseconds(40));
      }
      voices = s.voices;
    }
    for (const VoicePtr& v : voices) Feed(*v);
  }
}

float SwapFloat(float v) {
  uint32_t u;
  std::memcpy(&u, &v, 4);
  u = __builtin_bswap32(u);
  std::memcpy(&v, &u, 4);
  return v;
}

}  // namespace

void SetLevelFile(const std::filesystem::path& file) {
  Shared& s = S();
  std::lock_guard guard(s.level_lock);
  s.level_file = file;
  s.levels.clear();
  std::ifstream in(file, std::ios::binary);
  for (std::string line; std::getline(in, line);) {
    const size_t space = line.find(' ');
    if (space == std::string::npos) continue;
    const float level = std::strtof(line.c_str(), nullptr);
    if (std::isfinite(level) && level <= 12.0f && level >= -100.0f) s.levels[line.substr(space + 1)] = level;
  }
}

VoicePtr Play(const std::filesystem::path& file, float level, bool once) {
  auto voice = std::make_shared<Voice>();
  voice->decoder = OpenDecoder(file);
  if (!voice->decoder) return nullptr;
  voice->file = file;
  voice->level = level;
  voice->once = once;
  voice->resampler = std::make_unique<Resampler>(voice->decoder->rate);
  FindLevel(voice);
  Shared& s = S();
  {
    std::lock_guard guard(s.lock);
    s.voices.push_back(voice);
    if (!s.running) {
      s.running = true;
      std::thread(FeedMain).detach();
    }
  }
  s.wake.notify_all();
  return voice;
}

void Stop(const VoicePtr& voice) {
  if (!voice) return;
  std::lock_guard guard(voice->lock);
  voice->stopped = true;
}

void Pause(const VoicePtr& voice, bool paused) {
  if (!voice) return;
  std::lock_guard guard(voice->lock);
  voice->paused = paused;
}

void SetVolume(float volume) { S().volume = volume; }

void Mix(float* frame, uint32_t samples) {
  Shared& s = S();
  std::lock_guard guard(s.lock);
  if (s.voices.empty()) return;
  const float volume = s.volume;
  std::erase_if(s.voices, [&](const VoicePtr& voice) -> bool {
    Voice& v = *voice;
    std::lock_guard voice_guard(v.lock);
    const bool silent = v.stopped || v.paused;
    if (silent && (v.ramp == 0.0f || !v.ready || !v.count)) {
      v.ramp = 0.0f;
      return v.stopped.load();
    }
    if (!v.ready) return false;
    const float gain = v.gain * volume;
    const float step = (silent ? -1.0f : 1.0f) / static_cast<float>(samples);
    for (uint32_t i = 0; i < samples && v.count >= 2; ++i) {
      v.ramp = std::clamp(v.ramp + step, 0.0f, 1.0f);
      const float g = gain * v.ramp;
      frame[i] = SwapFloat(SwapFloat(frame[i]) + v.ring[v.head] * g);
      frame[samples + i] = SwapFloat(SwapFloat(frame[samples + i]) + v.ring[v.head + 1] * g);
      v.head = (v.head + 2) % v.ring.size();
      v.count -= 2;
    }
    if (silent) v.ramp = 0.0f;
    return v.stopped || (v.ended && v.count < 2);
  });
}

}  // namespace ge::music
