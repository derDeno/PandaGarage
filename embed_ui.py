"""Stage the WebUI for PandaCore and retain PandaGarage cache and recovery metadata."""
import gzip
import hashlib
from pathlib import Path
import re
import zlib

TYPES = {".html": "text/html; charset=utf-8", ".css": "text/css",
         ".js": "application/javascript", ".json": "application/json",
         ".svg": "image/svg+xml"}


def assets(root):
    for path in sorted(root.rglob("*"), key=lambda p: p.as_posix()):
        if path.is_dir() or path == root / "version.txt":
            continue
        url = "/" + path.relative_to(root).as_posix()
        if (path.is_symlink() or not path.resolve().is_relative_to(root.resolve())
                or path.suffix not in TYPES or not re.fullmatch(r"/[a-zA-Z0-9_./-]+", url)):
            raise ValueError(f"Unexpected WebUI file {path}")
        source = path.read_text(encoding="utf-8").encode("utf-8")
        if not source:
            raise ValueError(f"Empty WebUI file {path}")
        yield url, TYPES[path.suffix], gzip.compress(source, compresslevel=9, mtime=0)


def generate(root, out, web):
    files = list(assets(root))
    payload = b"".join(data for _, _, data in files)
    if not payload:
        raise ValueError("Missing WebUI assets")
    # One content revision invalidates every cached dependency, including on rollback.
    revision = hashlib.sha256(payload).hexdigest()[:24]
    rows = ["static constexpr Asset assets[] = {"]
    for index, (url, _, data) in enumerate(files):
        target = web / url[1:]
        content = gzip.decompress(data)
        target.parent.mkdir(parents=True, exist_ok=True)
        if not target.is_file() or target.read_bytes() != content:
            target.write_bytes(content)
        tag = f'\\"{revision}-{index}\\"'
        rows.append(f'{{"{url}", "{tag}", {len(data)}}},')
    manifest = web / "assets.txt"
    names = "".join(url[1:] + "\n" for url, _, _ in files)
    if not manifest.is_file() or manifest.read_text(encoding="utf-8") != names:
        manifest.write_text(names, encoding="utf-8", newline="\n")
    rows.extend(["};", f"static constexpr uint32_t checksum = {zlib.crc32(payload)}u;", ""])
    output = "\n".join(rows)
    out.mkdir(exist_ok=True, parents=True)
    header = out / "webui_assets.h"
    if not header.exists() or header.read_text(encoding="utf-8") != output:
        header.write_text(output, encoding="utf-8", newline="\n")
    print(f"Embedded WebUI: {len(files)} assets, {len(payload)} bytes")


if "Import" in globals():
    Import("env")
    generate(Path(env.subst("$PROJECT_DATA_DIR")), Path(env.subst("$BUILD_DIR")),
             Path(env.subst("$PROJECT_DIR")) / "web")
