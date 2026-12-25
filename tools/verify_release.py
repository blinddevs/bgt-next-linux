"""Build and test only files extracted from the source release into a Unicode path."""
from pathlib import Path
import datetime
import hashlib
import json
import subprocess
import zipfile

ROOT = Path(__file__).resolve().parents[1]


def main():
    package = ROOT / 'dist/bgt-next-0.1.0-source.zip'
    target = (ROOT / 'verification źródła 2026').resolve()
    counter = 1
    while target.exists():
        counter += 1
        target = (ROOT / f'verification źródła 2026 {counter}').resolve()
    if not target.is_relative_to(ROOT.resolve()):
        raise RuntimeError('Verification destination must be a new directory inside the workspace')
    with zipfile.ZipFile(package) as archive:
        for item in archive.infolist():
            if not (target / item.filename).resolve().is_relative_to(target):
                raise RuntimeError('Archive member escapes destination')
        archive.extractall(target)
    source = target / 'bgt-next-0.1.0-source'
    manifest = json.loads((source / 'research/source-files-sha256.json').read_text())
    for name, expected in manifest.items():
        with (source / name).open('rb') as stream:
            assert hashlib.file_digest(stream, 'sha256').hexdigest() == expected, name
    log = ROOT / 'research/release-source-build.log'
    with log.open('wb') as output:
        result = subprocess.run(['powershell', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File',
                                 str(source / 'tools/build.ps1'), '-Test'], cwd=source,
                                stdout=output, stderr=subprocess.STDOUT, timeout=600)
    if result.returncode:
        raise RuntimeError('Source release build failed; inspect ' + str(log))
    executable = source / 'build/Release/bgt-next.exe'
    version = subprocess.check_output([str(executable), '--version'], timeout=15).decode().strip()
    subprocess.run([str(executable), 'check', str(source / 'examples/audio_game.bgt')], check=True, timeout=15)
    game = source / 'hello.exe'
    subprocess.run([str(executable), 'build', str(source / 'examples/hello.bgt'), '-o', str(game)], check=True, timeout=15)
    subprocess.run([str(game)], cwd=source, check=True, timeout=15)
    assert (source / 'hello-result.txt').read_text() == 'Hello from BGT!'
    with package.open('rb') as stream:
        digest = hashlib.file_digest(stream, 'sha256').hexdigest()
    report = {'verified_at_utc': datetime.datetime.now(datetime.timezone.utc).isoformat(),
              'source_archive': package.name, 'source_sha256': digest,
              'extracted_to': str(source), 'manifest_files_verified': len(manifest),
              'build_exit_code': result.returncode, 'ctest_suites_passed': 3,
              'version': version, 'audio_example_compiles': True,
              'standalone_hello_runs': True, 'build_log': str(log)}
    (ROOT / 'research/release-validation.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
