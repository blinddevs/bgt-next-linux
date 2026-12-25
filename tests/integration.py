"""End-to-end tests against the actual x64 compiler and generated executables."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import struct

compiler = Path(sys.argv[1]).resolve()
tests = 0

def run(args, cwd, expected=0):
    global tests
    result = subprocess.run([str(compiler), *map(str, args)], cwd=cwd, capture_output=True, timeout=20)
    assert result.returncode == expected, (args, result.returncode, result.stdout.decode(errors='replace'), result.stderr.decode(errors='replace'))
    tests += 1
    return result

with tempfile.TemporaryDirectory(prefix='bgt-next-') as temporary:
    root = Path(temporary)
    source = root / 'main.bgt'
    source.write_text('''
int initialized = 0;
int side_effect() { file f; f.open("global.txt", "ab"); f.write("G"); f.close(); return 42; }
int answer = side_effect();
void main() {
    assert(answer == 42);
    assert(string_left("abcdef", 3) == "abc");
    assert(string_right("abcdef", 2) == "ef");
    assert(string_mid("abcdef", 3, 3) == "cde");
    assert(string_replace("aaaa", "aa", "b", true) == "bb");
    assert(string_base64_decode(string_base64_encode("A\\x00B")) == "A\\x00B");
    assert(crc32("123456789") == 0xcbf43926);
    int[] numbers = {3, 1, 2}; numbers.sort_ascending();
    numbers.insert_last(4); assert(numbers[0] == 1 && numbers.length() == 4);
    dictionary state; state.set("answer", int64(42)); int64 number; assert(state.get("answer", number) && number == 42);
    timer elapsed; elapsed.force(100); elapsed.pause(); double before = elapsed.elapsed;
    wait(10); assert(elapsed.elapsed == before); elapsed.resume(); wait(5); assert(elapsed.elapsed >= before);
    assert(force_key_down(KEY_A)); assert(key_down(KEY_A)); assert(key_pressed(KEY_A)); assert(!key_pressed(KEY_A));
    force_key_up(KEY_A); assert(key_up(KEY_A)); reset_forced_key(KEY_A);
    file output; assert(output.open("result.bin", "wb")); assert(output.write("A\\x00B") == 3); output.close();
    assert(output.open("result.bin", "rb")); assert(output.size == 3); assert(output.read() == "A\\x00B"); output.close();
    print("PASS");
}
''', encoding='utf-8')
    run(['check', source], root)
    assert not (root / 'global.txt').exists(), 'check executed global initializers'
    result = run(['run', source], root)
    assert b'PASS' in result.stdout
    assert (root / 'result.bin').read_bytes() == b'A\0B'
    assert (root / 'global.txt').read_bytes() == b'G'
    executable = root / 'game.exe'
    run(['build', source, '-o', executable], root)
    assert (root / 'global.txt').read_bytes() == b'G', 'build executed globals'
    source.unlink()
    standalone = subprocess.run([str(executable)], cwd=root, capture_output=True, timeout=20)
    assert standalone.returncode == 0, standalone.stderr.decode(errors='replace')
    assert b'PASS' in standalone.stdout and (root / 'global.txt').read_bytes() == b'GG'
    tests += 1
    broken = root / 'broken.exe'
    payload = bytearray(executable.read_bytes()); payload[-57] ^= 1; broken.write_bytes(payload)
    broken.chmod(0o755)  # POSIX decides executability by mode, not extension
    corrupt = subprocess.run([str(broken)], cwd=root, capture_output=True, timeout=20)
    assert corrupt.returncode != 0 and b'checksum' in corrupt.stderr
    tests += 1
    source.write_text('void main() { while(true) {} }', encoding='utf-8')
    result = run(['run', source, '--timeout-ms', '100'], root, 1)
    assert b'timed out' in result.stderr
    source.write_text('void main() { assert(false); }', encoding='utf-8')
    assert b'Assertion failed' in run(['run', source], root, 1).stderr
    source.write_text('void main() { missing_function(); }', encoding='utf-8')
    run(['check', source], root, 1)
    unicode = root / 'zażółć'; unicode.mkdir()
    (unicode / 'część.bgt').write_text('int supplied() { return 7; }', encoding='utf-8')
    source = unicode / 'główna.bgt'
    source.write_text('#include "część.bgt"\nvoid main() { assert(supplied() == 7); }', encoding='utf-8')
    run(['run', source], root)
    packed = root / 'assets.dat'
    internal = b'hello'
    content = b'A\0B'
    packed.write_bytes(b'SFPv' + struct.pack('<III', 1, 1, 0) + b'SFPv' + struct.pack('<III', len(internal), 0, len(content)) + internal + content)
    source = root / 'embedded.bgt'
    source.write_text('#include "assets.dat"\nvoid main() { pack_file p; assert(p.open("*")); file@ f = p.get_file("hello"); assert(f.active && f.read() == "A\\x00B"); }', encoding='utf-8')
    embedded = root / 'embedded.exe'
    run(['build', source, '-o', embedded], root)
    source.unlink(); packed.unlink()
    standalone = subprocess.run([str(embedded)], cwd=root, capture_output=True, timeout=20)
    assert standalone.returncode == 0, standalone.stderr.decode(errors='replace')
    tests += 1
    source = root / 'main.bgt'
    source.write_text('void main() { exit(); assert(false); }', encoding='utf-8')
    run(['run', source], root)
    source.write_text('#include "finance.bgt"\nvoid main() { assert(convert_to_currency(1234, "$ ") == "$ 12.34"); }', encoding='utf-8')
    run(['run', source], root)
print(f'{tests} integration cases passed')
