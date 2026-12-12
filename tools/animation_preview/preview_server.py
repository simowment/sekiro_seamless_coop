"""Serve the extracted Sekiro animation catalog on loopback only."""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import webbrowser
from dataclasses import dataclass
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path, PurePosixPath
from urllib.parse import urlsplit

APP = Path(__file__).resolve().parent
REPO = APP.parents[1]
DEV_TOOLS = REPO / '.cache' / 'dev-tools'
ANIMATIONS = REPO / '.cache' / 'animations'
CLIP_NAME = re.compile(r'a\d+_\d+\.hkx', re.IGNORECASE)
LABELS = {'a050_300000': 'Sword thrust', 'a102_316000': 'Ichimonji'}
BANANA_FILES = ('M_MED_BananaAgent.uemodel', 'M_MED_BananaAgent_FaceAcc.uemodel',
                'T_Banana_Agent_Brown_Body_D.png', 'T_M_MED_Banana_Agent_Head_D.png')


@dataclass(frozen=True)
class Clip:
    name: str
    character: str
    binder: Path
    skeleton: Path
    skeleton_binder: Path
    path: Path

    def public(self, index: int) -> dict:
        return {'id': index, 'name': self.name, 'character': self.character,
                'bundle': self.binder.name, 'label': LABELS.get(self.name, '') if self.character == 'c0000' else ''}


def catalog(library: Path) -> list[Clip]:
    bundle_root = library / 'bundles'
    if not bundle_root.is_dir():
        raise ValueError(f'No bundles/ folder in {library}. Run tools/sekiro_extract_animations.ps1 first.')
    clips = []
    bundles = {}
    for directory in sorted(bundle_root.iterdir(), key=lambda item: item.name.lower()):
        match = re.fullmatch(r'(c\d{4})(?:_[a-z0-9]+)*\.anibnd(?:\.dcx)?', directory.name, re.I)
        if not match or not directory.is_dir() or directory.is_symlink():
            continue
        files = {path.name.lower(): path for path in directory.iterdir() if path.is_file() and not path.is_symlink()}
        binder = files.get(directory.name.lower())
        if binder is not None:
            bundles[directory.name.lower()] = (match[1].lower(), binder, files)
    for character, binder, files in bundles.values():
        base = bundles.get(f'{character}.anibnd.dcx') or bundles.get(f'{character}.anibnd')
        skeleton, skeleton_binder = files.get('skeleton.hkx'), binder
        if skeleton is None and base:
            skeleton, skeleton_binder = base[2].get('skeleton.hkx'), base[1]
        if skeleton is None:
            continue
        for name, path in sorted(files.items()):
            if CLIP_NAME.fullmatch(name):
                clips.append(Clip(path.stem.lower(), character, binder, skeleton, skeleton_binder, path))
    return clips


