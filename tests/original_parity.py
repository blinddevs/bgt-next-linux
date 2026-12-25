"""Compare observable results of owned fixtures on BGT 1.3 and the rebuilt host."""
from pathlib import Path
import dataclasses
import json
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools/bgt-decomp-tools/tools'))
import bgt_compile

# Keep the original compiler helper hidden; inspect its accessibility reports.
bgt_compile.DRIVER = bgt_compile.DRIVER.replace(
    '-WorkingDirectory $WorkDir -PassThru', '-WorkingDirectory $WorkDir -WindowStyle Hidden -PassThru')

SOURCE = r'''
int path_cost(int x, int y, int parent_x, int parent_y, string data) { return 0; }
void main() {
    string result = "";
    result += "left=" + string_left("abcdef", 3) + "\n";
    result += "mid0=" + string_mid("abcdef", 0, 3) + "\n";
    result += "mid1=" + string_mid("abcdef", 1, 3) + "\n";
    result += "right=" + string_right("abcdef", 2) + "\n";
    result += "contains=" + string_contains("abcdef", "cd", 0) + "\n";
    result += "replace=" + string_replace("aaaa", "aa", "b", true) + "\n";
    result += "empty_digits=" + string_is_digits("") + "\n";
    result += "digits=" + string_is_digits("123") + "\n";
    result += "hex=" + string_to_hex("ABC") + "\n";
    result += "number_hex=" + number_to_hex_string(255) + "\n";
    result += "trim=" + string_trim_left("abc", 1) + string_trim_right("def", 1) + "\n";
    result += "base64=" + string_base64_encode("ABC") + "\n";
    result += "round=" + round(12.3456, 2) + "\n";
    result += "constants=" + JAWS + "," + WINDOW_EYES + "," + SYSTEM_ACCESS + "," + NVDA + "," + BGT_REVISION + "\n";
    result += "fx=" + string_to_hex(add_fx("ABC", "test")) + "\n";
    result += "fx_inverse=" + delete_fx(add_fx("ABC", "test"), "test") + "\n";
    dictionary saved; saved.set("integer", int64(-42)); saved.set("real", 12.5); saved.set("text", "ABC"); saved.set("boolean", true);
    result += "serialized=" + string_to_hex(serialize(saved)) + "\n";
    result += "computer_id=" + generate_computer_id("BgtNextParity", true) + "\n";
    calendar date; date.set(2024, 2, 28, 0, 0, 0); date.add_days(1);
    result += "calendar=" + date.year + "," + date.month + "," + date.day + "\n";
    pathfinder finder; finder.create_map(4, 4); finder.set_callback_function(path_cost);
    vector[]@ route = finder.find(0, 0, 2, 0, "");
    result += "route="; for(uint i=0;i<route.length();i++) result += route[i].x + "," + route[i].y + ";"; result += "\n";
    result += "encryption=" + string_to_hex(string_encrypt("ABC", "test")) + "\n";
    result += "decrypt=" + string_decrypt(string_encrypt("ABC", "test"), "test") + "\n";
    result += "compression=" + string_to_hex(string_compress("ABC")) + "\n";
    result += "decompress=" + string_decompress(string_compress("aaaaabbbbbccccc")) + "\n";
    result += "sha256=" + string_hash("ABC", 1, false) + "\n";
    result += "url=" + url_encode("a b+c/d?") + "\n";
    tone_synth tone; tone.freq_ms("440", 100);
    result += "tone_position=" + tone.position_ms + "\n";
    result += "tone_length=" + tone.length_ms + "\n";
    string indexed = "abc"; indexed[1] = "XY"; result += "index=" + indexed + "\n";
    result += "abs=" + absolute(-4) + "\n";
    int[] a = {3, 1, 2}; a.sort_ascending(); result += "array=" + a[0] + a[1] + a[2] + "\n";
    file output; output.open("parity.txt", "wb"); output.write(result); output.close();
    string exchange; for(uint i=0;i<1000;i++) exchange += "ABCD";
    output.open("plain.bin", "wb"); output.write(exchange); output.close();
    file_encrypt("plain.bin", "encrypted.bin", "test");
    output.open("compressed.bin", "wb"); output.write(string_compress(exchange)); output.close();
    pack_file assets; assets.create("assets.dat"); assets.add_file("plain.bin", "data"); assets.close();
    if(file_exists("exchange-encrypted.bin")) {
        bool ok=file_decrypt("exchange-encrypted.bin", "decoded.bin", "test");
        output.open("decoded.bin", "rb"); ok=ok && output.read()==exchange; output.close();
        output.open("exchange-compressed.bin", "rb"); string compressed=output.read(); output.close();
        ok=ok && string_decompress(compressed)==exchange;
        ok=ok && assets.open("exchange-assets.dat") && assets.file_exists("data");
        file@ stored=assets.get_file("data"); ok=ok && stored.read()==exchange; assets.close();
        output.open("interop.txt", "wb"); output.write(ok?"pass":"fail"); output.close();
    }
}
'''

def main():
    results = {}
    with tempfile.TemporaryDirectory(prefix='bgt-parity-') as temporary:
        home = Path(temporary)
        for name in ['modern', 'original']:
            directory = home / name
            directory.mkdir()
            if name == 'original':
                for item in ['encrypted.bin', 'compressed.bin', 'assets.dat']:
                    shutil.copyfile(home / 'modern' / item, directory / ('exchange-' + item))
            script = directory / 'probe.bgt'
            script.write_text(SOURCE, encoding='utf-8')
            if name == 'original':
                report = bgt_compile.check(str(script), compiler=str(ROOT / 'original/bgt-1.3/app/bgt.exe'), timeout=15, workdir=str(directory))
                results['original_execution'] = dataclasses.asdict(report)
                if not (directory / 'parity.txt').exists():
                    raise RuntimeError(json.dumps(results, indent=2))
            else:
                run = subprocess.run([str(ROOT / 'build/Release/bgt-next.exe'), 'run', str(script)], cwd=directory, capture_output=True, timeout=15)
                if run.returncode:
                    raise RuntimeError(run.stderr.decode(errors='replace'))
            results[name] = (directory / 'parity.txt').read_text(encoding='utf-8')
        results['modern_files_read_by_original'] = (home / 'original/interop.txt').read_text() == 'pass'
        results['encrypted_file_bytes_match'] = (home / 'original/encrypted.bin').read_bytes() == (home / 'modern/encrypted.bin').read_bytes()
        results['pack_file_bytes_match'] = (home / 'original/assets.dat').read_bytes() == (home / 'modern/assets.dat').read_bytes()
        def canonical(text):
            lines = []
            for line in text.splitlines():
                if line.startswith('serialized='):
                    fields = bytes.fromhex(line.split('=', 1)[1]).split(b'\0')
                    assert fields[-1] == b'' and len(fields) % 2 == 1
                    records = sorted(fields[index:index+2] for index in range(0, len(fields)-1, 2))
                    line = 'serialized=' + repr(records)
                lines.append(line)
            return lines
        results['comparison_note'] = 'Dictionary serialization record order is unspecified and depends on the C++ hash table; key/type/value records are compared exactly after ordering.'
        results['matches'] = (canonical(results['original']) == canonical(results['modern'])
                              and results['modern_files_read_by_original']
                              and results['encrypted_file_bytes_match'] and results['pack_file_bytes_match'])
    (ROOT / 'research/runtime-parity.json').write_text(json.dumps(results, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(results, indent=2))
    return 0 if results['matches'] else 1

if __name__ == '__main__':
    sys.exit(main())
