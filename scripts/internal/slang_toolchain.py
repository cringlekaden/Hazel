"""Install the offline compiler in the dependency cache. Never called by a player."""
import hashlib
import json
import os
from pathlib import Path
import platform
import subprocess
import tarfile
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[2]
PINS = json.loads((ROOT/'scripts/dependencies/slang.json').read_text())
VERSION = PINS['version']
HOST = platform.system() + '-' + platform.machine()


def digest(data):
    return hashlib.sha256(data).hexdigest()


def compiler():
    if HOST not in PINS['archives']:
        raise RuntimeError('No qualified Slang archive for ' + HOST)
    suffix, checksum = PINS['archives'][HOST]
    name = f'slang-{VERSION}-{suffix}'
    cache = ROOT/'build/dependencies/slang'
    cache.mkdir(parents=True, exist_ok=True)
    install = cache/checksum
    binary = install/'bin'/('slangc.exe' if os.name == 'nt' else 'slangc')
    receipt = install/'installed.json'
    if not receipt.exists():
        with tempfile.TemporaryDirectory(dir=cache) as work:
            archive = cache/name
            if not archive.exists():
                incoming = Path(work)/name
                subprocess.run(['curl', '-fLsS', '--retry', '2', f"{PINS['release']}/v{VERSION}/{name}",
                                '-o', incoming], check=True)
                if digest(incoming.read_bytes()) != checksum:
                    raise RuntimeError('Slang download checksum mismatch for ' + name)
                incoming.replace(archive)
            if digest(archive.read_bytes()) != checksum:
                raise RuntimeError(f'Corrupt Slang archive {archive}, expected SHA256 {checksum}')
            stage = Path(work)/'install'
            stage.mkdir()
            if name.endswith('.zip'):
                with zipfile.ZipFile(archive) as package:
                    package.extractall(stage)
            else:
                with tarfile.open(archive) as package:
                    # Older system Python lacks tar filters. Only a verified release reaches extraction.
                    package.extractall(stage, **({'filter':'data'} if hasattr(tarfile, 'data_filter') else {}))
            cli = stage/binary.relative_to(install)
            cli.chmod(0o755)
            files = [cli]
            for folder in (stage/'bin', stage/'lib'):
                files.extend(p for p in folder.glob('*slang-compiler*') if p.is_file() and not p.is_symlink())
            if len(files) < 2:
                raise RuntimeError('Missing Slang compiler library in ' + name)
            (stage/receipt.name).write_text(json.dumps({str(p.relative_to(stage)): digest(p.read_bytes()) for p in files}))
            try:
                stage.rename(install)
            except OSError:
                if not receipt.exists():
                    raise
    files = json.loads(receipt.read_text())
    if str(binary.relative_to(install)) not in files or len(files) < 2:
        raise RuntimeError('Incomplete Slang installation receipt')
    for path, expected in files.items():
        if digest((install/path).read_bytes()) != expected:
            raise RuntimeError('Changed Slang compiler installation: ' + path)
    version = subprocess.check_output([binary, '-version'], stderr=subprocess.STDOUT, text=True).strip()
    if version != VERSION:
        raise RuntimeError(f'Expected Slang {VERSION}, found {version}')
    return binary
