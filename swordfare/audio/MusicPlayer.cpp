#include "MusicPlayer.h"

#include <SDL3/SDL.h>
#include <mpg123.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace swordfare::audio {
namespace {
constexpr std::size_t max_mp3 = 32 * 1024 * 1024;
constexpr std::size_t max_pcm = 128 * 1024 * 1024;
constexpr std::size_t max_chunk = 64 * 1024;

struct Fd {
    int value = -1;
    explicit Fd(int fd = -1) : value(fd) {}
    ~Fd() { if (value >= 0) close(value); }
    Fd(const Fd &) = delete;
    Fd &operator=(const Fd &) = delete;
    void replace(int fd) { if (value >= 0) close(value); value = fd; }
};

bool open_track(const std::filesystem::path &root, std::string_view input, Fd &result, bool allow_extensionless = false) {
    if (input.empty() || input.size() > 4096 || input.find('\0') != input.npos) return false;
    std::filesystem::path path(input);
    if (path.is_absolute()) {
        path = path.lexically_relative(root);
        if (path.empty()) return false;
    }
    if (path.is_absolute() ||
        (path.extension() != ".mp3" && !(allow_extensionless && path.extension().empty()))) return false;
    std::vector<std::filesystem::path> parts;
    for (const auto &part : path) {
        if (part.empty() || part == "." || part == "..") return false;
        parts.push_back(part);
    }
    if (parts.empty() || parts.size() > 32) return false;
    Fd dir(open(root.c_str(), O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW));
    if (dir.value < 0) return false;
    for (std::size_t n = 0; n + 1 < parts.size(); ++n) {
        dir.replace(openat(dir.value, parts[n].c_str(),
                           O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW));
        if (dir.value < 0) return false;
    }
    result.replace(openat(dir.value, parts.back().c_str(), O_RDONLY | O_CLOEXEC |
                          O_NOFOLLOW | O_NONBLOCK));
    struct stat info{};
    return result.value >= 0 && fstat(result.value, &info) == 0 &&
           S_ISREG(info.st_mode) && info.st_size > 0 &&
           static_cast<std::uintmax_t>(info.st_size) <= max_mp3;
}

struct MpgLifetime {
    bool ready = mpg123_init() == MPG123_OK;
    ~MpgLifetime() { if (ready) mpg123_exit(); }
};

struct Pcm {
    SDL_AudioSpec format{};
    std::vector<unsigned char> bytes;
};

bool decode(Fd &fd, Pcm &pcm, std::string &error) {
    static const MpgLifetime mpg;
    if (!mpg.ready) { error = "mpg123 initialization failed"; return false; }
    using Decoder = std::unique_ptr<mpg123_handle, decltype(&mpg123_delete)>;
    Decoder decoder(mpg123_new(nullptr, nullptr), mpg123_delete);
    if (!decoder || mpg123_format_none(decoder.get()) != MPG123_OK) {
        error = "could not allocate signed 16-bit MP3 decoder"; return false;
    }
    mpg123_param(decoder.get(), MPG123_ADD_FLAGS, MPG123_QUIET, 0.0);
    const long *rates = nullptr;
    std::size_t count = 0;
    mpg123_rates(&rates, &count);
    for (std::size_t n = 0; n < count; ++n) {
        if (mpg123_format(decoder.get(), rates[n], MPG123_MONO | MPG123_STEREO,
                          MPG123_ENC_SIGNED_16) != MPG123_OK) {
            error = "could not initialize MP3 sample formats"; return false;
        }
    }
    if (mpg123_open_fd(decoder.get(), fd.value) != MPG123_OK) {
        error = "could not open MP3 bitstream"; return false;
    }
    std::array<unsigned char, 16 * 1024> chunk{};
    for (;;) {
        std::size_t ready = 0;
        const int status = mpg123_read(decoder.get(), chunk.data(), chunk.size(), &ready);
        if (status == MPG123_NEW_FORMAT) {
            long rate = 0;
            int channels = 0, encoding = 0;
            if (mpg123_getformat(decoder.get(), &rate, &channels, &encoding) != MPG123_OK ||
                rate < 8000 || rate > 48000 || (channels != 1 && channels != 2) ||
                encoding != MPG123_ENC_SIGNED_16 ||
                (!pcm.bytes.empty() && (rate != pcm.format.freq || channels != pcm.format.channels))) {
                error = "unsupported or changing MP3 format"; return false;
            }
            pcm.format = {SDL_AUDIO_S16, channels, static_cast<int>(rate)};
        } else if (status != MPG123_OK && status != MPG123_DONE) {
            error = "invalid or incomplete MP3 data"; return false;
        }
        if (ready > chunk.size() || ready > max_pcm - pcm.bytes.size()) {
            error = "decoded MP3 exceeds playback budget"; return false;
        }
        pcm.bytes.insert(pcm.bytes.end(), chunk.begin(), chunk.begin() + ready);
        if (status == MPG123_DONE) break;
        if (!ready && status != MPG123_NEW_FORMAT) { error = "MP3 decode stalled"; return false; }
    }
    if (pcm.bytes.empty() || !pcm.format.channels ||
        pcm.bytes.size() % (2U * static_cast<unsigned>(pcm.format.channels)) != 0) {
        error = "no complete MP3 PCM frames"; return false;
    }
    return true;
}

struct StreamLock {
    SDL_AudioStream *p;
    bool locked;
    explicit StreamLock(SDL_AudioStream *s) : p(s), locked(SDL_LockAudioStream(s)) {}
    ~StreamLock() { if (locked) SDL_UnlockAudioStream(p); }
};
} // namespace

