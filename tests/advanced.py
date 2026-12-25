from pathlib import Path
import http.server
import json
import os
import subprocess
import sys
import tempfile
import threading
import wave
import winreg

ROOT = Path(__file__).resolve().parents[1]
compiler = Path(sys.argv[1]).resolve()

class Server(http.server.BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass
    def do_GET(self):
        content = b'A\0B'
        self.send_response(200); self.send_header('Content-Length', str(len(content))); self.end_headers(); self.wfile.write(content)
    def do_POST(self):
        content = self.rfile.read(int(self.headers['Content-Length']))
        self.send_response(200); self.send_header('Content-Length', str(len(content))); self.end_headers(); self.wfile.write(content)

server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Server)
threading.Thread(target=server.serve_forever, daemon=True).start()
product = 'Fixture' + str(os.getpid())
try:
    with tempfile.TemporaryDirectory(prefix='bgt-advanced-') as home:
        folder = Path(home)
        source = r'''
int risk(int x, int y, int px, int py, string data) { return x == 1 && y == 1 ? 10 : 0; }
void main() {
    string plain = "A\x00B";
    string encrypted = string_encrypt(plain, "test");
    assert(string_decrypt(encrypted, "test") == plain);
    assert(string_decrypt(encrypted, "wrong") == "");
    assert(delete_fx(add_fx(plain, "test"), "test") == plain);
    assert(string_decompress(string_compress(plain)) == plain);
    string repetitive; for(uint i=0;i<1000;i++) repetitive += "ABCD"; string packed = string_compress(repetitive); assert(packed.length() < 50); assert(string_decompress(packed) == repetitive);
    assert(string_hash("ABC", 1, false) == "B5D4045C3F466FA91FE2CC6ABE79232A1A57CDF104F7A26E716E0A1E2789DF78");
    file f; f.open("plain.bin", "wb"); f.write(plain); f.close();
    assert(file_encrypt("plain.bin", "encrypted.bin", "key"));
    assert(file_decrypt("encrypted.bin", "decoded.bin", "key"));
    assert(f.open("decoded.bin", "rb")); assert(f.read() == plain); f.close();
    pack_file pack; assert(pack.create("pack.dat")); assert(pack.add_file("plain.bin", "inside")); assert(pack.close());
    assert(pack.open("pack.dat")); assert(pack.file_count == 1 && pack.file_exists("inside"));
    file@ inner = pack.get_file("inside"); assert(inner.active && inner.read() == plain); inner.close(); pack.close();
    dictionary dict; dict.set("integer", int64(-42)); dict.set("real", 12.5); dict.set("text", plain); dict.set("boolean", true);
    string serialized = serialize(dict); assert(serialized != ""); dictionary@ restored = deserialize(serialized);
    int64 number; double real; string text; bool boolean;
    assert(restored.get("integer", number) && number == -42); assert(restored.get("real", real) && real == 12.5);
    assert(restored.get("text", text) && text == plain); assert(restored.get("boolean", boolean) && boolean);
    combination combos; assert(combos.generate_unique_combinations(4, 2)); int[] combo; int count = 0;
    while(combos.next(combo)) { assert(combo.length() == 2 && combo[0] < combo[1]); count++; } assert(count == 6);
    assert(combos.generate_all_combinations(3, 2)); count = 0; while(combos.next(combo)) count++; assert(count == 9);
    pathfinder path; assert(path.create_map(4, 4)); assert(path.set_callback_function(risk));
    vector[]@ route = path.find(0, 0, 3, 3, ""); assert(route.length() > 0);
    assert(route[0].x + route[0].y == 1 && route[route.length()-1].x == 3);
    for(uint i=0;i<route.length();i++) assert(!(route[i].x == 1 && route[i].y == 1));
    settings preferences; assert(preferences.setup("BgtNextTests", "PRODUCT", false));
    assert(preferences.write_number("number", 12.5)); assert(preferences.read_number("number") == 12.5);
    assert(preferences.write_string("binary", plain)); assert(preferences.read_string("binary") == plain);
    preferences.remove_value("number"); preferences.remove_value("binary"); assert(preferences.valid); assert(preferences.remove_product()); assert(!preferences.valid);
    string url = "http://127.0.0.1:PORT/";
    assert(url_get(url) == plain); assert(url_post(url, "request=data") == "request=data");
    http request; string downloaded = request.get(url); while(request.progress) { downloaded += request.request(); wait(1); }
    assert(downloaded == plain && request.return_code == "200");
    tone_synth tone; tone.waveform_type = 3; assert(tone.note_ms("A4", 100)); assert(tone.position_ms == 0);
    assert(absolute(tone.length_ms - 100) < 1); assert(tone.write_wave_file("tone.wav"));
    sound@ audio = tone.write_wave_sound(); assert(audio !is null && audio.active); assert(audio.channels == 2);
    assert(audio.play_wait()); audio.close();
    library system; assert(system.load("kernel32.dll")); dictionary@ native = system.call("uint GetCurrentProcessId()");
    int64 process; assert(native.get("0", process) && process > 0);
    string computer; computer.resize(500);
    @native = system.call("int GetComputerNameA(char*, int*)", computer, 500);
    int64 success; assert(native.get("0", success) && success != 0);
    assert(native.get("1", computer) && computer.length() == 500 && computer[0] != "\x00");
    @native = system.call("int CompareStringOrdinal(wchar_t*, int, wchar_t*, int, int)", "abc", 3, "abc", 3, 0);
    assert(native.get("0", success) && success == 2); system.unload();
    assert(system.load("ucrtbase.dll")); @native = system.call("double cos(double)", 0.0);
    double cosine; assert(native.get("0", cosine) && cosine == 1); system.unload();
    assert(start_profiling()); for(int i=0;i<100;i++) number += i; assert(stop_profiling()); assert(generate_profile("profile.txt"));
    tts_voice voice; if(voice.active) { assert(voice.speak_to_file("speech.wav", "This is a BGT test.")); }
}
'''.replace('PORT', str(server.server_port)).replace('PRODUCT', product)
        script = folder / 'test.bgt'
        script.write_text(source, encoding='utf-8')
        result = subprocess.run([str(compiler), 'run', str(script), '--timeout-ms', '10000'], cwd=folder,
                                env=dict(os.environ, BGT_AUDIO_TEST_MODE='1'), capture_output=True, timeout=30)
        assert result.returncode == 0, result.stderr.decode(errors='replace')
        with wave.open(str(folder / 'tone.wav'), 'rb') as audio:
            assert audio.getnchannels() == 2 and audio.getframerate() == 44100 and audio.getnframes() == 4410
            assert any(audio.readframes(audio.getnframes()))
        assert (folder / 'profile.txt').stat().st_size > 100
        print('Crypto, packs, serialization, combinations, A*, settings, HTTP, tone synthesis, native FFI and profiling passed')
finally:
    server.shutdown(); server.server_close()
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, r'Software\Games\BgtNextTests', 0, winreg.KEY_WRITE | winreg.KEY_WOW64_32KEY) as parent:
            winreg.DeleteKey(parent, product)
        try:
            winreg.DeleteKey(winreg.HKEY_CURRENT_USER, r'Software\Games\BgtNextTests')
        except OSError:
            pass
    except OSError:
        pass
