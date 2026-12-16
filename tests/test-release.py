#!/usr/bin/env python3
"""Exercise the actual release packager with synthetic ESP-IDF flash files."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    build = root / 'build'
    build.mkdir()
    (build / 'bootloader').mkdir()
    (build / 'partition_table').mkdir()
    boot = b'\xe9' + b'B' * 4095
    partitions = b'\xaa\x50' + b'P' * 3070
    app = b'\xe9' + b'A' * 8191
    flash = {0x1000: ('bootloader/bootloader.bin', boot),
             0x8000: ('partition_table/partition-table.bin', partitions),
             0x10000: ('SwitchWaker.bin', app)}
    image = bytearray(b'\xff' * (0x10000 + len(app)))
    for offset, (name, data) in flash.items():
        (build / name).write_bytes(data)
        image[offset:offset + len(data)] = data
    args_file = build / 'flasher_args.json'
    config = {'extra_esptool_args': {'chip': 'esp32'}, 'flash_files': {hex(offset): name for offset, (name, _) in flash.items()}}
    args_file.write_text(json.dumps(config))
    merged = build / 'SwitchWaker-full.bin'
    merged.write_bytes(image)
    def run(version, suffix='', success=True):
        dist, site = root / ('dist' + suffix), root / ('site' + suffix)
        result = subprocess.run([sys.executable, str(ROOT / 'scripts/package-release.py'), '--build', str(build), '--merged', str(merged), '--dist', str(dist), '--site', str(site), '--version', version, '--repository', 'BRUNOsys-UG/SwitchWaker', '--commit', 'a' * 40], capture_output=True, text=True)
        assert (result.returncode == 0) == success, result.stdout + result.stderr
        return dist, site
    for version, label, suffix in [('1.2.3', 'v1.2.3', 'stable'), ('dev-aaaaaaaaaaaa', 'dev-aaaaaaaaaaaa', 'dev')]:
        dist, site = run(version, suffix)
        target = site / 'firmware' / label
        assert (target / 'SwitchWaker-app.bin').read_bytes() == app
        assert (target / 'SwitchWaker-full.bin').read_bytes() == image
        assert json.loads((target / 'manifest.json').read_text())['builds'] == [{'chipFamily': 'ESP32', 'parts': [{'path': 'SwitchWaker-full.bin', 'offset': 0}]}]
        assert json.loads((site / 'firmware.json').read_text())['app_offset'] == '0x10000'
        for source, name in [('LICENSE', 'LICENSE'), ('NOTICE', 'NOTICE'), ('THIRD_PARTY_NOTICES.txt', 'THIRD_PARTY_NOTICES.txt')]:
            assert (target / name).read_bytes() == (ROOT / source).read_bytes()
        notes = (target / 'RELEASE_NOTES.md').read_text()
        assert label in notes and 'does not independently wake' in notes
        assert 'https://github.com/BRUNOsys-UG/SwitchWaker/tree/' + 'a' * 40 in notes
        for line in (dist / 'SHA256SUMS.txt').read_text().splitlines():
            digest, name = line.split('  ')
            assert hashlib.sha256((target / name).read_bytes()).hexdigest() == digest
        assert (site / '.nojekyll').exists() and (site / 'power.svg').exists()
    run('01.2.3', 'invalid', False)
    image[0x9000] = 0
    merged.write_bytes(image)
    run('1.2.3', 'nvs', False)
    image[0x9000] = 0xff
    image[0x10001] = 0
    merged.write_bytes(image)
    run('1.2.3', 'corrupt', False)
    image[0x10001] = app[1]
    merged.write_bytes(image)
    config['extra_esptool_args']['chip'] = 'esp32s3'
    args_file.write_text(json.dumps(config))
    run('1.2.3', 'chip', False)
    config['extra_esptool_args']['chip'] = 'esp32'
    config['flash_files']['0x9000'] = 'unexpected.bin'
    args_file.write_text(json.dumps(config))
    run('1.2.3', 'layout', False)
print('PASS: stable/dev packaging, versioned installer, checksums, rejection of invalid version, NVS data, app mismatch, wrong chip and flash layout')
