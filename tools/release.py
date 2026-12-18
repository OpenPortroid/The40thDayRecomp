"""Build, publish and verify the port's GitHub releases from Windows."""

import argparse
import hashlib
import json
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
REPO = 'OpenPortroid/The40thDayRecomp'
TAG = re.compile(r'(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)(?:-([a-z0-9][a-z0-9.-]*))?')
LAUNCHER = 'ArmyOfTwo40thDayLauncher.exe'
CHECKSUMS = 'SHA256SUMS.txt'
MARKER = 'ao40recomp.version'
SHADER_COMPILER = 'ao40_d3dcompiler_47.dll'
REQUIRED_FILES = {'ao40recomp.exe', 'rexruntime.dll', 'rexgpu-xenos.dll', 'gamecontrollerdb.txt',
                  'subtitles/en.tsv', 'subtitles/ru.tsv'}
SETTINGS = {'settings/' + name + '.toml' for name in ('audio', 'graphics', 'hardware', 'mapping', 'online')}
OPTIONAL_FILES = {'steam_api64.dll', 'ao2_install.exe'}


def version(tag):
    match = TAG.fullmatch(tag)
    if match is None or match[4] == 'stable':
        raise ValueError(f'Invalid release tag: {tag}')
    return tuple((len(part), part) for part in match.groups()[:3]), match[4] or 'stable'


def run(*command, capture=False, cwd=ROOT):
    return subprocess.run(command, cwd=cwd, check=True, text=True, encoding='utf-8',
                          stdout=subprocess.PIPE if capture else None).stdout


def gh_api(path, *options):
    output = run('gh', 'api', path, *options, capture=True)
    return json.loads(output) if output.strip() else None


def releases(repo):
    pages = gh_api(f'repos/{repo}/releases?per_page=100', '--paginate', '--slurp')
    return [release for page in pages for release in page]


def published_version(tag, catalog):
    number, channel = version(tag)
    for release in catalog:
        other = release['tag_name']
        if release['draft']:
            continue
        try:
            other_number, other_channel = version(other)
        except ValueError:
            continue
        if other_channel == channel and other_number >= number:
            raise ValueError(f'{tag} must be newer than published release {other} in {channel}')


def check_tag(repo, tag):
    if run('git', 'status', '--porcelain', capture=True).strip():
        raise ValueError('The working tree must be clean')
    head = run('git', 'rev-parse', 'HEAD', capture=True).strip()
    local = run('git', 'rev-parse', '--verify', f'refs/tags/{tag}^{{commit}}', capture=True).strip()
    remote = gh_api(f'repos/{repo}/git/ref/tags/{tag}')['object']
    while remote['type'] == 'tag':
        remote = gh_api(f"repos/{repo}/git/tags/{remote['sha']}")['object']
    if local != head or remote['type'] != 'commit' or remote['sha'] != head:
        raise ValueError(f'HEAD, the local tag and the tag in {repo} must point to the same commit')


def digest(path):
    with path.open('rb') as source:
        sha = hashlib.sha256()
        for chunk in iter(lambda: source.read(1024 * 1024), b''):
            sha.update(chunk)
        return sha.hexdigest()


def game_zip(tag, isa):
    suffix = '-avx1' if isa == 'avx1' else ''
    return f'ArmyOfTwo40thDay-v{tag}{suffix}.zip'


def localization_files(tag):
    files = run('git', 'ls-tree', '-r', '--name-only', f'refs/tags/{tag}', '--', 'port/localization/rus',
                capture=True).splitlines()
    allowed = {name.removeprefix('port/') for name in files if name.endswith('.int')}
    if not allowed:
        raise ValueError(f'No localization allowlist in tag {tag}')
    return allowed


def marker(tag, isa):
    return f'release_version = {tag}\nchannel = {version(tag)[1]}\nisa = {isa}\norigin = release\n'.encode('ascii')


def write_game_archive(path, build_dir, allowed, installation):
    with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED, compresslevel=6) as archive:
        for name in sorted(allowed):
            archive.write((ROOT / 'port' if name in SETTINGS else build_dir) / name, name)
        for name in sorted(OPTIONAL_FILES):
            if (build_dir / name).is_file():
                archive.write(build_dir / name, name)
        archive.writestr(MARKER, installation)


