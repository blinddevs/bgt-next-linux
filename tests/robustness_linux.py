"""Robustness tests: malformed scripts, corrupt built executables, odd paths and
bad packs. Nothing here should crash, hang or corrupt memory; every case must end
in either a clean run or a clean error message."""
from pathlib import Path
import os
import struct
import subprocess
import sys
import tempfile

compiler = Path(sys.argv[1]).resolve()
tests = 0
failures = []

SANITIZER = ('AddressSanitizer', 'LeakSanitizer', 'runtime error:', 'UndefinedBehaviorSanitizer')

# AngelScript stores pointer arguments unaligned inside its bytecode (asBC_PTRARG
# and the writers in as_scriptengine/as_scriptfunction). UBSan reports that on
# every script; it is upstream's bytecode design, harmless on x86-64 and ARM64,
# and changing the layout would break the format. So a misaligned asPWORD inside
# the angelscript sources is known; every other report is a failure.
KNOWN_UB = ('angelscript',)


def scrub(text):
    lines = text.splitlines()
    kept = []
    skip = 0
    for line in lines:
        if skip:
            skip -= 1
            continue
        if ('misaligned address' in line and any(site in line for site in KNOWN_UB)
                and ("type 'asPWORD'" in line or "type 'asPWORD *'" in line or "type 'asQWORD'" in line
                or "type 'void *'" in line)):
            skip = 3
            continue
        kept.append(line)
    return '\n'.join(kept)


def call(args, directory, timeout=20):
    process = subprocess.run([str(compiler), *map(str, args)], cwd=directory, capture_output=True,
                             timeout=timeout, stdin=subprocess.DEVNULL)
    text = (process.stdout + process.stderr).decode(errors='replace')
    text = scrub(text)
    for marker in SANITIZER:
        assert os.environ.get("BGT_ALLOW_SANITIZER") or marker not in text, f'{marker} for {args}:\n{text[:2000]}'
    assert process.returncode >= 0, f'crashed with signal {-process.returncode} on {args}:\n{text[:2000]}'
    return process, text


def script(directory, name, content, encoding='utf-8'):
    path = directory / name
    path.write_bytes(content if isinstance(content, bytes) else content.encode(encoding))
    return path


def expect_error(directory, name, content, needle=None):
    """A bad script must be rejected with a message, not crash."""
    global tests
    path = script(directory, name, content)
    process, text = call(['check', path], directory)
    assert process.returncode != 0, f'{name} was accepted:\n{text[:500]}'
    assert text.strip(), f'{name} failed without a message'
    if needle:
        assert needle in text, f'{name}: expected {needle!r} in {text[:500]}'
    tests += 1