def find_pwsh() -> Path:
    executable = shutil.which('pwsh')
    if executable:
        return Path(executable)
    if os.name == 'nt':
        for folder in ('ProgramW6432', 'ProgramFiles'):
            if folder in os.environ:
                candidate = Path(os.environ[folder]) / 'PowerShell' / '7' / 'pwsh.exe'
                if candidate.is_file():
                    return candidate

        # A normal terminal doesn't inherit Codex's PATH. Ask Windows for the
        # registered runtime instead of depending on a versioned WindowsApps path.
        shell = Path(os.environ['SystemRoot']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'
        if shell.is_file():
            query = ("[Console]::OutputEncoding = [Text.Encoding]::UTF8; "
                     "Get-AppxPackage -Name 'OpenAI.CodexPrimaryRuntime.*' | "
                     "Where-Object PublisherId -eq '3k8sg7r9htsxt' | "
                     "Sort-Object Version -Descending | Select-Object -ExpandProperty InstallLocation")
            try:
                result = subprocess.run([shell, '-NoProfile', '-NonInteractive', '-Command', query],
                                        capture_output=True, encoding='utf-8', errors='replace',
                                        timeout=10, creationflags=subprocess.CREATE_NO_WINDOW)
            except subprocess.TimeoutExpired as exc:
                raise ValueError('PowerShell lookup timed out. Add PowerShell 7.2+ to PATH.') from exc
            for location in result.stdout.splitlines():
                root = Path(location)
                candidate = root / 'dependencies/native/powershell/pwsh.exe'
                if root.is_absolute() and candidate.is_file():
                    return candidate
    raise ValueError('PowerShell 7.2+ is required. Install Microsoft.PowerShell or add pwsh to PATH, '
                     'then reopen the terminal. Windows PowerShell 5.1 cannot decode HKX files.')


class Preview:
    def __init__(self, args: argparse.Namespace, scratch: Path):
        self.args = args
        self.clips = catalog(args.library)
        self.scratch = scratch
        self.run_lock = threading.Lock()
        self.pwsh = find_pwsh()
        self.banana_ready = (all((args.model_dir / name).is_file() for name in BANANA_FILES)
                             and (args.ueformat / 'io_scene_ueformat' / '__init__.py').is_file())
        for name in ('SoulsFormats.dll', 'Havoc.dll', 'SoulsAssetPipeline.dll'):
            if not (args.studio_dir / name).is_file():
                raise ValueError(f'{name} is missing. Point --studio-dir at the DS Anim Studio release folder.')
        if not (args.game_dir / 'oo2core_6_win64.dll').is_file():
            raise ValueError('Point --game-dir at the installed Sekiro folder containing oo2core_6_win64.dll.')

    def run(self, argv: list[str | Path], env=None) -> None:
        launch = {'creationflags': subprocess.CREATE_NO_WINDOW} if os.name == 'nt' else {}
        result = subprocess.run(list(map(str, argv)), env=env, capture_output=True, text=True,
                                encoding='utf-8', errors='replace', timeout=180, **launch)
        if result.returncode:
            detail = (result.stderr or result.stdout).strip().splitlines()[-8:]
            raise ValueError('Preview conversion failed. ' + ' '.join(detail)[-1600:])

    def get(self, index: int, mode: str) -> Path:
        if not 0 <= index < len(self.clips):
            raise KeyError('Unknown clip.')
        clip = self.clips[index]
        if mode == 'banana' and (not self.banana_ready or clip.character != 'c0000' or clip.name not in LABELS):
            raise ValueError('Banana Agent mode requires its local model files and a supported Wolf clip.')
        if mode not in ('skeleton', 'banana'):
            raise KeyError('Unknown preview mode.')
        pose = self.scratch / f'{index}.json'
        model = self.scratch / f'{index}.glb'
        with self.run_lock:
            if not pose.is_file():
                incomplete = pose.with_suffix('.tmp')
                self.run([self.pwsh, '-NoProfile', '-File', APP / 'decode_hkx.ps1', '-Studio', self.args.studio_dir,
                          '-Game', self.args.game_dir, '-Skeleton', clip.skeleton, '-Clip', clip.path,
                          '-Binder', clip.binder, '-SkeletonBinder', clip.skeleton_binder, '-Output', incomplete])
                incomplete.replace(pose)
            if mode == 'skeleton':
                return pose
            if not model.is_file():
                env = os.environ.copy()
                env['PYTHONPATH'] = os.pathsep.join(str(path) for path in
                    (self.args.blender_packages, self.args.ueformat, env.get('PYTHONPATH', '')) if path)
                incomplete = model.with_stem(f'{index}.part')
                self.run([sys.executable, APP / 'export_banana.py', pose, self.args.model_dir, incomplete], env)
                incomplete.replace(model)
            return model


class Server(ThreadingHTTPServer):
    def __init__(self, port: int, preview: Preview):
        self.preview = preview
        super().__init__(('127.0.0.1', port), Handler)
        self.url = f'http://127.0.0.1:{self.server_port}'


class Handler(BaseHTTPRequestHandler):
    server: Server

    def send_body(self, data: bytes, content_type: str, status=HTTPStatus.OK) -> None:
        try:
            self.send_response(status)
            self.send_header('Content-Type', content_type)
            self.send_header('Content-Length', str(len(data)))
            self.send_header('Cache-Control', 'no-store')
            self.send_header('X-Content-Type-Options', 'nosniff')
            self.send_header('Cross-Origin-Resource-Policy', 'same-origin')
            self.send_header('Content-Security-Policy', "default-src 'self'; script-src 'self' 'unsafe-inline'; "
                             "connect-src 'self' blob:; img-src 'self' blob:; style-src 'self'; frame-ancestors 'none'")
            self.end_headers()
            self.wfile.write(data)
        except ConnectionError:
            pass

    def send_json(self, value, status=HTTPStatus.OK) -> None:
        self.send_body(json.dumps(value).encode(), 'application/json', status)

    def do_GET(self) -> None:
        if f"http://{self.headers.get('Host')}" != self.server.url:
            self.send_json({'error': 'Use the loopback address printed by the launcher.'}, HTTPStatus.FORBIDDEN)
            return
        path = urlsplit(self.path).path
        preview = self.server.preview
        if path == '/api/library':
            self.send_json({'clips': [clip.public(index) for index, clip in enumerate(preview.clips)],
                            'banana': preview.banana_ready})
            return
        match = re.fullmatch(r'/api/clip/(\d{1,8})/(skeleton|banana)', path)
        if match:
            try:
                asset = preview.get(int(match[1]), match[2])
                kind = 'model/gltf-binary' if asset.suffix == '.glb' else 'application/json'
                self.send_body(asset.read_bytes(), kind)
            except KeyError as exc:
                self.send_json({'error': exc.args[0]}, HTTPStatus.NOT_FOUND)
            except (OSError, ValueError, subprocess.TimeoutExpired) as exc:
                self.send_json({'error': str(exc)}, HTTPStatus.UNPROCESSABLE_ENTITY)
            return
        if path.startswith('/three/'):
            relative = PurePosixPath(path[len('/three/'):])
            if relative.is_absolute() or '..' in relative.parts or '\\' in str(relative) or relative.suffix != '.js':
                self.send_json({'error': 'Not found.'}, HTTPStatus.NOT_FOUND)
                return
            asset = APP / 'node_modules' / 'three' / relative
            content_type = 'text/javascript'
        else:
            routes = {'/': ('index.html', 'text/html; charset=utf-8'),
                      '/preview.js': ('preview.js', 'text/javascript'), '/preview.css': ('preview.css', 'text/css')}
            if path not in routes:
                self.send_json({'error': 'Not found.'}, HTTPStatus.NOT_FOUND)
                return
            leaf, content_type = routes[path]
            asset = APP / 'static' / leaf
        try:
            self.send_body(asset.read_bytes(), content_type)
        except OSError:
            self.send_json({'error': 'Not found.'}, HTTPStatus.NOT_FOUND)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    default_library = ANIMATIONS / ('all' if (ANIMATIONS / 'all').is_dir() else 'c0000')
    parser.add_argument('--library', type=Path, default=default_library)
    parser.add_argument('--studio-dir', type=Path, default=DEV_TOOLS / 'dsanimstudio')
    parser.add_argument('--game-dir', type=Path, default=Path(os.environ.get('SEKIRO_GAME_DIR', 'C:/Program Files/Sekiro')))
    parser.add_argument('--model-dir', type=Path, default=Path.home() / 'Downloads' / 'skin')
    parser.add_argument('--ueformat', type=Path, default=DEV_TOOLS / 'ueformat-preview' / 'plugins' / 'blender')
    parser.add_argument('--blender-packages', type=Path, default=DEV_TOOLS / 'blender-python')
    parser.add_argument('--port', type=int, default=0)
    parser.add_argument('--no-open', action='store_true')
    args = parser.parse_args()
    for name, value in vars(args).items():
        if isinstance(value, Path):
            setattr(args, name, value.resolve())
    if not (APP / 'node_modules' / 'three' / 'build' / 'three.module.js').is_file():
        parser.exit(2, 'Run npm ci --prefix tools/animation_preview before starting the viewer.\n')
    with tempfile.TemporaryDirectory(prefix='sekiro-animation-preview-') as scratch:
        try:
            preview = Preview(args, Path(scratch))
            server = Server(args.port, preview)
        except (ValueError, OSError) as exc:
            parser.exit(2, f'{exc}\n')
        with server:
            print(f'{server.url} — {len(preview.clips)} animations. Ctrl+C stops the viewer.', flush=True)
            if not args.no_open:
                webbrowser.open(server.url)
            try:
                server.serve_forever()
            except KeyboardInterrupt:
                pass
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
