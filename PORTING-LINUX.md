# Linux port of bgt-next 0.1.0, rebuilt 25 Dec 2026

The 17 Dec port patch was lost, so the port was rebuilt from PORTING.md and the
shipped binary (which is the oracle: same version string, same behaviour).

## Layout
- `src/posix/windows.h` and friends (`bcrypt.h`, `wincrypt.h`, `winhttp.h`,
  `intrin.h`, `shlobj.h`, `winioctl.h`, `dinput.h`): the Win32 subset the engine
  uses, declared once. On POSIX they sit first on the include path, so the engine
  files keep their `#include <windows.h>` lines.
- `src/posix/platform_posix.cpp`: text conversion, files, registry (a directory
  tree under $XDG_CONFIG_HOME/bgt-next/registry), processes, mutexes, memory,
  clipboard (a mutex-protected in-process buffer), base64.
- `src/posix/x11_posix.cpp`: window, message loop, keyboard and mouse through
  Xlib loaded with dlopen; keysym to DirectInput scancode table; headless when
  DISPLAY is unset.
- `src/posix/bcrypt_posix.cpp`: SHA-1/256/512 and AES-256 ECB/CBC, no padding.
- `src/posix/winhttp_posix.cpp`: HTTP/1.1 over sockets, TLS through libssl
  loaded with dlopen.
- `src/posix/speech_linux.cpp`: speech-dispatcher over SSIP.
- `src/posix/joystick_linux.cpp`: /dev/input/js*.
- `src/ffi_sysv.S` + `src/posix/ffi_posix.cpp`: System V call bridge for
  `library.call()`; the caller now passes a mask of which arguments are floating
  point (library.cpp change).
- Engine edits, each small: `audio.cpp` (narrow ma_* calls on POSIX), `utilities.cpp`
  (input_box has a POSIX version in the same file; everything else via the shim),
  `main.cpp` (POSIX main, UTF-8 paths, execute bit on built games), `library.cpp`
  (floating mask), `tests/integration.py` (chmod the corrupted copy).

## State, 25 Dec
- Builds clean with cmake 3.22.1, gcc 11.4, Python 3.10.
- `--version` prints "BGT Next 0.1.0 (source reconstruction, x64; AngelScript 2.39.0)".
- hello.bgt runs; `build` produces a working standalone ELF.
- tests/integration.py: 13 cases passed.
- tests/modules.py: all pass, including all eight include modules.
- The clipboard crash in the shipped binary (copy 3+ characters then read =
  SIGSEGV, read always empty) does not happen here: the repro scripts all exit 0
  and a copy is readable back.
- tests/platform_linux.py: 4 cases passed (input_box answer, input_box error path,
  speak_to_file, joystick over a file of js_event records).
- Not yet run: tests/advanced.py past its Windows FFI block, and the recovered-game
  corpus.

## Differences from the shipped binary to verify later
- speech: speak_wait blocks for an estimate of the speaking time rather than
  waiting for SSIP's end event.
- speech: speak_to_file writes through espeak-ng or espeak (-w), because
  speech-dispatcher has no file output over SSIP; with neither installed it
  reports false and the message says why.
- input_box: a GTK entry dialog through zenity when DISPLAY is set, so Orca reads
  it; without a display it prompts on the terminal, and with stdin on /dev/null it
  returns an error rather than blocking.
- joystick: axes/buttons from the kernel API; v_slider_1/2 read axes 4/5 and
  sliders reports 2 when they exist; velocity and force feedback report zero (as
  documented for the shipped build).
- computer id: built from the root filesystem geometry and machine-id, so it is
  stable but not equal to the Windows value (also true of the shipped build).

## Unproven without a desktop
This machine has no display, no sound device, no speech-dispatcher and no
/dev/input/js*. The X11 keyboard/mouse, audio output, SSIP speech and the real
gamepad path are written and compile, but they have only been exercised against
test stand-ins (forced keys, in-process clipboard, a file of js_event records).
They need one run on a desktop before anyone calls them verified.

## Bug hunt, 25-26 Dec
Found by a -Wall -Wextra build, an ASan+UBSan build and a robustness suite
(tests/robustness_linux.py, 34 cases).

Fixed:
- Crash: 5000 nested parentheses, 5000 chained ternaries and 20000 nested bare
  blocks each ran the recursive parser into a stack overflow (SIGSEGV). The
  parser now counts nesting in ParseExprTerm, ParseCondition and
  ParseStatementBlock and reports "Expression is nested too deeply" /
  "Statement block is nested too deeply" past 500.
- Wrong behaviour: a build whose -o path contained any non-ASCII character
  failed with "filesystem error: Cannot convert character sequence". The wide
  argv was turned into a std::filesystem::path directly, which converts through
  the global locale; it now goes through bgt::utf8 first. Same fix in
  library.load() for non-ASCII .so paths.
- UB: AngelScript memset a null AddressOf() when a function had no parameters
  (as_restore.cpp, SaveByteCode path); now guarded by the length.

Known and deliberately not changed: AngelScript stores pointer arguments
unaligned inside its bytecode (asBC_PTRARG and the writers in as_context,
as_restore, as_scriptengine, as_scriptfunction). UBSan reports misaligned
asPWORD/asQWORD/void* accesses on every script. That is upstream's bytecode
layout, harmless on x86-64 and ARM64, and changing it would break the format, so
the robustness suite allows exactly that pattern and fails on anything else.

Not available here: valgrind and LeakSanitizer (this libasan has no LSan), so
leaks are unverified; the sanitizer runs check memory errors and UB only.

## AngelScript compatibility patches (BGT dialects)
Measured with four small scripts; two are in, two are open.
- `int using = 1;` — fixed: "using" is no longer a keyword (as_tokendef.h, marked bgt-next).
- `string(3.5)` — fixed: string(double) and string(uint64) constructors registered in
  src/strings.cpp with placement-new and asCALL_CDECL_OBJLAST, the same shape
  scriptstdstring uses for its own constructors.
- `int round = 0;` next to `round()` — open: the builder rejects a global variable that
  shares a name with a global function (as_builder.cpp).
- `array.length` next to `array.length()` — open: AngelScript prefers the method, so a
  same-named property accessor is hidden (as_compiler.cpp).
Both open ones are compiler changes and want the corpus to prove them.
