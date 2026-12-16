#!/usr/bin/env python3
"""Package the real ESP-IDF build for release and the static Web Serial installer."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil

ROOT = Path(__file__).resolve().parents[1]
STABLE = re.compile(r'(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)')
DEV = re.compile(r'dev-[0-9a-f]{12}')


def require(condition, message):
    if not condition:
        raise ValueError(message)


def write_json(path, value):
    path.write_text(json.dumps(value, indent=2) + '\n', encoding='utf-8')


def package(build, merged, dist, site, version, repository, commit):
    require(STABLE.fullmatch(version) or DEV.fullmatch(version), 'Invalid release version')
    require(re.fullmatch(r'[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+', repository), 'Invalid repository')
    require(re.fullmatch(r'[0-9a-f]{40}', commit), 'Invalid commit SHA')
    require(not dist.exists() and not site.exists(), 'Output directories already exist; remove them first')
    config = json.loads((build / 'flasher_args.json').read_text())
    require(config.get('extra_esptool_args', {}).get('chip') == 'esp32', 'Not an original ESP32 build')
    files = {int(offset, 0): build / name for offset, name in config['flash_files'].items()}
    require(set(files) == {0x1000, 0x8000, 0x10000}, 'Unexpected flash layout; review packaging before release')
    app = (build / 'SwitchWaker.bin').read_bytes()
    require(files[0x10000].resolve() == (build / 'SwitchWaker.bin').resolve(), 'Unexpected app path')
    require(0 < len(app) <= 0x3f0000 and app[0] == 0xe9, 'Invalid or oversized ESP32 application')
    image = merged.read_bytes()
    require(len(image) <= 0x400000 and len(image) >= 0x10000 + len(app), 'Invalid merged flash image length')
    require(image[0x10000:0x10000 + len(app)] == app, 'Merged image and app do not match')
    require(image[0x9000:0x10000] == b'\xff' * 0x7000, 'Merged image unexpectedly contains NVS/PHY data')
    # The bootloader header may be adjusted by esptool during merging, so check
    # its image marker and compare the unmodified partition table and app.
    require(image[0x1000] == 0xe9, 'Merged image is missing the ESP32 bootloader')
    partition = files[0x8000].read_bytes()
    require(partition and image[0x8000:0x8000 + len(partition)] == partition, 'Partition table mismatch')
    label = 'v' + version if STABLE.fullmatch(version) else version
    dist.mkdir(parents=True)
    (dist / 'SwitchWaker-app.bin').write_bytes(app)
    (dist / 'SwitchWaker-full.bin').write_bytes(image)
    metadata = {'name': 'SwitchWaker', 'version': version, 'chip': 'esp32', 'flash_size': '4MB',
                'app_offset': '0x10000', 'repository': repository, 'commit': commit,
                'esp_idf': '6.1.1', 'arduino_esp32': '4.0.0', 'esp_mqtt': '1.1.0'}
    write_json(dist / 'firmware.json', metadata)
    write_json(dist / 'manifest.json', {'name': 'SwitchWaker', 'version': version,
        'new_install_prompt_erase': True, 'builds': [{'chipFamily': 'ESP32',
        'parts': [{'path': 'SwitchWaker-full.bin', 'offset': 0}]}]})
    for source, name in [('LICENSE', 'LICENSE'), ('NOTICE', 'NOTICE'),
                         ('THIRD_PARTY_NOTICES.txt', 'THIRD_PARTY_NOTICES.txt')]:
        shutil.copyfile(ROOT / source, dist / name)
    source_url = f'https://github.com/{repository}/tree/{commit}'
    notes = (ROOT / 'docs/RELEASE_NOTES.md').read_text(encoding='utf-8')
    (dist / 'RELEASE_NOTES.md').write_text(
        f'# SwitchWaker {label}\n\n{notes}\n'
        f'**Exact build source:** [{commit}]({source_url})\n', encoding='utf-8')
    (dist / 'SHA256SUMS.txt').write_text(''.join(f'{hashlib.sha256(p.read_bytes()).hexdigest()}  {p.name}\n'
        for p in sorted(dist.iterdir()) if p.is_file()), encoding='utf-8')
    shutil.copytree(ROOT / 'web', site)
    shutil.copytree(dist, site / 'firmware' / label)
    shutil.copyfile(dist / 'firmware.json', site / 'firmware.json')
    (site / '.nojekyll').touch()
    print(f'Packaged {label}: {len(app):,} app bytes, {len(image):,} merged bytes')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', type=Path, default=ROOT / 'build')
    parser.add_argument('--merged', type=Path, default=ROOT / 'build' / 'SwitchWaker-full.bin')
    parser.add_argument('--dist', type=Path, default=ROOT / 'dist')
    parser.add_argument('--site', type=Path, default=ROOT / 'site')
    parser.add_argument('--version', required=True)
    parser.add_argument('--repository', required=True)
    parser.add_argument('--commit', required=True)
    args = parser.parse_args()
    try:
        package(**vars(args))
    except (OSError, ValueError, KeyError) as error:
        parser.exit(1, f'Packaging failed: {error}\n')


if __name__ == '__main__':
    main()
