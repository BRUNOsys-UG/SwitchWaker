#!/usr/bin/env python3
"""Exercise selection and promotion of immutable build artifacts without ESP-IDF."""
import hashlib
import importlib.util
import json
from pathlib import Path
import tempfile
import subprocess
import zipfile

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('promotion', ROOT / 'scripts/promote-release.py')
promotion = importlib.util.module_from_spec(spec)
spec.loader.exec_module(promotion)
REPO = 'BRUNOsys-UG/SwitchWaker'
COMMIT = 'a' * 40
RUN = 42
ARTIFACT = 99
TAG = 'v1.2.3'
run = {'id': RUN, 'path': '.github/workflows/firmware.yml', 'head_branch': 'main',
       'head_sha': COMMIT, 'head_repository': {'full_name': REPO}, 'event': 'push',
       'status': 'completed', 'conclusion': 'success'}
artifact = {'name': 'SwitchWaker-ESP32', 'id': ARTIFACT, 'expired': False,
            'digest': 'sha256:' + 'b' * 64, 'workflow_run': {'id': RUN, 'head_sha': COMMIT}}


def fake(run_data=run, artifacts=None):
    if artifacts is None:
        artifacts = [artifact]

    def request(path):
        if '/artifacts?' in path:
            return {'artifacts': artifacts}
        if '/workflows/' in path:
            return {'workflow_runs': [run_data]}
        return run_data
    return request


def rejects(call, message):
    try:
        call()
    except ValueError as error:
        assert message in str(error), error
    else:
        raise AssertionError(f'Expected rejection: {message}')


for kwargs in ({'run_id': str(RUN)}, {'commit': COMMIT}):
    selected = promotion.select(REPO, TAG, request=fake(), **kwargs)
    assert selected == {'tag': TAG, 'commit': COMMIT, 'run_id': str(RUN),
                        'artifact_id': str(ARTIFACT), 'artifact_digest': artifact['digest']}
for changed in ({'conclusion': 'failure'}, {'status': 'in_progress'}, {'event': 'pull_request'},
                {'head_branch': 'other'}, {'head_repository': {'full_name': 'fork/SwitchWaker'}},
                {'path': '.github/workflows/other.yml'}):
    rejects(lambda: promotion.select(REPO, TAG, run_id=str(RUN), request=fake(dict(run, **changed))),
            'No unexpired verified')
for artifacts in ([], [dict(artifact, expired=True)], [dict(artifact, digest=None)], [artifact, artifact],
                  [dict(artifact, workflow_run={'id': RUN, 'head_sha': 'b' * 40})]):
    rejects(lambda: promotion.select(REPO, TAG, run_id=str(RUN), request=fake(artifacts=artifacts)),
            'No unexpired verified')
rejects(lambda: promotion.select(REPO, TAG, commit='b' * 40, request=fake()), 'No unexpired verified')
rejects(lambda: promotion.select(REPO, '1.2.3', run_id=str(RUN), request=fake()), 'Version must')
rejects(lambda: promotion.select(REPO, TAG, run_id='not-a-run', request=fake()), 'Invalid build run ID')

with tempfile.TemporaryDirectory() as directory:
    repo = Path(directory)

    def git(*args):
        return subprocess.check_output(['git', '-C', str(repo), *args], text=True,
                                       stderr=subprocess.DEVNULL).strip()

    git('init', '-q')
    git('config', 'user.name', 'Test')
    git('config', 'user.email', 'test@example.invalid')
    (repo / 'SwitchWaker.ino').write_text('firmware')
    (repo / 'docs').mkdir()
    (repo / '.github/workflows').mkdir(parents=True)
    (repo / '.github/workflows/firmware.yml').write_text('old workflow')
    git('add', '.')
    git('commit', '-qm', 'build')
    build_sha = git('rev-parse', 'HEAD')
    (repo / '.github/workflows/firmware.yml').write_text('release-only workflow')
    (repo / 'docs/RELEASING.md').write_text('documentation')
    git('add', '.')
    git('commit', '-qm', 'release tooling')
    release_sha = git('rev-parse', 'HEAD')
    assert set(promotion.verify_target(build_sha, release_sha, repo)) == {
        '.github/workflows/firmware.yml', 'docs/RELEASING.md'}
    assert promotion.verify_target(build_sha, build_sha, repo) == []
    (repo / 'SwitchWaker.ino').rename(repo / 'docs/hidden.ino')
    git('add', '-A')
    git('commit', '-qm', 'firmware removed')
    rejects(lambda: promotion.verify_target(build_sha, git('rev-parse', 'HEAD'), repo),
            'firmware inputs or project license: SwitchWaker.ino')

