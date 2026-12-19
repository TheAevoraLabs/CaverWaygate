#include "MusicPlayer.h"
#include <SDL3/SDL.h>
#include <cstdio>
#include <limits>

using swordfare::audio::MusicPlayer;

int main(int argc, char **argv) {
    if (argc != 3 && argc != 5) return 1;
    if (argc==5) {
        MusicPlayer winner(argv[1],{argv[3],argv[4]});
        if (!winner.LoadFile("override-track")) return 10;
        MusicPlayer reversed(argv[1],{argv[4],argv[3]});
        if (reversed.LoadFile("override-track")) return 11;
        if (!winner.LoadFile(argv[2])) return 12;
    }
    MusicPlayer music(argv[1]);
    if (!music.SetVolume(0.25f) || !music.SetLooping(true) ||
        music.SetVolume(std::numeric_limits<float>::quiet_NaN())) return 2;
    if (!music.LoadFile(argv[2])) {
        std::fprintf(stderr, "%s\n", music.LastError().c_str()); return 3;
    }
    if (!music.Ready() || music.SubmittedBytes() || music.LoadFile("../blocked.mp3") ||
        music.LoadFile("not-present.mp3") || music.LoadFile("external.mp3") ||
        music.LoadFile("broken.mp3") || !music.Ready()) return 4;
    if (!music.Play()) return 5;
    for (unsigned n = 0; n < 200 && music.SubmittedBytes() < 32768; ++n) SDL_Delay(10);
    if (music.SubmittedBytes() < 32768 || !music.Pause()) return 6;
    const auto paused = music.SubmittedBytes();
    SDL_Delay(70);
    if (music.SubmittedBytes() != paused || !music.LoadFile(argv[2]) ||
        music.SubmittedBytes() != paused) return 7;
    if (!music.SetLooping(false) || !music.SetVolume(0.75f) || !music.Stop() ||
        !music.Play()) return 8;
    for (unsigned n = 0; n < 100 && music.SubmittedBytes() == paused; ++n) SDL_Delay(10);
    if (music.SubmittedBytes() == paused || !music.Stop()) return 9;
    std::puts("Swordfare SDL music: real MP3 decode, PCM callback, pause/resume, gain, loop and path checks passed");
}