def build(tag, variants, staging, allowed):
    products = staging / 'assets'
    products.mkdir()
    port = ROOT / 'port'
    codegen = port / 'rexglue/win-amd64/bin/rexglue.exe'
    run(str(codegen), 'codegen', 'ao40recomp_manifest.toml', cwd=port)
    run(sys.executable, 'tools/stack_access.py')
    # sources.cmake is an output of codegen and absent on a clean checkout.
    run(str(codegen), 'codegen', 'ao40mp_manifest.toml', cwd=port / 'mp')
    run(sys.executable, 'tools/stack_access.py', '--mp')
    run('cmd.exe', '/d', '/c', 'build.cmd', 'release-sdk')
    for isa in variants:
        build_dir = staging / isa
        run('cmd.exe', '/d', '/c', 'build.cmd', 'release', tag, isa, str(build_dir))
        write_game_archive(products / game_zip(tag, isa), build_dir, allowed, marker(tag, isa))
    # Keep both archives readable by launchers that predate the Wine compiler.
    compiler = staging / variants[0] / SHADER_COMPILER
    if not compiler.is_file():
        raise ValueError(f'The Windows SDK redistributable {SHADER_COMPILER} is missing from {compiler.parent}')
    run('cmd.exe', '/d', '/c', r'launcher\build.cmd', tag, str(staging / 'launcher'), str(compiler))
    shutil.copyfile(staging / 'launcher' / LAUNCHER, products / LAUNCHER)
    (products / CHECKSUMS).write_bytes(checksum_text(products))
    return products


def checksum_text(products):
    return ''.join(f'{digest(path)}  {path.name}\n' for path in sorted(products.iterdir())
                   if path.name != CHECKSUMS).encode('ascii')


def check_exe(path, tag):
    # Passing the filename through stdin keeps it out of the PowerShell command text.
    info = subprocess.run(['powershell.exe', '-NoProfile', '-Command',
                           '[Diagnostics.FileVersionInfo]::GetVersionInfo([Console]::ReadLine()).ProductVersion'],
                          input=str(path) + '\n', text=True, capture_output=True, check=True)
    if info.stdout.strip() != tag:
        raise ValueError(f'{path.name} declares version {info.stdout.strip()!r}, expected {tag}')


def has_bundled_compiler(launcher):
    resource = subprocess.run(
        ['powershell.exe', '-NoProfile', '-Command',
         '$assembly = [Reflection.Assembly]::ReflectionOnlyLoadFrom([Console]::ReadLine()); '
         f'$assembly.GetManifestResourceNames() -ccontains "AO40Launcher.{SHADER_COMPILER}"'],
        input=str(launcher) + '\n', text=True, capture_output=True, check=True)
    return resource.stdout.strip() == 'True'


def check_packages(tag, products, scratch, allowed, *, require_bundled_compiler=False):
    archives = {game_zip(tag, isa): isa for isa in ('avx1', 'avx2')}
    names = {path.name for path in products.iterdir()}
    if not {LAUNCHER, CHECKSUMS} <= names or not names & archives.keys() or names - archives.keys() - {LAUNCHER, CHECKSUMS}:
        raise ValueError(f'Unexpected set of release assets: {sorted(names)}')
    if (products / CHECKSUMS).read_bytes() != checksum_text(products):
        raise ValueError('SHA256SUMS.txt does not match the release files')
    check_exe(products / LAUNCHER, tag)
    bundled_compiler = has_bundled_compiler(products / LAUNCHER)
    if require_bundled_compiler and not bundled_compiler:
        raise ValueError(f'{LAUNCHER} does not contain {SHADER_COMPILER}')
    optional = OPTIONAL_FILES if bundled_compiler else OPTIONAL_FILES | {SHADER_COMPILER}
    for name in sorted(names & archives.keys()):
        isa = archives[name]
        with zipfile.ZipFile(products / name) as archive:
            entries = set(archive.namelist())
            if (len(entries) != len(archive.infolist()) or not (allowed | {MARKER}) <= entries or
                    entries - allowed - optional - {MARKER}):
                raise ValueError(f'{name} has missing, duplicate or disallowed entries')
            if archive.testzip() is not None or archive.read(MARKER) != marker(tag, isa):
                raise ValueError(f'{name} is damaged or has incorrect installation information')
            check_exe(Path(archive.extract('ao40recomp.exe', scratch)), tag)


