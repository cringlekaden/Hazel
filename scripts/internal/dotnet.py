"""Pinned .NET SDK, Coral source, and private runtime layout."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import tarfile
import tempfile
import urllib.request
import zipfile


def sdk_path(root):
    return root / 'build/dependencies/dotnet'


def coral_path(root):
    return root / 'build/dependencies/coral'


def executable(sdk, system):
    return sdk / ('dotnet.exe' if system == 'windows' else 'dotnet')


def nethost_path(sdk, system, pin):
    rid = pin['artifacts'][system]['rid']
    return sdk / 'packs' / f'Microsoft.NETCore.App.Host.{rid}' / pin['runtime'] / 'runtimes' / rid / 'native'


def runtime_parts(sdk, system, pin):
    return [executable(sdk, system), sdk / 'LICENSE.txt', sdk / 'ThirdPartyNotices.txt',
            sdk / 'host/fxr' / pin['runtime'], sdk / 'shared/Microsoft.NETCore.App' / pin['runtime']]


def environment(sdk, cache):
    env = os.environ.copy()
    env.update(DOTNET_ROOT=str(sdk), DOTNET_CLI_HOME=str(cache / 'dotnet-home'),
               DOTNET_NOLOGO='1', DOTNET_CLI_TELEMETRY_OPTOUT='1', DOTNET_CLI_WORKLOAD_UPDATE_NOTIFY_DISABLE='true')
    return env


def file_hash(path, algorithm):
    digest = hashlib.new(algorithm)
    with path.open('rb') as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b''):
            digest.update(chunk)
    return digest.hexdigest()


def download(root, url, algorithm, checksum, filename=None):
    archive = root / 'build/downloads' / (filename or url.rsplit('/', 1)[-1])
    archive.parent.mkdir(parents=True, exist_ok=True)
    if archive.is_file() and file_hash(archive, algorithm) == checksum:
        return archive
    print(f'Downloading {url}', flush=True)
    with tempfile.TemporaryDirectory(prefix='.download-', dir=archive.parent) as directory:
        pending = Path(directory) / archive.name
        with urllib.request.urlopen(url, timeout=60) as response, pending.open('wb') as destination:
            shutil.copyfileobj(response, destination)
        if file_hash(pending, algorithm) != checksum:
            raise RuntimeError(f'Checksum mismatch for pinned dependency {archive.name}')
        os.replace(pending, archive)
    return archive


def extract(archive, directory):
    if archive.suffix == '.zip':
        with zipfile.ZipFile(archive) as package:
            package.extractall(directory)
    else:
        # Both tar inputs have a pinned digest verified before extraction.
        with tarfile.open(archive) as package:
            package.extractall(directory)


def marker_matches(directory, identity):
    try:
        return json.loads((directory / '.hazel-dependency.json').read_text()) == identity
    except (OSError, ValueError):
        return False


def publish(directory, final, identity):
    (directory / '.hazel-dependency.json').write_text(json.dumps(identity, sort_keys=True) + '\n')
    with tempfile.TemporaryDirectory(prefix='.previous-', dir=final.parent) as temporary:
        previous = Path(temporary) / final.name
        if final.exists():
            os.replace(final, previous)
        try:
            os.replace(directory, final)
        except OSError:
            if previous.exists():
                os.replace(previous, final)
            raise


def prepare_sdk(root, system, pin):
    sdk = sdk_path(root)
    artifact = pin['artifacts'][system]
    identity = {'sdk': pin['sdk'], 'runtime': pin['runtime'], **artifact}
    host = nethost_path(sdk, system, pin)
    host_library = 'nethost.lib' if system == 'windows' else 'libnethost.a'
    required = [*runtime_parts(sdk, system, pin), sdk / 'sdk' / pin['sdk'] / 'dotnet.dll',
                host / 'nethost.h', host / host_library]
    if system == 'windows':
        required.append(host / 'nethost.dll')
    if marker_matches(sdk, identity) and all(path.exists() for path in required):
        return sdk

    suffix = 'zip' if system == 'windows' else 'tar.gz'
    name = f"dotnet-sdk-{pin['sdk']}-{artifact['rid']}.{suffix}"
    url = f"https://builds.dotnet.microsoft.com/dotnet/Sdk/{pin['sdk']}/{name}"
    archive = download(root, url, 'sha512', artifact['sha512'])
    sdk.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='.dotnet-', dir=sdk.parent) as temporary:
        pending = Path(temporary) / 'sdk'
        pending.mkdir()
        extract(archive, pending)
        if any(not (pending / path.relative_to(sdk)).exists() for path in required):
            raise RuntimeError(f'Pinned .NET SDK archive is incomplete: {archive.name}')
        publish(pending, sdk, identity)
    return sdk


def prepare_coral(root, pin, run):
    coral = coral_path(root)
    patch = root / 'scripts/internal/coral/local-types.patch'
    files = [coral / 'Coral.Native/Source/Coral/HostInstance.cpp',
             coral / 'Coral.Managed/Coral.Managed-Static.csproj', coral / 'LICENSE']
    identity = {**pin, 'patch_sha256': file_hash(patch, 'sha256')}
    if marker_matches(coral, identity) and all(path.is_file() for path in files):
        return coral

    commit = pin['commit']
    archive = download(root, f'https://codeload.github.com/StudioCherno/Coral/tar.gz/{commit}',
                       'sha256', pin['sha256'], f'Coral-{commit}.tar.gz')
    coral.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='.coral-', dir=coral.parent) as temporary:
        extract(archive, temporary)
        pending = Path(temporary) / f'Coral-{commit}'
        # Make patch paths relative to Coral even when this checkout is nested in Hazel.
        run(['git', 'init', '--quiet', pending])
        run(['git', 'apply', patch], cwd=pending)
        shutil.rmtree(pending / '.git')
        if any(not (pending / path.relative_to(coral)).is_file() for path in files):
            raise RuntimeError(f'Pinned Coral archive is incomplete: {archive.name}')
        publish(pending, coral, identity)
    return coral
