#!/usr/bin/env python3
"""Select a successful main build and promote its immutable binaries."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import zipfile

STABLE = re.compile(r'v(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)')
SHA = re.compile(r'[0-9a-f]{40}')
DIGEST = re.compile(r'sha256:[0-9a-f]{64}')
NAME = 'SwitchWaker-ESP32'
COMMON_FILES = {'LICENSE', 'NOTICE', 'RELEASE_NOTES.md',
         'SHA256SUMS.txt', 'SwitchWaker-app.bin', 'SwitchWaker-full.bin',
         'firmware.json', 'manifest.json'}
FILES = COMMON_FILES | {'THIRD_PARTY_NOTICES.txt'}
LEGACY_FILES = COMMON_FILES | {'LICENSE-APACHE-2.0.txt'}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def validate(repo, tag):
    require(re.fullmatch(r'[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+', repo), 'Invalid repository')
    require(STABLE.fullmatch(tag), 'Version must be vMAJOR.MINOR.PATCH')


def api(path):
    return json.loads(subprocess.check_output(['gh', 'api', path], text=True))


def select(repo, tag, run_id=None, commit=None, request=api):
    validate(repo, tag)
    require(bool(run_id) != bool(commit), 'Specify a build run ID or an exact tagged commit')
    prefix = f'repos/{repo}/actions'
    if run_id:
        require(re.fullmatch(r'[1-9]\d*', str(run_id)), 'Invalid build run ID')
        runs = [request(f'{prefix}/runs/{run_id}')]
    else:
        require(SHA.fullmatch(commit), 'Invalid commit SHA')
        runs = request(f'{prefix}/workflows/firmware.yml/runs?head_sha={commit}&branch=main&status=success&per_page=100')['workflow_runs']

    for run in runs:
        sha = run.get('head_sha', '')
        if not (run.get('path', '').split('@')[0] == '.github/workflows/firmware.yml'
                and run.get('head_branch') == 'main'
                and run.get('event') in ('push', 'workflow_dispatch')
                and run.get('status') == 'completed' and run.get('conclusion') == 'success'
                and (run.get('head_repository') or {}).get('full_name', '').lower() == repo.lower()
                and SHA.fullmatch(sha) and (not commit or commit == sha)):
            continue
        artifacts = request(f"{prefix}/runs/{run['id']}/artifacts?name={NAME}&per_page=100")['artifacts']
        matches = [a for a in artifacts if a.get('name') == NAME and a.get('expired') is False]
        if len(matches) != 1:
            continue
        artifact = matches[0]
        if not DIGEST.fullmatch(artifact.get('digest') or ''):
            continue
        observed = artifact.get('workflow_run') or {}
        if observed and (observed.get('head_sha') != sha or observed.get('id') != run['id']):
            continue
        return {'tag': tag, 'commit': sha, 'run_id': str(run['id']),
                'artifact_id': str(artifact['id']), 'artifact_digest': artifact['digest']}
    raise ValueError('No unexpired verified successful main build artifact. Build the required commit first; release never compiles.')


# These files cannot affect the ESP32 binary. Installer and distribution
# documentation can be regenerated independently from the tag's source. A
# release-only commit can be tagged even when the exact immutable build
# predates the workflow change; all other source changes are rejected.
RELEASE_ONLY = {'README.md', '.github/workflows/firmware.yml',
                'scripts/promote-release.py', 'tests/test-promotion.py',
                'scripts/package-release.py', 'tests/test-release.py', 'tests/test-web-installer.py',
                'NOTICE', 'LICENSES/Apache-2.0.txt', 'THIRD_PARTY_NOTICES.txt',
                'web/index.html', 'web/installer.js'}


def verify_target(build_commit, release_commit, repository=Path('.')):
    require(SHA.fullmatch(build_commit) and SHA.fullmatch(release_commit), 'Invalid release target SHA')
    subprocess.run(['git', 'merge-base', '--is-ancestor', build_commit, release_commit],
                   cwd=repository, check=True)
    raw = subprocess.check_output(['git', 'diff', '--name-only', '--no-renames', '-z',
                                   build_commit, release_commit, '--'], cwd=repository)
    paths = [p for p in raw.decode('utf-8').split('\0') if p]
    changed = [p for p in paths if p not in RELEASE_ONLY and not p.startswith('docs/')]
    require(not changed, 'Release target differs from the verified build in firmware inputs or project license: '
            + ', '.join(changed))
    return paths


def write_json(path, value):
    path.write_text(json.dumps(value, indent=2) + '\n', encoding='utf-8')


def promote(archive, archive_digest, source, dist, site, repo, tag, commit, run_id, artifact_id, release_commit=None, release_source=None):
    validate(repo, tag)
    require(SHA.fullmatch(commit), 'Invalid source commit')
    release_commit = release_commit or commit
    release_source = release_source or source
    require(SHA.fullmatch(release_commit), 'Invalid release target SHA')
    require(DIGEST.fullmatch(archive_digest), 'Invalid artifact digest')
    require(re.fullmatch(r'[1-9]\d*', str(run_id)) and re.fullmatch(r'[1-9]\d*', str(artifact_id)),
            'Invalid build provenance')
    require(not dist.exists() and not site.exists(), 'Output directories already exist')
    require('sha256:' + digest(archive.read_bytes()) == archive_digest, 'Build artifact archive checksum mismatch')

    with zipfile.ZipFile(archive) as zip_file:
        entries = zip_file.infolist()
        files = {e.filename for e in entries}
        require(len(entries) == len(files) and files in (FILES, LEGACY_FILES),
                'Unexpected artifact contents')
        require(all(not e.is_dir() for e in entries), 'Unexpected artifact directory')
        data = {name: zip_file.read(name) for name in files}

    checksums = {}
    for line in data['SHA256SUMS.txt'].decode('utf-8').splitlines():
        checksum, name = line.split('  ', 1)
        require(name in files - {'SHA256SUMS.txt'} and name not in checksums,
                'Unexpected or duplicate checksum entry')
        require(re.fullmatch(r'[0-9a-f]{64}', checksum) and digest(data[name]) == checksum,
                f'Build file checksum mismatch: {name}')
        checksums[name] = checksum
    require(set(checksums) == files - {'SHA256SUMS.txt'}, 'Incomplete build checksums')
    metadata = json.loads(data['firmware.json'])
    build_version = f'dev-{commit[:12]}'
    require(metadata.get('name') == 'SwitchWaker' and metadata.get('version') == build_version
            and metadata.get('repository', '').lower() == repo.lower() and metadata.get('commit') == commit
            and metadata.get('chip') == 'esp32' and metadata.get('flash_size') == '4MB'
            and metadata.get('app_offset') == '0x10000', 'Artifact does not describe the selected build')
    manifest = json.loads(data['manifest.json'])
    require(manifest.get('name') == 'SwitchWaker' and manifest.get('version') == build_version
            and manifest.get('new_install_prompt_erase') is True
            and manifest.get('builds') == [{'chipFamily': 'ESP32', 'parts': [{'path': 'SwitchWaker-full.bin', 'offset': 0}]}],
            'Unexpected build manifest')
    app, image = data['SwitchWaker-app.bin'], data['SwitchWaker-full.bin']
    require(0 < len(app) <= 0x3f0000 and app[0] == 0xe9 and 0x10000 + len(app) <= len(image) <= 0x400000
            and image[0x1000] == 0xe9 and image[0x10000:0x10000 + len(app)] == app
            and image[0x9000:0x10000] == b'\xff' * 0x7000, 'Invalid ESP32 flash image')
    dependency = ('LICENSES/Apache-2.0.txt', 'LICENSE-APACHE-2.0.txt') if files == LEGACY_FILES else ('THIRD_PARTY_NOTICES.txt', 'THIRD_PARTY_NOTICES.txt')
    for path, name in [('LICENSE', 'LICENSE'), ('NOTICE', 'NOTICE'), dependency]:
        require((source / path).read_bytes() == data[name], f'License/source mismatch: {name}')
    require((release_source / 'LICENSE').read_bytes() == data['LICENSE'], 'Project license changed since build')
    notes = (release_source / 'docs/RELEASE_NOTES.md').read_text(encoding='utf-8')

    dist.mkdir(parents=True)
    for name in ('SwitchWaker-app.bin', 'SwitchWaker-full.bin'):
        (dist / name).write_bytes(data[name])
    for name in ('LICENSE', 'NOTICE', 'THIRD_PARTY_NOTICES.txt'):
        shutil.copyfile(release_source / name, dist / name)
    metadata.update(version=tag[1:], build_version=build_version, release_commit=release_commit,
                    build_run_id=int(run_id), build_artifact_id=int(artifact_id), build_artifact_digest=archive_digest)
    manifest['version'] = tag[1:]
    write_json(dist / 'firmware.json', metadata)
    write_json(dist / 'manifest.json', manifest)
    source_url = f'https://github.com/{repo}/tree/{commit}'
    run_url = f'https://github.com/{repo}/actions/runs/{run_id}'
    release_url = f'https://github.com/{repo}/tree/{release_commit}'
    (dist / 'RELEASE_NOTES.md').write_text(
        f'# SwitchWaker {tag}\n\n{notes}\n'
        f'**Exact build source:** [{commit}]({source_url})\n\n'
        f'**Release tag source:** [{release_commit}]({release_url}). Any differences from the build source are release tooling, installer assets, or documentation only.\n\n'
        f'**Original build:** [{build_version}]({run_url}). Both firmware binaries are unchanged; '
        f'the release version is distribution metadata.\n', encoding='utf-8')
    (dist / 'SHA256SUMS.txt').write_text(''.join(f'{digest(p.read_bytes())}  {p.name}\n'
        for p in sorted(dist.iterdir()) if p.is_file()), encoding='utf-8')
    shutil.copytree(release_source / 'web', site)
    shutil.copytree(dist, site / 'firmware' / tag)
    shutil.copyfile(dist / 'firmware.json', site / 'firmware.json')
    (site / '.nojekyll').touch()
    print(f'Promoted {tag} from run {run_id}; unchanged binary SHA-256:')
    for name in ('SwitchWaker-app.bin', 'SwitchWaker-full.bin'):
        print(f'{checksums[name]}  {name}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='operation', required=True)
    choose = sub.add_parser('select')
    package = sub.add_parser('package')
    target = sub.add_parser('verify-target')
    target.add_argument('--build-commit', required=True)
    target.add_argument('--release-commit', required=True)
    target.add_argument('--repository', type=Path, default=Path('.'))
    for command in (choose, package):
        command.add_argument('--repo', required=True)
        command.add_argument('--tag', required=True)
    choose.add_argument('--run-id')
    choose.add_argument('--commit')
    package.add_argument('--release-commit', required=True)
    package.add_argument('--release-source', type=Path, required=True)
    for name in ('archive', 'source', 'dist', 'site'):
        package.add_argument('--' + name, type=Path, required=True)
    for name in ('archive-digest', 'commit', 'run-id', 'artifact-id'):
        package.add_argument('--' + name, required=True)
    args = vars(parser.parse_args())
    operation = args.pop('operation')
    try:
        if operation == 'select':
            print(json.dumps(select(**args)))
        elif operation == 'verify-target':
            print('Verified release-only changes: ' + ', '.join(verify_target(**args)))
        else:
            promote(**args)
    except (OSError, ValueError, KeyError, TypeError, subprocess.CalledProcessError, zipfile.BadZipFile) as error:
        parser.exit(1, f'Release promotion failed: {error}\n')


if __name__ == '__main__':
    main()
