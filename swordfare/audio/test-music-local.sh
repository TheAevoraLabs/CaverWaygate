#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")"
build=$(mktemp -d "${TMPDIR:-/tmp}/swordfare-music.XXXXXXXX")
trap 'rm -rf -- "$build"' EXIT
mkdir "$build/music"
ffmpeg -nostdin -v error -f lavfi -i 'sine=frequency=350:sample_rate=22050:duration=0.15' \
    -ac 1 -c:a libmp3lame "$build/music/music_1_hero2.mp3"
printf 'this is not an MP3' >"$build/music/broken.mp3"
cp "$build/music/music_1_hero2.mp3" "$build/blocked.mp3"
ln -s ../blocked.mp3 "$build/music/external.mp3"
mkdir "$build/override-first" "$build/override-second"
cp "$build/music/music_1_hero2.mp3" "$build/override-first/override_track"
cp "$build/music/broken.mp3" "$build/override-second/override_track.mp3"
for profile in debug release; do
    flags=(-O0 -g)
    if [[ "$profile" == release ]]; then flags=(-O2 -DNDEBUG); fi
    "${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror "${flags[@]}" \
        $(pkg-config --cflags sdl3 libmpg123) MusicPlayer.cpp music_smoke.cpp \
        $(pkg-config --libs sdl3 libmpg123) -o "$build/music-$profile"
    SDL_AUDIODRIVER=dummy "$build/music-$profile" "$build/music" 1-hero2 \
        "$build/override-first" "$build/override-second"
done
