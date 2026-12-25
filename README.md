# bgt-next-linux

A Linux port of **bgt-next 0.1.0**, a from-scratch reconstruction of the Blastbay
Game Toolkit runtime and compiler.

The Blastbay Game Toolkit (BGT) is a Windows-only audio game engine: a C-like
scripting language plus a runtime of sound, input, speech, file and network
objects. bgt-next reimplements that language and runtime so existing BGT games
can be compiled again. This repository adds the Linux half: the Windows API
surface bgt-next relied on is implemented on POSIX, so the compiler and the games
it builds run natively on Linux, including on a machine with no display.

This is not Blastbay's BGT and is not affiliated with Blastbay. It is a port of a
third-party reconstruction of BGT's behaviour, built to be close enough that BGT
games compile and run unchanged.

## What works, and what is tested

Tested on x86-64 Linux (gcc 11, cmake 3.22, Python 3.10), in a release build and
under AddressSanitizer and UndefinedBehaviorSanitizer:

- `bgt-next check|run|build script.bgt`; `build` produces a standalone ELF game
  that runs without the compiler present.
- `tests/integration.py`: 13 end-to-end cases over the compiler and the games it
  generates (globals, strings, arrays, dictionaries, timers, files, forced keys,
  corrupt-output handling).
- `tests/modules.py`: all eight BGT include modules compile and pass their
  behaviour checks, plus sound loading, packs and audio.
- `tests/platform_linux.py`: `input_box`, `speak_to_file` and the joystick
  driver, on a machine with no desktop.
- `tests/robustness_linux.py`: 34 cases of malformed scripts, corrupt or
  truncated built games, bad packs and odd paths; every one ends in a clean error
  instead of a crash.
- Clipboard, HTTP (get/post/async), settings/registry, SHA/AES crypto, the
  `library` FFI bridge, sound packs and the built-in string/array/dictionary
  libraries all work.

## Unproven without a desktop

This port was developed on a headless machine: no display, no sound device, no
speech-dispatcher and no `/dev/input/js*`. The X11 keyboard and mouse layer, real
audio output, SSIP speech and a real gamepad are written and compile, but they
have only been exercised against stand-ins (forced key state, an in-process
clipboard, a file of kernel `js_event` records). They need one run on a desktop
before anyone calls them verified.

## Building

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
./build/bgt-next --version
./build/bgt-next run examples/hello.bgt
./build/bgt-next build examples/audio_game.bgt -o game
./game
```

Run the tests with the binary you just built:

```
python3 tests/integration.py build/bgt-next
python3 tests/modules.py     build/bgt-next
python3 tests/platform_linux.py build/bgt-next
python3 tests/robustness_linux.py build/bgt-next
```

The Windows build is unchanged: every Linux change is behind `_WIN32` guards or
lives in `src/posix/`. `PORTING-LINUX.md` records what was ported, what differs
and what is still open.

## Platforms and limits

- Linux, x86-64. The System V FFI bridge in `src/ffi_sysv.S` is x86-64 only.
- `input_box` uses a zenity dialog when a display is available (Orca reads it),
  otherwise a terminal prompt.
- `speak_to_file` writes a wave file through `espeak-ng` or `espeak`, because
  speech-dispatcher has no file output over SSIP.
- Speech through speech-dispatcher; `speak_wait` estimates the speaking time
  rather than waiting for the end event.
- Joystick sliders read kernel axes 4 and 5; velocity and force feedback report
  zero, as the shipped Windows build documents.
- The computer id is derived from the machine, so it is stable but different from
  the Windows value.

## The eight BGT include modules

`original/bgt-1.3/app/include/` holds the eight include modules shipped with
Blastbay Game Toolkit 1.3: `dynamic_menu`, `finance`, `form`, `logger`,
`number_speaker`, `sound_pool`, `sound_positioning` and `soundtrack`.

**Credit for those modules belongs to Blastbay (Philip Bennefall).** They are
included here because BGT is abandoned and no longer distributed by Blastbay, so
there is nowhere else to get them, and the modules are needed to build the games
that use them. They are not covered by this repository's MIT licence; they remain
Blastbay's work.

## Licence

The Linux port code is MIT licensed (see `LICENSE`). Bundled components keep
their own licences: AngelScript 2.39.0, miniaudio, ENet, the NVDA Controller
Client (LGPL 2.1, with its source archive under `licenses/`) and bgt-decomp-tools.
See `THIRD_PARTY.txt` and `licenses/`.

## Known gaps

Two AngelScript dialect differences that real BGT games can hit are still open: a
global variable that shares a name with a global function, and an `array.length`
property used next to `array.length()`. Both are compiler changes in the bundled
AngelScript and are tracked in `PORTING-LINUX.md`.
