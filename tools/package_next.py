"""Package the buildable source tree and a Windows distribution, without analysis tools."""
from pathlib import Path
import hashlib
import json
import shutil
import zipfile

ROOT = Path(__file__).resolve().parents[1]
DIST = ROOT / 'dist'
VERSION = '0.1.0'


def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def add_tree(files, folder):
    for path in (ROOT / folder).rglob('*'):
        if path.is_file() and '.git' not in path.parts and '__pycache__' not in path.parts:
            files.add(path.relative_to(ROOT).as_posix())


def archive(output, prefix, entries):
    with zipfile.ZipFile(output, 'w', compression=zipfile.ZIP_DEFLATED, compresslevel=6) as package:
        for name, path in sorted(entries.items()):
            info = zipfile.ZipInfo(prefix + '/' + name, date_time=(2026, 11, 12, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o100644 << 16
            with path.open('rb') as source, package.open(info, 'w') as target:
                shutil.copyfileobj(source, target)
    with zipfile.ZipFile(output) as package:
        bad = package.testzip()
        if bad:
            raise RuntimeError('Corrupt packaged member: ' + bad)
    return {'name': output.name, 'bytes': output.stat().st_size, 'sha256': digest(output),
            'files': len(entries)}


def main():
    DIST.mkdir(exist_ok=True)
    licenses = ROOT / 'licenses'
    licenses.mkdir(exist_ok=True)
    for source, name in [
        ('upstream/enet/LICENSE', 'ENet.txt'),
        ('upstream/miniaudio/LICENSE', 'miniaudio.txt'),
        ('research/bgt-decomp-tools-LICENSE.txt', 'bgt-decomp-tools.txt'),
        ('upstream/nvda-controller-2025.3/license.txt', 'NVDA-Controller.txt'),
        ('upstream/nvda-controller-2025.3/readme.md', 'NVDA-Controller-usage.txt'),
    ]:
        shutil.copyfile(ROOT / source, licenses / name)
    nvda_source = ROOT / 'upstream/nvda-2025.3-source.zip'
    if nvda_source.is_file():
        shutil.copyfile(nvda_source, licenses / 'nvda-2025.3-source.zip')
    elif not (licenses / 'nvda-2025.3-source.zip').is_file():
        raise FileNotFoundError('Corresponding NVDA controller source archive is required')
    header = (ROOT / 'upstream/angelscript-2.39.0/sdk/angelscript/include/angelscript.h').read_text()
    (licenses / 'AngelScript.txt').write_text(header.split('*/', 1)[0].removeprefix('/*') + '\n', encoding='utf-8')
    binary = DIST / f'bgt-next-{VERSION}-windows-x64'
    binary.mkdir(exist_ok=True)
    for name in ['bgt-next.exe', 'nvdaControllerClient64.dll']:
        shutil.copyfile(ROOT / 'build/Release' / name, binary / name)
    for name in ['URUCHOMIENIE.txt', 'LICENSE.txt', 'LICENCJA_BGT.htm', 'THIRD_PARTY.txt']:
        shutil.copyfile(ROOT / name, binary / name)
    shutil.copytree(ROOT / 'build/Release/include', binary / 'include', dirs_exist_ok=True)
    shutil.copytree(ROOT / 'examples', binary / 'examples', dirs_exist_ok=True)
    shutil.copytree(licenses, binary / 'licenses', dirs_exist_ok=True)
    source_files = {'CMakeLists.txt', '.clang-format', '.gitignore', 'URUCHOMIENIE.txt',
                    'LICENSE.txt', 'LICENCJA_BGT.htm', 'THIRD_PARTY.txt',
                    'tools/build.ps1', 'tools/package_next.py', 'tools/verify_release.py',
                    'tools/api_coverage.py', 'tools/generate_constants.py',
                    'research/api-coverage.json', 'research/runtime-parity.json',
                    'research/compiler-api-bindings.json', 'research/bgt-decomp-tools-LICENSE.txt'}
    for folder in ['src', 'tests', 'examples', 'licenses', 'original/bgt-1.3/app/include',
                   'upstream/angelscript-2.39.0/sdk/angelscript/include',
                   'upstream/angelscript-2.39.0/sdk/angelscript/source',
                   'upstream/angelscript-2.39.0/sdk/angelscript/projects/cmake']:
        add_tree(source_files, folder)
    for addon in ['scriptstdstring', 'scriptarray', 'scriptbuilder', 'scriptdictionary', 'scriptmath']:
        add_tree(source_files, 'upstream/angelscript-2.39.0/sdk/add_on/' + addon)
    for path in (ROOT / 'upstream/enet').glob('*'):
        if path.is_file() and (path.suffix == '.c' or path.name in ['CMakeLists.txt', 'LICENSE']):
            source_files.add(path.relative_to(ROOT).as_posix())
    add_tree(source_files, 'upstream/enet/include')
    source_files.update(['upstream/miniaudio/miniaudio.h', 'upstream/miniaudio/extras/stb_vorbis.c',
                         'upstream/miniaudio/LICENSE', 'upstream/nvda-controller-2025.3/x64/nvdaControllerClient.dll',
                         'upstream/nvda-controller-2025.3/license.txt', 'upstream/nvda-controller-2025.3/readme.md'])
    # The corresponding NVDA source is stored once in licenses/; not linked into BGT Next.
    source_manifest = {name: digest(ROOT / name) for name in sorted(source_files)}
    (ROOT / 'research/source-files-sha256.json').write_text(json.dumps(source_manifest, indent=2) + '\n', encoding='utf-8')
    source_files.add('research/source-files-sha256.json')
    report = []
    report.append(archive(DIST / f'bgt-next-{VERSION}-source.zip', f'bgt-next-{VERSION}-source',
                          {name: ROOT / name for name in source_files}))
    report.append(archive(DIST / f'bgt-next-{VERSION}-windows-x64.zip', binary.name,
                          {p.relative_to(binary).as_posix(): p for p in binary.rglob('*') if p.is_file()}))
    (DIST / 'SHA256SUMS.txt').write_text(''.join(item['sha256'] + '  ' + item['name'] + '\n' for item in report), encoding='ascii')
    (ROOT / 'research/release-artifacts.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
