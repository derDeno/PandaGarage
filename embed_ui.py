"""Generate flash-resident, byte-identical HTTP responses before compilation."""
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


def generate(root, out):
    files = list(assets(root))
    payload = b"".join(data for _, _, data in files)
    if not payload:
        raise ValueError("Missing WebUI assets")
    # One content revision invalidates every cached dependency, including on rollback.
    revision = hashlib.sha256(payload).hexdigest()[:24]
    rows = ["alignas(4) static constexpr unsigned char payload[] = {"]
    for start in range(0, len(payload), 24):
        rows.append(",".join(str(v) for v in payload[start:start+24]) + ",")
    rows.extend(["};", "static constexpr Asset assets[] = {"])
    offset = 0
    for index, (url, mime, data) in enumerate(files):
        tag = f'\\"{revision}-{index}\\"'
        rows.append(f'{{"{url}", "{mime}", "{tag}", {offset}, {len(data)}}},')
        offset += len(data)
    rows.extend(["};", f"static constexpr uint32_t checksum = {zlib.crc32(payload)}u;", ""])
    output = "\n".join(rows)
    out.mkdir(exist_ok=True, parents=True)
    header = out / "webui_assets.h"
    if not header.exists() or header.read_text(encoding="utf-8") != output:
        header.write_text(output, encoding="utf-8", newline="\n")
    print(f"Embedded WebUI: {len(files)} assets, {len(payload)} bytes")


if "Import" in globals():
    Import("env")
    generate(Path(env.subst("$PROJECT_DATA_DIR")), Path(env.subst("$BUILD_DIR")))
