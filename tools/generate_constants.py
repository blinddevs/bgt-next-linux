from pathlib import Path
import re

root = Path(__file__).resolve().parents[1]
source = (root / 'original/bgt-1.3/help/appendix_a.htm').read_text()
names = list(dict.fromkeys(re.findall(r'KEY_[A-Z0-9_]+', source)))
result = []
for name in names:
    macro = 'DIK_' + name[4:]
    result.append(f'#ifdef {macro}\nBGT_KEY("{name}",{macro})\n#endif\n')
(root / 'src/keyboard_constants.inc').write_text(''.join(result), encoding='utf-8')
print(f'{len(names)} keyboard constant candidates')
