"""Immutable MCP source routing only: never compile, mutate Main or write cache work."""
from pathlib import Path
import errno
import hashlib
import json
import os
import stat
import tempfile

EXCLUDE = {'mcp_owned', '__pycache__'}
AREAS = {'experimental', 'host'}
MANIFEST = 'source-origin-manifest.json'


def _sha(raw):
    return hashlib.sha256(raw).hexdigest()


def _scan(source):
    found = {}
    for area in sorted(AREAS):
        start = source / area
        if start.is_symlink() or (start.exists() and not start.is_dir()):
            raise ValueError('source directory alias: ' + str(start))
        for folder, dirs, files in os.walk(start):
            dirs[:] = sorted(set(dirs) - EXCLUDE)
            for name in dirs + sorted(files):
                path = Path(folder) / name
                mode = path.lstat().st_mode
                if stat.S_ISLNK(mode) or not (stat.S_ISREG(mode) or stat.S_ISDIR(mode)):
                    raise ValueError('source must be regular file/directory: ' + str(path))
                if stat.S_ISREG(mode):
                    found[str(path.relative_to(source))] = (path, path.read_bytes(), stat.S_IMODE(mode))
    return found


def _verify(adapter, raw, files, links):
    if adapter.is_symlink() or not adapter.is_dir():
        raise ValueError('MCP source cache root alias/missing')
    expected = {MANIFEST, 'experimental', 'host', 'work', *files, *links}
    for name in list(expected):
        expected.update(str(p) for p in Path(name).parents if str(p) != '.')
    actual = {str(p.relative_to(adapter)): p for p in adapter.rglob('*')}
    if set(actual) != expected:
        raise ValueError('MCP source cache inventory tampered')
    for name, path in actual.items():
        if name in links:
            if not path.is_symlink() or os.readlink(path) != links[name]:
                raise ValueError('MCP source cache work link tampered')
            continue
        mode = path.lstat().st_mode
        if name == MANIFEST or name in files:
            wanted = raw if name == MANIFEST else files[name][1]
            permissions = 0o444 if name == MANIFEST else files[name][2] & ~0o222
            if not stat.S_ISREG(mode) or stat.S_IMODE(mode) != permissions or path.read_bytes() != wanted:
                raise ValueError('MCP source cache bytes/mode tampered: ' + name)
        elif not stat.S_ISDIR(mode) or stat.S_IMODE(mode) != 0o555:
            raise ValueError('MCP source cache directory tampered: ' + name)


def prepare_adapter(root, default_adapter, variant_dir) -> Path:
    """Overlay changed experimental/host files, then freeze a full private copy."""
    base, variant = Path(default_adapter).resolve(), Path(variant_dir).resolve()
    if not all((base / area).is_dir() for area in AREAS) or not variant.is_dir():
        raise ValueError('adapter/variant directories missing')
    if any(p.name not in AREAS | EXCLUDE for p in variant.iterdir()):
        raise ValueError('variant must mirror experimental/host only')
    original = _scan(base)
    files = {**original, **_scan(variant)}
    rows = {}
    for name, (origin, data, mode) in sorted(files.items()):
        prior = original.get(name)
        rows[name] = {'main_path': str(base / name), 'main_sha256': _sha(prior[1]) if prior else None,
                      'main_mode': prior[2] if prior else None, 'origin_path': str(origin),
                      'sha256': _sha(data), 'mode': mode}
    links = {'work/' + n: str(base / 'work' / n) for n in ('rpcs3', 'scheduler')}
    raw = (json.dumps({'schema': 1, 'files': rows, 'work': links}, sort_keys=True,
                      separators=(',', ':')) + '\n').encode()
    cache = Path(root).resolve() / 'build/native-mcp-sources'
    if cache.is_symlink() or cache.parent.is_symlink():
        raise ValueError('MCP source cache parent alias')
    home = cache / _sha(raw)
    adapter = home / 'adapters/rpcs3'
    if home.is_symlink():
        raise ValueError('MCP source cache address alias')
    if not home.exists():
        cache.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix='.prepare-', dir=cache) as temporary:
            staging = Path(temporary)
            selected = staging / 'adapters/rpcs3'
            for area in AREAS | {'work'}:
                (selected / area).mkdir(parents=True, exist_ok=True)
            for name, (_, data, mode) in files.items():
                target = selected / name
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(data)
                target.chmod(mode & ~0o222)
            (selected / MANIFEST).write_bytes(raw)
            (selected / MANIFEST).chmod(0o444)
            for name, target in links.items():
                (selected / name).symlink_to(target, target_is_directory=True)
            for directory in sorted(staging.rglob('*'), reverse=True):
                if not directory.is_symlink() and directory.is_dir():
                    directory.chmod(0o555)
            staging.chmod(0o555)
            try:
                os.rename(staging, home)  # Publish only the complete immutable tree.
            except OSError as error:
                if error.errno not in (errno.EEXIST, errno.ENOTEMPTY):
                    raise
    if (home.is_symlink() or set(home.iterdir()) != {home / 'adapters'} or
            (home / 'adapters').is_symlink() or set((home / 'adapters').iterdir()) != {adapter}):
        raise ValueError('MCP source cache address layout tampered')
    if any(stat.S_IMODE(path.stat().st_mode) != 0o555 for path in (home, adapter.parent, adapter)):
        raise ValueError('MCP source cache outer directory mode tampered')
    _verify(adapter, raw, files, links)
    return adapter


def remap_nousb_plan(plan, base_adapter, selected_adapter):
    """Copy/remap path values, refreshing selected file bytes; keep frozen identities."""
    base, selected = str(Path(base_adapter)), str(Path(selected_adapter))
    def visit(value):
        if isinstance(value, dict):
            return {key: visit(item) for key, item in value.items()}
        if isinstance(value, list):
            return [visit(item) for item in value]
        if isinstance(value, str) and (value == base or value.startswith(base + '/')):
            return selected + value[len(base):]
        return value
    result = visit(plan)
    records = result.get('files', {})
    for record in records.values() if isinstance(records, dict) else records:
        record['sha256'] = _sha(Path(record['path']).read_bytes())
    return result
