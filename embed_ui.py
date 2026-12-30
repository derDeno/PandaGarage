"""Stage the WebUI for PandaCore and retain PandaGarage cache and recovery metadata."""
import gzip
import hashlib
from pathlib import Path
import re
import zlib

TYPES = {".html": "text/html; charset=utf-8", ".css": "text/css",
         ".js": "application/javascript", ".json": "application/json",
         ".svg": "image/svg+xml"}


SHARED = ("shared/i18n.js", "shared/release-notes.js", "shared/ota.js", "shared/ota.css")


def shared_assets(project):
    web = project / "managed_components/derdeno__pandacore/web"
    for name in SHARED:
        yield "/" + name, TYPES[Path(name).suffix], gzip.compress((web / name).read_bytes(), compresslevel=9, mtime=0)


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


def stage(root, web):
    files = list(assets(root))
    for url, _, data in files:
        target = web / url[1:]
        content = gzip.decompress(data)
        target.parent.mkdir(parents=True, exist_ok=True)
        if not target.is_file() or target.read_bytes() != content:
            target.write_bytes(content)
    manifest = web / "assets.txt"
    names = "".join(url[1:] + "\n" for url, _, _ in files)
    names += "".join("@" + name + "\n" for name in SHARED)
    if not manifest.is_file() or manifest.read_text(encoding="utf-8") != names:
        manifest.write_text(names, encoding="utf-8", newline="\n")


def metadata(root, out, project):
    files = [*assets(root), *shared_assets(project)]
    payload = b"".join(data for _, _, data in files)
    if not payload:
        raise ValueError("Missing WebUI assets")
    # One content revision invalidates every cached dependency, including on rollback.
    revision = hashlib.sha256(payload).hexdigest()[:24]
    rows = ["static constexpr Asset assets[] = {"]
    for index, (url, _, data) in enumerate(files):
        tag = f'\\"{revision}-{index}\\"'
        rows.append(f'{{"{url}", "{tag}", {len(data)}}},')
    rows.extend(["};", f"static constexpr uint32_t checksum = {zlib.crc32(payload)}u;", ""])
    output = "\n".join(rows)
    out.mkdir(exist_ok=True, parents=True)
    header = out / "webui_assets.h"
    if not header.exists() or header.read_text(encoding="utf-8") != output:
        header.write_text(output, encoding="utf-8", newline="\n")
    print(f"Embedded WebUI: {len(files)} assets, {len(payload)} bytes")


if "Import" in globals():
    Import("env")
    project = Path(env.subst("$PROJECT_DIR"))
    root = Path(env.subst("$PROJECT_DATA_DIR"))
    # The component is downloaded during CMake configuration on clean builds.
    if env.get("PG_WEB_STAGED"):
        metadata(root, Path(env.subst("$BUILD_DIR")), project)
    else:
        stage(root, project / "web")
        env["PG_WEB_STAGED"] = True