with tempfile.TemporaryDirectory() as directory:
    tmp = Path(directory)
    app = b'\xe9' + b'A' * 8191
    image = bytearray(b'\xff' * (0x10000 + len(app)))
    image[0x1000] = 0xe9
    image[0x10000:] = app
    metadata = {'name': 'SwitchWaker', 'version': 'dev-' + COMMIT[:12], 'chip': 'esp32',
                'flash_size': '4MB', 'app_offset': '0x10000', 'repository': REPO, 'commit': COMMIT}
    manifest = {'name': 'SwitchWaker', 'version': metadata['version'], 'new_install_prompt_erase': True,
                'builds': [{'chipFamily': 'ESP32', 'parts': [{'path': 'SwitchWaker-full.bin', 'offset': 0}]}]}
    data = {'SwitchWaker-app.bin': app, 'SwitchWaker-full.bin': bytes(image),
            'firmware.json': json.dumps(metadata).encode(), 'manifest.json': json.dumps(manifest).encode(),
            'RELEASE_NOTES.md': b'Original build notes',
            'LICENSE': (ROOT / 'LICENSE').read_bytes(), 'NOTICE': (ROOT / 'NOTICE').read_bytes(),
            'THIRD_PARTY_NOTICES.txt': (ROOT / 'THIRD_PARTY_NOTICES.txt').read_bytes()}

    def archive(files, suffix, checksums=None):
        path = tmp / f'{suffix}.zip'
        if checksums is None:
            checksums = ''.join(f'{hashlib.sha256(value).hexdigest()}  {name}\n' for name, value in files.items()).encode()
        with zipfile.ZipFile(path, 'w') as bundle:
            for name, value in files.items():
                bundle.writestr(name, value)
            bundle.writestr('SHA256SUMS.txt', checksums)
        return path, 'sha256:' + hashlib.sha256(path.read_bytes()).hexdigest()

    def promote(path, checksum, suffix, **kwargs):
        options = dict(archive=path, archive_digest=checksum, source=ROOT, dist=tmp / f'dist-{suffix}',
                       site=tmp / f'site-{suffix}', repo=REPO, tag=TAG, commit=COMMIT, run_id=str(RUN), artifact_id=str(ARTIFACT))
        options.update(kwargs)
        promotion.promote(**options)
        return options['dist'], options['site']

    path, checksum = archive(data, 'valid')
    original_zip = path.read_bytes()
    dist, site = promote(path, checksum, 'valid', release_commit='b' * 40)
    version_dir = site / 'firmware' / TAG
    for name in ('SwitchWaker-app.bin', 'SwitchWaker-full.bin'):
        assert (dist / name).read_bytes() == data[name] == (version_dir / name).read_bytes()
    released = json.loads((dist / 'firmware.json').read_text())
    assert released['version'] == '1.2.3' and released['build_version'] == metadata['version']
    assert released['build_run_id'] == RUN and released['build_artifact_id'] == ARTIFACT
    assert released['commit'] == COMMIT and released['build_artifact_digest'] == checksum
    assert released['release_commit'] == 'b' * 40
    assert json.loads((version_dir / 'manifest.json').read_text())['version'] == '1.2.3'
    assert (site / 'firmware.json').read_bytes() == (dist / 'firmware.json').read_bytes()
    assert (site / 'index.html').read_bytes() == (ROOT / 'web/index.html').read_bytes()
    assert (dist / 'THIRD_PARTY_NOTICES.txt').read_bytes() == data['THIRD_PARTY_NOTICES.txt']
    assert not (dist / 'LICENSE-APACHE-2.0.txt').exists()
    assert (site / '.nojekyll').is_file()
    assert f'/actions/runs/{RUN}' in (dist / 'RELEASE_NOTES.md').read_text()
    for line in (dist / 'SHA256SUMS.txt').read_text().splitlines():
        expected, name = line.split('  ')
        assert hashlib.sha256((dist / name).read_bytes()).hexdigest() == expected
    # Promote an artifact produced by the previous packager without
    # exposing its obsolete project-license asset or website.
    legacy_source = tmp / 'legacy-source'
    (legacy_source / 'LICENSES').mkdir(parents=True)
    (legacy_source / 'LICENSE').write_bytes(data['LICENSE'])
    (legacy_source / 'NOTICE').write_bytes(b'old attribution')
    (legacy_source / 'LICENSES/Apache-2.0.txt').write_bytes(b'old license file')
    legacy_data = dict(data)
    legacy_data.pop('THIRD_PARTY_NOTICES.txt')
    legacy_data['NOTICE'] = b'old attribution'
    legacy_data['LICENSE-APACHE-2.0.txt'] = b'old license file'
    legacy, legacy_digest = archive(legacy_data, 'legacy')
    legacy_dist, legacy_site = promote(legacy, legacy_digest, 'legacy', source=legacy_source, release_source=ROOT)
    assert (legacy_dist / 'SwitchWaker-app.bin').read_bytes() == app
    assert (legacy_dist / 'SwitchWaker-full.bin').read_bytes() == bytes(image)
    assert not (legacy_dist / 'LICENSE-APACHE-2.0.txt').exists()
    assert (legacy_dist / 'NOTICE').read_bytes() == data['NOTICE']
    assert (legacy_dist / 'THIRD_PARTY_NOTICES.txt').read_bytes() == data['THIRD_PARTY_NOTICES.txt']
    assert (legacy_site / 'web' / 'index.html').exists() is False
    assert (legacy_site / 'index.html').read_bytes() == (ROOT / 'web/index.html').read_bytes()
    assert path.read_bytes() == original_zip
    rejects(lambda: promote(path, 'sha256:' + '0' * 64, 'bad-archive'), 'archive checksum mismatch')

    with zipfile.ZipFile(path) as bundle:
        original_checksums = bundle.read('SHA256SUMS.txt')
    altered = dict(data, **{'SwitchWaker-app.bin': b'X' + app[1:]})
    bad, bad_digest = archive(altered, 'tampered', original_checksums)
    rejects(lambda: promote(bad, bad_digest, 'tampered'), 'Build file checksum mismatch')
    bad, bad_digest = archive(data, 'incomplete', b'')
    rejects(lambda: promote(bad, bad_digest, 'incomplete'), 'Incomplete build checksums')
    mismatched = dict(data, **{'firmware.json': json.dumps(dict(metadata, commit='b' * 40)).encode()})
    bad, bad_digest = archive(mismatched, 'wrong-commit')
    rejects(lambda: promote(bad, bad_digest, 'wrong-commit'), 'does not describe the selected build')
    bad, bad_digest = archive(altered, 'bad-image')
    rejects(lambda: promote(bad, bad_digest, 'bad-image'), 'Invalid ESP32 flash image')
    bad, bad_digest = archive(dict(data, LICENSE=b'wrong'), 'bad-license')
    rejects(lambda: promote(bad, bad_digest, 'bad-license'), 'License/source mismatch')

print('PASS: successful exact-build selection, byte-identical promotion, versioned installer, integrity failures and missing/expired/failed/untrusted artifacts')
