#!/usr/bin/env python3
"""Install the pinned native WASI-SDK into the editor's default tools path."""
import argparse
import hashlib
import os
from pathlib import Path
import platform
import subprocess
import tarfile
import tempfile

HASHES = {
    'x86_64-linux': '0507679dff16814b74516cd969a9b16d2ced1347388024bc7966264648c78bfb',
    'arm64-linux': '6f2977942308d91b0123978da3c6a0d6fce780994b3b020008c617e26764ea40',
    'arm64-macos': '2c2ed99296857e60fd14c3f40fe226231f296409502491094704089c31a16740',
    'x86_64-macos': '1594a0791309781bf0d0224431c3556ec4a2326b205687b659f6550d08d8b13e',
}

def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--archive', type=Path, help='Use an already downloaded archive (SHA-256 still checked)')
    args = ap.parse_args()
    arch = {'aarch64': 'arm64', 'AMD64': 'x86_64'}.get(platform.machine(), platform.machine())
    system = {'Darwin': 'macos', 'Linux': 'linux'}.get(platform.system(), '')
    host = arch + '-' + system
    if host not in HASHES:
        raise SystemExit('Unsupported host: ' + host + '; configure WASI_SDK_DIR manually.')
    target = Path(__file__).resolve().parent / 'wasm/wasi-sdk'
    marker = target / '.tizi-sdk'
    if marker.exists() and marker.read_text() == '30.0-' + host:
        subprocess.run([str(target / 'bin/clang'), '--version'], check=True)
        return
    # Only replace the known broken links from the old repository layout.
    if target.exists() and any(not p.is_symlink() or p.exists() for p in target.iterdir()):
        raise SystemExit(f'{target} contains an existing installation; use WASI_SDK_DIR to select it.')
    target.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='.wasi-install-', dir=target.parent) as tmp:
        tmp = Path(tmp)
        archive = args.archive or tmp / 'sdk.tar.gz'
        if not args.archive:
            url = f'https://github.com/WebAssembly/wasi-sdk/releases/download/wasi-sdk-30/wasi-sdk-30.0-{host}.tar.gz'
            subprocess.run(['curl', '-L', '--fail', '--retry', '3', '--output', str(archive), url], check=True)
        if hashlib.sha256(archive.read_bytes()).hexdigest() != HASHES[host]:
            raise SystemExit('WASI-SDK archive checksum mismatch')
        with tarfile.open(archive) as package:
            package.extractall(tmp, filter='data')
        staged = tmp / ('wasi-sdk-30.0-' + host)
        subprocess.run([str(staged / 'bin/clang'), '--version'], check=True)
        (staged / '.tizi-sdk').write_text('30.0-' + host)
        if target.exists():
            for p in target.iterdir():
                p.unlink()  # checked above: only broken links
            target.rmdir()
        os.replace(staged, target)
    print('Installed:', target)

if __name__ == '__main__':
    main()
