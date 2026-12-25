#!/usr/bin/env python3
"""Build an Auro-compatible .keg package and .ikeg descriptor for UCS pkgman.

Usage:
    mkpkg.py <package_dir> --out-dir <dir> [options]

The package directory must contain a `keg-name.txt` file with the package
name. All files under the directory are stored in the ZIP archive with
ZIP_STORED (uncompressed), which is the format the native UCS pkgman reader
currently supports. The descriptor's checksum is the SHA-256 of the archive.
"""
import argparse
import hashlib
import json
import re
import sys
import zipfile
from pathlib import Path

VALID_NAME = re.compile(r"^[a-z0-9._-]+$")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("package_dir", help="package source directory")
    parser.add_argument("--out-dir", required=True, help="output directory")
    parser.add_argument("--version", default="1.0")
    parser.add_argument("--author", default="OpenSoft Foundation")
    parser.add_argument("--description", default=None)
    parser.add_argument("--url", default=None,
                        help="download-url in the descriptor (default: /<name>.keg)")
    parser.add_argument("--deps", nargs="*", default=[],
                        help="package dependencies for the descriptor")
    args = parser.parse_args()

    src = Path(args.package_dir)
    name_file = src / "keg-name.txt"
    if not name_file.is_file():
        sys.exit(f"mkpkg: missing {name_file}")
    name = name_file.read_text(encoding="utf-8").strip()
    if not VALID_NAME.match(name) or name in (".", ".."):
        sys.exit(f"mkpkg: invalid package name: {name!r}")

    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    keg_path = out_dir / f"{name}.keg"

    with zipfile.ZipFile(keg_path, "w", compression=zipfile.ZIP_STORED) as zf:
        for path in sorted(p for p in src.rglob("*") if p.is_file()):
            arcname = path.relative_to(src).as_posix()
            info = zipfile.ZipInfo(arcname, date_time=(1980, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_STORED
            # Auro treats package-root files (other than keg-name.txt) as
            # executables installed into the bin directory.
            is_executable = "/" not in arcname and arcname != "keg-name.txt"
            mode = 0o100755 if is_executable else 0o100644
            info.external_attr = mode << 16
            zf.writestr(info, path.read_bytes())

    digest = hashlib.sha256(keg_path.read_bytes()).hexdigest()
    url = args.url or f"/{name}.keg"
    description = args.description or f"UCS package {name}"
    descriptor = {
        "name": name,
        "version": args.version,
        "author": args.author,
        "description": description,
        "download-url": url,
        "checksum": digest,
        "deps": list(args.deps),
    }
    ikeg_path = out_dir / f"{name}.ikeg"
    ikeg_path.write_text(json.dumps(descriptor, indent=2) + "\n",
                         encoding="utf-8")
    print(f"mkpkg: wrote {keg_path} ({keg_path.stat().st_size} bytes, "
          f"sha256 {digest})")
    print(f"mkpkg: wrote {ikeg_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
