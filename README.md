# libaltsound

A cross platform compilation of [altsound](https://github.com/vpinball/pinmame/tree/master/src/wpc/altsound) that is baked directly into [VPinMAME](https://github.com/vpinball/pinmame).

Suitable for use by third party applications that use [libpinmame](https://github.com/vpinball/pinmame/tree/master/src/libpinmame), such as [Visual Pinball Standalone](https://github.com/vpinball/vpinball/tree/standalone).

## Audio Engine

This library uses miniaudio for cross-platform audio processing. The library does not directly output audio to hardware. Instead, it provides mixed audio data through a callback function that you must implement. You are responsible for routing this audio data to your preferred audio output system.

## Usage:

### Basic Setup

```c++
#include "altsound.h"

// Audio callback function - you must implement this
void audio_callback(const float* samples, size_t frameCount, uint32_t sampleRate, uint32_t channels, void* userData)
{
}

void MyController::OnSoundCommand(int boardNo, int cmd)
{
    AltSoundProcessCommand(cmd, 0);
}

// Initialize logger
AltSoundSetLogger("/Users/jmillard/altsound", ALTSOUND_LOG_LEVEL_INFO, false);

// Initialize altsound with audio configuration
AltSoundInit("/Users/jmillard/.pinmame", "gnr_300", 44100, 2, 256);
AltSoundSetHardwareGen(ALTSOUND_HARDWARE_GEN_DEDMD32);

// Set up audio callback
AltSoundSetAudioCallback(audio_callback, nullptr);

// Process sound commands
AltSoundProcessCommand(cmd, 0);

// Pause/resume playback
AltSoundPause(true);
AltSoundPause(false);

// Cleanup
AltSoundShutdown();
```

### Mixing on the host's clock

By default AltSound mixes in real time on an audio thread of its own and hands each buffer to the callback.
A host with a game clock of its own (a game time that stops while the game is paused) can drive the mixing
instead: AltSound then has no thread, and mixes only as much as the host renders. What plays follows the
game's time, and stands still with it.

```c++
AltSoundSetHostRendering(true); // before AltSoundInit
AltSoundInit("/Users/jmillard/.pinmame", "gnr_300", 44100, 2, 256);
AltSoundSetAudioCallback(audio_callback, nullptr);

// Every frame: mix as many frames as the game time advanced. The callback gets them before
// AltSoundRender returns, on this thread. Times that belong to what plays (DUCK_HOLD) count
// the rendered time only
AltSoundRender(static_cast<size_t>((gameTime - lastGameTime) * 44100));
```

## altsound.csv

The classic AltSound format: one row per sound command after a header row, `#` starts a comment line.

```
ID,CHANNEL,DUCK,GAIN,LOOP,STOP,NAME,FNAME
0x0001,0,100,100,100,0,"main theme","music/main.ogg"
0x0042,-1,50,80,0,0,"callout","voice/jackpot.wav"
```

| column    | meaning |
|-----------|---------|
| `ID`      | sound command (hex). Several rows with the same ID: one of them is picked at random |
| `CHANNEL` | `0` music (one at a time, a new one replaces it), `1` jingle (one at a time), `-1` sound effect / voice (mix freely) |
| `DUCK`    | music volume in % while the sample plays (the lowest of all playing samples wins). A jingle with `DUCK` < 0 pauses the music until it ends |
| `GAIN`    | sample volume in % |
| `LOOP`    | `100` loops the sample until it is stopped |
| `STOP`    | `1` on a jingle: stops the music |
| `NAME`    | description |
| `FNAME`   | sample file, relative to the pack folder |

### Optional columns

Packs can add columns after `FNAME`. They are found by their header name (case does not matter, any
order), and an empty field means the default; an invalid value is logged and ignored. Older libaltsound versions read only the first eight
columns and ignore them.

| column       | default | meaning |
|--------------|---------|---------|
| `GROUP`      | none    | exclusive group (number > 0) of a `CHANNEL -1` sample: a new sample of the group stops the one of the group that plays, as a channel of a DCS sound board does |
| `STOPS`      | none    | streams stopped when the command arrives, before its own sample starts: `music`, `jingle`, `sfx` (all `CHANNEL -1` samples), `all`, or group numbers, separated by `\|` or blanks, e.g. `jingle\|2\|3` |
| `LOOP_START` | `0`  | with `LOOP = 100`: frame of the sample file where the repetition starts. What comes before (an intro) plays once |
| `LOOP_END`   | end of the file | with `LOOP = 100`: frame where playback jumps back to `LOOP_START` (exclusive) |
| `DUCKS`      | `music` | what the row's `DUCK` lowers while its sample plays: `music`, `jingle` or both (`music\|jingle`) |
| `DUCK_ATTACK`  | `0`   | ms to ramp down to the ducked volume when the sample starts |
| `DUCK_RELEASE` | `0`   | ms to ramp back when the sample ends or is stopped (or its `DUCK_HOLD` has passed) |
| `DUCK_HOLD`    | while it plays | ms after the start of the sample until its ducking ends, even if it still plays |

Loop points are frames of the file (at its own sample rate), so a recorded loop can be cut
sample-exact: e.g. music that plays an intro once and then repeats its body
(`LOOP_START` = length of the intro) needs no separate intro sample.

Each playing music / jingle stream is ducked to the lowest `DUCK` of the samples that duck it. When
that level goes down, it ramps over the `DUCK_ATTACK` of the sample that ducks it further; when it
goes back up, over the `DUCK_RELEASE` of the sample that ducked it before. `DUCK_ATTACK`,
`DUCK_HOLD` and `DUCK_RELEASE` give the duck-hold-fade envelope of DCS track programs, which lower
the music when an effect starts and fade it back after a fixed time, often before the effect ends. With the defaults the
ducking works as in the classic format: the music only, at once.

A row without a sample (`FNAME` empty or `-`) is a control row: it plays nothing and only stops what
`STOPS` (or `STOP = 1`) names, e.g. a command that ends all running sounds:

```
ID,CHANNEL,DUCK,GAIN,LOOP,STOP,NAME,FNAME,STOPS
0x03E7,-1,100,100,0,0,"stop all",-,all
```

Older libaltsound versions refuse a pack with an empty `FNAME`; with `-` they load it and the row just
plays nothing.

## Testing

`altsound_test <cmdlog.txt>` plays a recorded command log through a pack. `altsound_playback_test`
(also run by `ctest --test-dir build`) checks the playback rules automatically: it writes small packs
of constant-level samples to the temp folder, sends commands in real time and checks the mixed output.

## altsound.ini

Each pack has an `altsound.ini` next to its samples. libaltsound writes one with every option and its description if the pack has none, but an existing file is never rewritten, so a key added later is simply missing from older packs and takes its default value.

The `[system]` section:

| Key | Default | Meaning |
|---|---|---|
| `record_sound_cmds` | 0 | 1 writes every received sound command and its time to `cmdlog.txt` in the pack's folder |
| `new_sound_commands` | 0 | 1 for packs made from the real sound commands of the game, one byte each (PinMAME 3.7 and later, rom2altsound); 0 keeps the command stream older packs were made with |
| `rom_volume_ctrl` | 1 | 0 ignores the volume commands sent by the ROM |
| `cmd_skip_count` | 0 | number of commands to ignore at startup |
| `use_loop_points` | 0 | 1 plays a looping sample that has loop points from its start once, then repeats only the loop |

### Loop points

With `use_loop_points = 1`, a sample that loops (`LOOP` 100 in the AltSound CSV format, the `MUSIC` type in G-Sound, the looping folders of the legacy format) and has loop points plays like the intro + loop music of the real sound board: the part before the loop once, then the loop again and again. A sample without loop points still loops as a whole file. The `LOOP_START` / `LOOP_END` columns of an `altsound.csv` row win over the points stored in the file, and apply even with `use_loop_points = 0`. Otherwise loop points are read from:

- WAV: the first loop of the `smpl` chunk, a forward loop (start and end in frames);
- FLAC and Ogg Vorbis: the `LOOPSTART` and `LOOPLENGTH` tags (in frames), as used by many game music tools.

The loop joint is sample-exact: the file is decoded at its own rate and resampled afterwards, so a 44.1 kHz pack on a 48 kHz output does not click at each pass.

## Building:

#### Windows (x64)

```shell
cmake -G "Visual Studio 18 2026" -DPLATFORM=win -DARCH=x64 -B build
cmake --build build --config Release
```

#### Windows (x86)

```shell
cmake -G "Visual Studio 18 2026" -A Win32 -DPLATFORM=win -DARCH=x86 -B build
cmake --build build --config Release
```

#### Windows MinGW / MSYS2 UCRT64 (x64)

Requires MSYS2 with UCRT64 environment. Install dependencies:

```shell
pacman -S --noconfirm \
  mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-libwinpthread \
  mingw-w64-ucrt-x86_64-cmake
```

Build (entire build runs inside the MSYS2 UCRT64 shell):

```shell
MSYSTEM=UCRT64 /c/msys64/usr/bin/bash.exe -l -c "
  cd \"$(pwd)\" &&
  cmake -DCMAKE_BUILD_TYPE=Release -DPLATFORM=win-mingw -DARCH=x64 -B build &&
  cmake --build build -- -j\$(nproc)
"
```

#### Linux (x64)
```shell
cmake -DPLATFORM=linux -DARCH=x64 -DCMAKE_BUILD_TYPE=Release -B build
cmake --build build
```

#### Linux (aarch64)
```shell
cmake -DPLATFORM=linux -DARCH=aarch64 -DCMAKE_BUILD_TYPE=Release -B build
cmake --build build
```

#### MacOS (arm64)
```shell
cmake -DPLATFORM=macos -DARCH=arm64 -DCMAKE_BUILD_TYPE=Release -B build
cmake --build build
```

#### MacOS (x64)
```shell
cmake -DPLATFORM=macos -DARCH=x64 -DCMAKE_BUILD_TYPE=Release -B build
cmake --build build
```

#### iOS (arm64)
```shell
cmake -DPLATFORM=ios -DARCH=arm64 -DCMAKE_BUILD_TYPE=Release -B build
cmake --build build
```

#### iOS Simulator (arm64)
```shell
cmake -DPLATFORM=ios-simulator -DARCH=arm64 -DCMAKE_BUILD_TYPE=Release -B build
cmake --build build
```

#### tvOS (arm64)
```shell
cmake -DPLATFORM=tvos -DARCH=arm64 -DBUILD_SHARED=OFF -DCMAKE_BUILD_TYPE=Release -B build
cmake --build build
```

#### Android (arm64-v8a)
```shell
cmake -DPLATFORM=android -DARCH=arm64-v8a -DCMAKE_BUILD_TYPE=Release -B build
cmake --build build
```
