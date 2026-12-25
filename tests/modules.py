from pathlib import Path
import json
import os
import socket
import struct
import subprocess
import sys
import tempfile
import wave

compiler = Path(sys.argv[1]).resolve()
root = Path(__file__).resolve().parents[1]

def run(source, directory, env=None, check=False):
    script = directory / 'test.bgt'
    script.write_text(source, encoding='utf-8')
    process = subprocess.run([str(compiler), 'check' if check else 'run', str(script), '--timeout-ms', '5000'], cwd=directory, env=env, capture_output=True, timeout=15)
    return process

with tempfile.TemporaryDirectory(prefix='bgt-modules-') as home:
    directory = Path(home)
    with wave.open(str(directory / 'tone.wav'), 'wb') as audio:
        audio.setnchannels(1); audio.setsampwidth(2); audio.setframerate(22050)
        audio.writeframes(b'\0\0' * 2205)
    audio_source = '''void main() {
        sound sample; assert(sample.load("tone.wav")); assert(sample.active);
        assert(sample.channels == 1 && sample.sample_rate == 22050 && sample.bits == 16);
        assert(absolute(sample.length - 100) < 1);
        sample.pan = 30; sample.volume = -10; sample.pitch = 125;
        assert(sample.pan == 30 && sample.volume == -10 && sample.pitch == 125);
        assert(sample.play_looped()); wait(15); assert(sample.playing);
        assert(sample.pause()); assert(sample.paused); assert(!sample.playing);
        assert(sample.stop()); assert(sample.close()); assert(!sample.active);
    }'''
    env = dict(os.environ, BGT_AUDIO_TEST_MODE='1')
    result = run(audio_source, directory, env)
    assert result.returncode == 0, result.stderr.decode(errors='replace')
    print('audio decoder/playback state: passed (null backend)')
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as reservation:
        reservation.bind(('127.0.0.1', 0)); port = reservation.getsockname()[1]
    network_source = '''void main() {
        network server; network client;
        assert(server.setup_server(PORT, 2, 4)); assert(client.setup_client(2, 4));
        uint peer = client.connect("127.0.0.1", PORT); assert(peer != 0);
        bool connected = false, received = false, echoed = false;
        timer timeout;
        while(timeout.elapsed < 3000 && !echoed) {
            network_event@ incoming = server.request();
            if(incoming.type == EVENT_RECEIVE) {
                assert(incoming.message == "A\\x00B"); received = true;
                assert(server.send_reliable(incoming.peer_id, incoming.message, 1));
            }
            @incoming = client.request();
            if(incoming.type == EVENT_CONNECT) {
                connected = true; assert(client.send_reliable(peer, "A\\x00B", 1));
            }
            if(incoming.type == EVENT_RECEIVE) { assert(incoming.message == "A\\x00B"); echoed = true; }
            wait(1);
        }
        assert(connected && received && echoed);
        assert(client.connected_peers == 1 && server.connected_peers == 1);
        assert(client.get_peer_list().length() == 1);
        client.destroy(); server.destroy();
    }'''.replace('PORT', str(port))
    result = run(network_source, directory)
    assert result.returncode == 0, result.stderr.decode(errors='replace')
    print('ENet binary packet round trip: passed')
    result = run('''void main() {
        vector first(1, 2, 3); vector other(2, 3, 4); vector added = first + other;
        assert(added.x == 3 && added.y == 5 && added.z == 7);
        vector reversed = first.zyx; assert(reversed.x == 3 && reversed.z == 1);
        first *= 2; assert(first.z == 6);
        calendar day; assert(day.set(2024, 2, 28)); assert(day.leap_year);
        day.add_days(1); assert(day.month == 2 && day.day == 29);
        day.add_days(1); assert(day.month == 3 && day.day == 1);
    }''', directory)
    assert result.returncode == 0, result.stderr.decode(errors='replace')
    print('vectors/calendar: passed')
    audit = {}
    for include in sorted((root / 'original/bgt-1.3/app/include').glob('*.bgt')):
        result = run(f'#include "{include.name}"\nvoid main() {{}}', directory, check=True)
        audit[include.name] = {'compiles': result.returncode == 0, 'diagnostics': result.stderr.decode(errors='replace')}
        print(include.name, 'passed' if result.returncode == 0 else 'FAILED')
    (root / 'research/include-compatibility.json').write_text(json.dumps(audit, indent=2) + '\n', encoding='utf-8')
    assert all(item['compiles'] for item in audit.values()), json.dumps(audit, indent=2)