struct MusicPlayer::Impl {
    explicit Impl(std::filesystem::path r, std::vector<std::filesystem::path> mods)
        : root(std::move(r)), mod_roots(std::move(mods)) {}
    ~Impl() {
        if (stream) SDL_DestroyAudioStream(stream);
        if (owns_sdl) SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }

    static void SDLCALL feed(void *capture, SDL_AudioStream *s, int additional, int) {
        auto &self = *static_cast<Impl *>(capture);
        if (!self.playing || self.failed || additional <= 0 || self.pcm.bytes.empty()) return;
        const std::size_t frame = 2U * static_cast<unsigned>(self.pcm.format.channels);
        std::size_t left = std::min(max_chunk,
            (static_cast<std::size_t>(additional) + frame - 1) / frame * frame);
        while (left) {
            if (self.cursor == self.pcm.bytes.size()) {
                if (!self.looping) {
                    if (!self.flushed) {
                        self.failed = !SDL_FlushAudioStream(s);
                        self.flushed = true;
                    }
                    return;
                }
                self.cursor = 0;
            }
            const auto count = std::min(left, self.pcm.bytes.size() - self.cursor);
            if (!SDL_PutAudioStreamData(s, self.pcm.bytes.data() + self.cursor,
                                       static_cast<int>(count))) {
                self.failed = true;
                return;
            }
            self.cursor += count;
            self.submitted += count;
            left -= count;
        }
    }

    bool sdl_fail() { error = SDL_GetError(); return false; }
    std::filesystem::path root;
    std::vector<std::filesystem::path> mod_roots;
    Pcm pcm;
    SDL_AudioStream *stream = nullptr;
    std::string error;
    std::size_t cursor = 0;
    std::size_t submitted = 0;
    std::string track;
    float volume = 1.0f;
    bool loop_setting = false;
    bool looping = false;
    bool playing = false;
    bool flushed = false;
    bool failed = false;
    bool owns_sdl = false;
};

MusicPlayer::MusicPlayer(std::filesystem::path root, std::vector<std::filesystem::path> mods)
    : impl_(std::make_unique<Impl>(std::filesystem::absolute(std::move(root)).lexically_normal(),
                                  std::move(mods))) {}
MusicPlayer::~MusicPlayer() = default;

