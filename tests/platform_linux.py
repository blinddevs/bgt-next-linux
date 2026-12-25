"""Tests for the pieces of the Linux port that have no Windows equivalent:
input_box, speak_to_file and the joystick driver. None of them need a desktop:
input_box falls back to stdin, speak_to_file reports the missing synthesizer, and
the joystick reads a file of kernel js_event records."""
from pathlib import Path
import os
import struct
import subprocess
import sys
import tempfile

compiler = Path(sys.argv[1]).resolve()
tests = 0


def run(source, directory, env=None, stdin=subprocess.DEVNULL, data=None):
    script = directory / 'test.bgt'
    script.write_text(source, encoding='utf-8')
    environment = {k: v for k, v in os.environ.items() if k != 'DISPLAY'}
    environment.update(env or {})
    arguments = [str(compiler), 'run', str(script), '--timeout-ms', '5000']
    if data is not None:
        process = subprocess.run(arguments, cwd=directory, env=environment, input=data, capture_output=True,
                                 timeout=15)
    else:
        process = subprocess.run(arguments, cwd=directory, env=environment, stdin=stdin, capture_output=True,
                                 timeout=15)
    return process


with tempfile.TemporaryDirectory(prefix='bgt-platform-') as home:
    directory = Path(home)

    # input_box with an answer waiting on stdin: the text comes back.
    answer = run('''void main() {
        string name = input_box("Name", "What is your name?", "");
        assert(name == "Arvin");
        print("PASS");
    }
''', directory, data=b'Arvin\n')
    assert answer.returncode == 0, answer.stderr.decode(errors='replace')
    assert b'PASS' in answer.stdout
    tests += 1

    # input_box with no display and stdin on /dev/null reports an error instead of
    # blocking or crashing.
    blocked = run('''void main() {
        string name = input_box("Name", "What is your name?", "");
        assert(name == "");
        assert(get_last_error() == -1);
        print("PASS");
    }
''', directory)
    assert blocked.returncode == 0, blocked.stderr.decode(errors='replace')
    assert b'PASS' in blocked.stdout
    tests += 1

    # speak_to_file has no synthesizer to write with here, so it reports false and
    # leaves no file behind rather than failing the game.
    speech = run('''void main() {
        tts_voice voice;
        string path = "spoken.wav";
        bool wrote = voice.speak_to_file(path, "hello");
        if (wrote)
            assert(file_exists(path));
        else
            assert(!file_exists(path));
        print("PASS");
    }
''', directory)
    assert speech.returncode == 0, speech.stderr.decode(errors='replace')
    assert b'PASS' in speech.stdout
    assert not (directory / 'spoken.wav').exists()
    tests += 1

    # A file of js_event records stands in for a gamepad: one button pressed and
    # the first slider moved.
    device = directory / 'js0'
    events = b''
    for event_type, number, value in ((0x01, 0, 1), (0x02, 0, 16000), (0x02, 4, -8000)):
        events += struct.pack('<IhBB', 0, value, event_type, number)
    device.write_bytes(events)
    stick = run('''void main() {
        joystick joy;
        assert(joy.joysticks == 1);
        joy.preferred_joystick = 0;
        assert(joy.preferred_joystick == 0);
        assert(joy.connected && joy.active);
        assert(joy.name == "test joystick");
        assert(joy.sliders == 2);
        assert(joy.has_x);
        assert(joy.button_down(0));
        assert(joy.button_pressed(0));
        assert(!joy.button_pressed(0));
        assert(joy.v_x == 16000);
        assert(joy.v_slider_1 == -8000);
        print("PASS");
    }
''', directory, env={'BGT_JOYSTICK_TEST_FILE': str(device)})
    assert stick.returncode == 0, stick.stderr.decode(errors='replace')
    assert b'PASS' in stick.stdout
    tests += 1

print(f'{tests} platform cases passed')
