"""Prepare and publish a Bubble Engine release from the current Git branch."""
import argparse
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
VERSION_PATTERN = re.compile(
    r'(project\(\s*BubbleEngine\s+VERSION\s+)(\d+\.\d+\.\d+)',
    re.MULTILINE,
)
SEMVER_PATTERN = re.compile(r'(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)')


def current_version(root=ROOT):
    content = (root / 'CMakeLists.txt').read_text(encoding='utf-8')
    matches = list(VERSION_PATTERN.finditer(content))
    if len(matches) != 1:
        raise ValueError('Could not find exactly one BubbleEngine version in CMakeLists.txt')
    return matches[0].group(2)


def normalize_version(value):
    version = value[1:] if value.startswith('v') else value
    if not SEMVER_PATTERN.fullmatch(version):
        raise ValueError('Expected a stable version: MAJOR.MINOR.PATCH (optional leading v)')
    return version


def next_version(value, current):
    version = normalize_version(value)
    if tuple(map(int, version.split('.'))) <= tuple(map(int, current.split('.'))):
        raise ValueError(f'New version {version} must be greater than current version {current}')
    return version


def update_version(root, version):
    version = normalize_version(version)
    path = root / 'CMakeLists.txt'
    content = path.read_text(encoding='utf-8')
    matches = list(VERSION_PATTERN.finditer(content))
    if len(matches) != 1:
        raise ValueError('Could not find exactly one BubbleEngine version in CMakeLists.txt')
    updated = VERSION_PATTERN.sub(rf'\g<1>{version}', content, count=1)
    path.write_text(updated, encoding='utf-8')


def git(root, *arguments, check=True):
    result = subprocess.run(
        ['git', *arguments],
        cwd=root,
        text=True,
        capture_output=True,
        check=False,
    )
    if check and result.returncode:
        details = result.stderr.strip() or result.stdout.strip()
        raise RuntimeError(f'git {" ".join(arguments)} failed: {details}')
    return result


def publish(root, requested_version):
    version = next_version(requested_version, current_version(root))
    tag = 'v' + version
    if git(root, 'status', '--porcelain').stdout.strip():
        raise ValueError('Publishing requires a clean working tree')

    branch = git(root, 'branch', '--show-current').stdout.strip()
    if not branch:
        raise ValueError('Publishing requires a checked-out branch (not detached HEAD)')
    if 'origin' not in git(root, 'remote').stdout.splitlines():
        raise ValueError('Publishing requires a Git remote named origin')
    if git(root, 'show-ref', '--verify', '--quiet', f'refs/tags/{tag}', check=False).returncode == 0:
        raise ValueError(f'Local tag {tag} already exists')

    remote_tag = git(root, 'ls-remote', '--tags', '--refs', 'origin', f'refs/tags/{tag}')
    if remote_tag.stdout.strip():
        raise ValueError(f'Remote tag {tag} already exists on origin')

    update_version(root, version)
    git(root, 'add', 'CMakeLists.txt')
    git(root, 'diff', '--cached', '--check')
    git(root, 'commit', '-m', f'chore(release): {tag}')
    git(root, 'tag', '-a', tag, '-m', f'Bubble Engine {tag}')
    git(root, 'push', '--atomic', 'origin',
        f'HEAD:refs/heads/{branch}', f'refs/tags/{tag}')
    return tag


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('version', help='new stable version, e.g. 0.1.6 or v0.1.6')
    action = parser.add_mutually_exclusive_group()
    action.add_argument('--apply', action='store_true', help='update CMakeLists.txt only')
    action.add_argument('--publish', action='store_true',
                        help='commit the version, create a tag, and push it to origin')
    args = parser.parse_args()

    try:
        current = current_version()
        version = next_version(args.version, current)
        if args.publish:
            tag = publish(ROOT, version)
            print(f'Pushed {tag}; the GitHub release workflow will build and publish its assets.')
        elif args.apply:
            update_version(ROOT, version)
            print(f'Updated CMakeLists.txt: {current} -> {version}')
        else:
            print(f'Current version: {current}')
            print(f'Planned version: {version}')
            print('Preview only. Use --apply to update the version or --publish to push a release tag.')
    except (OSError, ValueError, RuntimeError) as error:
        print(f'Release preparation failed: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