bool MusicPlayer::LoadFile(std::string_view path) {
    auto &p = *impl_;
    p.error.clear();
    Fd file;
    // Stock calls use a bare resource suffix (e.g. 1-hero2), which
    // Android converts to a normalized raw resource name.
    std::vector<std::string> candidates;
    std::vector<std::string> mod_candidates;
    const bool bare = !path.empty() && path.size() <= 128 &&
        std::all_of(path.begin(), path.end(), [](const char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                   (c >= '0' && c <= '9') || c == '-' || c == '_';
        });
    if (bare) {
        std::string suffix(path);
        std::replace(suffix.begin(), suffix.end(), '-', '_');
        const std::string original(path);
        mod_candidates={suffix+".mp3",suffix,original+".mp3",original,
                        "music_"+suffix+".mp3","music_"+original+".mp3"};
        candidates = {"music_" + suffix + ".mp3", suffix + ".mp3"};
    } else {
        candidates.emplace_back(path);
    }
    std::string resolved;
    for (const auto& root:p.mod_roots) {
        for (const auto& candidate:mod_candidates) {
            if (open_track(root,candidate,file,true)) { resolved=(root/candidate).string(); break; }
        }
        if (!resolved.empty()) break;
    }
    if (resolved.empty())
        for (const auto &candidate : candidates) {
            if (open_track(p.root,candidate,file)) { resolved=(p.root/candidate).string(); break; }
        }
    if (resolved.empty()) {
        p.error = "track missing, invalid, or outside the music root"; return false;
    }
    if (p.stream && p.track == resolved) return true;
    Pcm next;
    if (!decode(file, next, p.error)) return false;
    if (!p.owns_sdl) {
        if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) return p.sdl_fail();
        p.owns_sdl = true;
    }
    auto *stream = SDL_OpenAudioDeviceStream(
        SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &next.format, &Impl::feed, &p);
    if (!stream) return p.sdl_fail();
    if (!SDL_SetAudioStreamGain(stream, p.volume)) {
        p.sdl_fail(); SDL_DestroyAudioStream(stream); return false;
    }
    // A new convenience stream starts paused. Destroy the old stream,
    // joining any pending callbacks, before replacing their shared state.
    if (p.stream) SDL_DestroyAudioStream(p.stream);
    p.pcm = std::move(next);
    p.stream = stream;
    p.cursor = p.submitted = 0;
    p.track = std::move(resolved);
    p.playing = p.flushed = p.failed = false;
    p.looping = p.loop_setting;
    return true;
}

bool MusicPlayer::Play() {
    auto &p = *impl_;
    p.error.clear();
    if (!p.stream) { p.error = "no track loaded"; return false; }
    {
        StreamLock lock(p.stream);
        if (!lock.locked) return p.sdl_fail();
        if (p.failed) { p.error = "SDL music stream rejected PCM"; return false; }
        const int queued = SDL_GetAudioStreamQueued(p.stream);
        if (queued < 0) return p.sdl_fail();
        if (p.flushed && queued == 0) {
            if (!SDL_ClearAudioStream(p.stream)) return p.sdl_fail();
            p.cursor = 0;
            p.flushed = false;
        }
        p.playing = true;
    }
    if (SDL_ResumeAudioStreamDevice(p.stream)) return true;
    const std::string error = SDL_GetError();
    StreamLock lock(p.stream);
    if (lock.locked) p.playing = false;
    p.error = error;
    return false;
}

bool MusicPlayer::Pause() {
    auto &p = *impl_;
    p.error.clear();
    if (!p.stream) return true;
    if (!SDL_PauseAudioStreamDevice(p.stream)) return p.sdl_fail();
    StreamLock lock(p.stream);
    if (!lock.locked) return p.sdl_fail();
    p.playing = false;
    return true;
}

bool MusicPlayer::Stop() {
    auto &p = *impl_;
    if (!Pause() || !p.stream) return !p.stream;
    StreamLock lock(p.stream);
    if (!lock.locked || !SDL_ClearAudioStream(p.stream)) return p.sdl_fail();
    p.cursor = 0;
    p.flushed = p.failed = false;
    return true;
}

bool MusicPlayer::SetLooping(bool enabled) {
    auto &p = *impl_;
    p.error.clear();
    if (p.stream) {
        StreamLock lock(p.stream);
        if (!lock.locked) return p.sdl_fail();
        if (enabled) p.flushed = false;
        p.looping = enabled;
    }
    p.loop_setting = enabled;
    return true;
}

bool MusicPlayer::SetVolume(float volume) {
    auto &p = *impl_;
    p.error.clear();
    if (!std::isfinite(volume)) { p.error = "invalid music volume"; return false; }
    const float clamped = std::clamp(volume, 0.0f, 1.0f);
    if (p.stream && !SDL_SetAudioStreamGain(p.stream, clamped)) return p.sdl_fail();
    p.volume = clamped;
    return true;
}

std::size_t MusicPlayer::SubmittedBytes() const {
    if (!impl_->stream) return 0;
    StreamLock lock(impl_->stream);
    return lock.locked ? impl_->submitted : 0;
}

bool MusicPlayer::Ready() const noexcept { return impl_->stream != nullptr; }
const std::string &MusicPlayer::LastError() const noexcept { return impl_->error; }
} // namespace swordfare::audio
