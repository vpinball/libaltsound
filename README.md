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

With `use_loop_points = 1`, a sample that loops (`LOOP` 100 in the AltSound CSV format, the `MUSIC` type in G-Sound, the looping folders of the legacy format) and has loop points plays like the intro + loop music of the real sound board: the part before the loop once, then the loop again and again. A sample without loop points still loops as a whole file. Loop points are read from:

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