def check_assets(release, products):
    expected = {path.name: 'sha256:' + digest(path) for path in products.iterdir()}
    assets = release['assets']
    if len(assets) != len(expected) or set(expected) != {asset['name'] for asset in assets}:
        raise ValueError('The uploaded asset list does not match the local files')
    for asset in assets:
        if asset['state'] != 'uploaded' or asset.get('digest') != expected[asset['name']]:
            raise ValueError(f"GitHub upload or digest check failed for {asset['name']}")


def publish(args, staging, allowed):
    tag, repo = args.tag, args.repo
    _, channel = version(tag)
    check_tag(repo, tag)
    published_version(tag, releases(repo))
    products = build(tag, args.isa or ['avx2', 'avx1'], staging, allowed)
    check_packages(tag, products, staging / 'verify', allowed, require_bundled_compiler=True)

    catalog = releases(repo)
    published_version(tag, catalog)
    for release in catalog:
        if release['draft'] and release['tag_name'] == tag:
            gh_api(f"repos/{repo}/releases/{release['id']}", '--method', 'DELETE')
    notes = ['--notes-file', str(args.notes_file.resolve())] if args.notes_file else ['--generate-notes']
    prerelease = ['--prerelease'] if channel != 'stable' else []
    run('gh', 'release', 'create', tag, '--repo', repo, '--verify-tag', '--draft', *prerelease, *notes)
    run('gh', 'release', 'upload', tag, '--repo', repo, *(str(path) for path in sorted(products.iterdir())))
    catalog = releases(repo)
    published_version(tag, catalog)
    draft = next(release for release in catalog if release['tag_name'] == tag and release['draft'])
    check_assets(draft, products)
    check_tag(repo, tag)
    result = gh_api(f"repos/{repo}/releases/{draft['id']}", '--method', 'PATCH', '-F', 'draft=false',
                    '-f', 'make_latest=' + ('true' if channel == 'stable' else 'false'))
    print(result['html_url'])


def verify(args, staging, allowed):
    release = gh_api(f'repos/{args.repo}/releases/tags/{args.tag}')
    if release['draft'] or release['prerelease'] != (version(args.tag)[1] != 'stable'):
        raise ValueError('Release visibility does not match the tag')
    products = staging / 'assets'
    products.mkdir()
    run('gh', 'release', 'download', args.tag, '--repo', args.repo, '--pattern', '*', '--dir', str(products))
    check_assets(release, products)
    check_packages(args.tag, products, staging / 'verify', allowed)
    print(f'Verified {args.repo} release {args.tag}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='command', required=True)
    for name in ('release', 'drop', 'verify'):
        command = commands.add_parser(name)
        command.add_argument('tag')
        command.add_argument('--repo', default=REPO, help='GitHub owner/repo')
    release = commands.choices['release']
    release.add_argument('--isa', action='append', choices=('avx1', 'avx2'), help='build only the selected ISA')
    release.add_argument('--notes-file', type=Path)
    args = parser.parse_args()
    try:
        version(args.tag)
        if not re.fullmatch(r'[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+', args.repo):
            raise ValueError('The repository must be a GitHub owner/repo pair')
        if args.command == 'drop':
            run('gh', 'release', 'delete', args.tag, '--repo', args.repo, '--cleanup-tag')
            return 0
        allowed = REQUIRED_FILES | SETTINGS | localization_files(args.tag)
        build_root = ROOT / 'out'
        build_root.mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(prefix='release-', dir=build_root) as temp:
            action = publish if args.command == 'release' else verify
            action(args, Path(temp), allowed)
        return 0
    except (OSError, ValueError, subprocess.CalledProcessError, KeyError, StopIteration, zipfile.BadZipFile) as error:
        print(f'Error: {error}', file=sys.stderr)
        return 1


if __name__ == '__main__':
    sys.exit(main())