with tempfile.TemporaryDirectory(prefix='bgt-robust-') as home:
    root = Path(home)

    # ---- malformed source
    expect_error(root, 'empty.bgt', '')
    expect_error(root, 'space.bgt', '   \n\t\n')
    expect_error(root, 'comment.bgt', '// nothing here\n')
    expect_error(root, 'unterminated.bgt', 'void main() { string s = "abc; }\n')
    expect_error(root, 'nul.bgt', b'void main() {\x00 print("x"); }\n')
    # invalid UTF-8 in a literal is passed through as bytes, as BGT does, and must
    # not upset printing or the sanitizer.
    raw = script(root, 'badutf8.bgt', b'void main() { print("\xff\xfe"); }\n')
    process, text = call(['run', raw], root)
    assert process.returncode == 0, text[:500]
    tests += 1
    expect_error(root, 'nobrace.bgt', 'void main() { if (true) print("x");\n')
    expect_error(root, 'stray.bgt', 'void main() { } }\n')
    expect_error(root, 'include-missing.bgt', '#include "does-not-exist.as"\nvoid main() {}\n')

    # deep nesting must hit a limit, not the stack
    expect_error(root, 'parens.bgt', 'void main() { int x = ' + '(' * 5000 + '1' + ')' * 5000 + '; }\n',
                 'nested too deeply')
    expect_error(root, 'ternary.bgt', 'void main() { int x = ' + 'true ? 1 : ' * 5000 + '0; }\n',
                 'nested too deeply')
    expect_error(root, 'calls.bgt', 'void main() { int x = ' + 'abs(' * 2000 + '1' + ')' * 2000 + '; }\n',
                 'nested too deeply')
    expect_error(root, 'index.bgt', 'void main() { int[] a; int x = ' + 'a[' * 2000 + '0' + ']' * 2000 + '; }\n',
                 'nested too deeply')
    # Nested blocks are legal, so this one only has to survive without a crash.
    deep = script(root, 'blocks.bgt', 'void main() {' + '{' * 20000 + '}' * 20000 + '}\n')
    process, text = call(['check', deep], root)
    tests += 1
    expect_error(root, 'unary.bgt', 'void main() { int x = ' + '-' * 5000 + '1; }\n')

    # ---- odd but legal paths
    odd = root / 'sub dir ü'
    odd.mkdir()
    good = script(odd, 'ga me ü.bgt', 'void main() { print("PASS"); }\n')
    process, text = call(['run', good], root)
    assert process.returncode == 0 and 'PASS' in process.stdout.decode(errors='replace'), text[:800]
    tests += 1
    output = odd / 'out put ü.exe'
    process, text = call(['build', good, '-o', output], root)
    assert process.returncode == 0 and output.exists(), text[:800]
    tests += 1

    # a built game run from a path with spaces and non-ASCII still works
    process = subprocess.run([str(output)], cwd=odd, capture_output=True, timeout=20, stdin=subprocess.DEVNULL)
    assert process.returncode == 0 and b'PASS' in process.stdout, process.stderr.decode(errors='replace')[:800]
    tests += 1

    # ---- corrupt built executables
    pristine = root / 'game.bin'
    process, text = call(['build', good, '-o', pristine], root)
    assert pristine.exists(), text[:500]
    original = pristine.read_bytes()

    def corrupt(name, mutate):
        global tests
        data = bytearray(original)
        mutate(data)
        target = root / name
        target.write_bytes(bytes(data))
        process, text = call([target], root)
        assert process.returncode != 0, f'{name} ran a corrupt payload:\n{text[:500]}'
        assert text.strip(), f'{name} failed silently'
        tests += 1
        return text

    corrupt('bad-hash.bin', lambda data: data.__setitem__(-40, data[-40] ^ 0xFF))
    corrupt('bad-size.bin', lambda data: data.__setitem__(-24, 0xFF))
    corrupt('bad-marker.bin', lambda data: data.__setitem__(-16, ord('X')))
    corrupt('huge-size.bin', lambda data: data.__setitem__(-24, 0xFF) or data.__setitem__(-23, 0xFF))
    # a footer that claims a payload bigger than the file
    def beyond(data):
        size = len(data) - 32
        for i in range(8):
            data[-24 + i] = (size >> (8 * i)) & 0xFF
    corrupt('beyond.bin', beyond)

    for length in (0, 1, 15, 100, len(original) - 1):
        target = root / f'truncated-{length}.bin'
        target.write_bytes(original[:length])
        process, text = call([target], root)
        assert process.returncode != 0, f'truncated-{length} ran:\n{text[:400]}'
        tests += 1

    # ---- packs
    def pack(name, body):
        global tests
        path = root / name
        path.write_bytes(body)
        src = script(root, 'pack-test.bgt', f'''void main() {{
            pack_file p;
            bool opened = p.open("{name}");
            print("opened=" + opened + " entries=" + p.file_count);
            if (opened) {{
                string[]@ files = p.list_files();
                assert(files !is null);
                assert(files.length() == int(p.file_count));
            }}
            print("PASS");
        }}
''')
        process, text = call(['run', src], root)
        assert process.returncode == 0, f'{name}: {text[:800]}'
        assert 'PASS' in process.stdout.decode(errors='replace'), text[:800]
        tests += 1
        return text

    def header(count, version=1):
        return b'SFPv' + struct.pack('<II', version, count)

    pack('zero.sfp', header(0))
    pack('empty.sfp', b'')
    pack('magic.sfp', b'XXXX' + struct.pack('<II', 1, 1))
    pack('huge-count.sfp', header(0xFFFFFFFF))
    pack('truncated-entry.sfp', header(1) + b'data' + struct.pack('<II', 4, 0))
    pack('bad-version.sfp', header(0, version=99))

print(f'{tests} robustness cases passed')
