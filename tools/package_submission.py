#!/usr/bin/env python3
"""Package current project sources without local accounts, binaries or VM disks."""

import hashlib
from pathlib import Path
import shutil
import tarfile


def main():
    root = Path(__file__).resolve().parents[1]
    output = root / "dist"
    output.mkdir(exist_ok=True)
    files = [root / name for name in ("README.md", "README.vi.md", "Makefile", ".gitignore", ".gitattributes")]
    for name in ("src", "include", "tests", "scripts", "tools", "docs"):
        for path in sorted((root / name).rglob("*")):
            if path.is_file() and "__pycache__" not in path.parts and path.suffix != ".pyc":
                files.append(path)
    files.append(root / "data" / "server" / ".gitkeep")
    archive = output / "p2p-source.tar.gz"
    with tarfile.open(str(archive), "w:gz") as package:
        for path in files:
            relative = path.relative_to(root)
            info = package.gettarinfo(str(path), arcname="p2p-file-sharing/" + relative.as_posix())
            info.uid = info.gid = 0
            info.uname = info.gname = ""
            info.mode = 0o755 if path.suffix == ".sh" else 0o644
            with path.open("rb") as source:
                package.addfile(info, source)
    docs = output / "docs"
    docs.mkdir(exist_ok=True)
    documents = sorted(path for path in (root / "docs").iterdir() if path.is_file())
    for path in documents:
        shutil.copy2(str(path), str(docs / path.name))
    sums = []
    for path in [archive] + [docs / document.name for document in documents]:
        digest = hashlib.sha256(path.read_bytes()).hexdigest()
        sums.append(digest + "  " + path.relative_to(output).as_posix() + "\n")
    (output / "SHA256SUMS.txt").write_text("".join(sums), encoding="utf-8")
    print("Packaged %d files: %s" % (len(files), archive))
    print("VM disk and completed VM_CREDENTIALS.txt must be delivered separately.")


if __name__ == "__main__":
    main()
