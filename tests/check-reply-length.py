from pathlib import Path
import re
root = Path(__file__).resolve().parents[1]
def arrays(path):
    text = path.read_text()
    return {name: [x.strip() for x in body.split(',')] for name, body in re.findall(r'static (?:const )?uint8_t (\w+)\[\] = \{([^}]+)\}', text) if name.endswith('_template')}
old = arrays(root / 'reference/SwitchWaker.ino.txt')
new = arrays(root / 'SwitchWaker.ino')
assert old.keys() == new.keys()
assert len(old['reply3333_template']) == 49
assert old['reply3333_template'][-2:] == ['0x7B', '0x00']
assert new['reply3333_template'] == old['reply3333_template'][:-1]
assert len(new['reply3333_template']) == 48
for name in new:
    assert len(new[name]) <= 48, name
    if name != 'reply3333_template':
        assert new[name] == old[name], name
print(f'PASS: {len(new)} subcommand templates fit the HID payload; only the trailing MCU padding byte changed')
