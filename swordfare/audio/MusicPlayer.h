#pragma once

#include <cstddef>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace swordfare::audio {

// Stock MusicPlayer's separate managed-audio path. All methods except the
// private SDL callback are called on the owning runner thread.
class MusicPlayer {
public:
    explicit MusicPlayer(std::filesystem::path music_root,
                         std::vector<std::filesystem::path> mod_music_roots = {});
    ~MusicPlayer();
    MusicPlayer(const MusicPlayer &) = delete;
    MusicPlayer &operator=(const MusicPlayer &) = delete;

    bool LoadFile(std::string_view path);
    bool Play();
    bool Pause();
    bool Stop();
    bool SetLooping(bool enabled);
    bool SetVolume(float volume);
    bool Ready() const noexcept;
    // Number of copied PCM bytes since the current track was loaded.
    std::size_t SubmittedBytes() const;
    const std::string &LastError() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace swordfare::audio
