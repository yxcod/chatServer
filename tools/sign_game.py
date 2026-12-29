"""Sign a version directory offline. Only the .pub is embedded in the two apps."""
import json, hashlib, subprocess, sys
from pathlib import Path

def sign(root, key):
    meta = json.loads((root / "manifest.json").read_text(encoding="utf8"))
    assert meta["game"] == root.parent.name
    files = []
    for path in sorted(root.iterdir()):
        if path.name in ("manifest.json", "manifest.sig", ".DS_Store"):
            continue
        if path.is_symlink() or path.suffix not in (".png", ".look") or not path.is_file():
            raise ValueError(path)
        raw = path.read_bytes()
        files.append(dict(name=path.name, bytes=len(raw), hash=hashlib.sha256(raw).hexdigest()))
    meta["files"] = files
    body = json.dumps(meta, ensure_ascii=False, separators=(",", ":")).encode()
    signature = subprocess.check_output(["openssl", "dgst", "-sha256", "-sign", str(key)], input=body)
    (root / "manifest.json").write_bytes(body)
    (root / "manifest.sig").write_bytes(signature.hex().encode())

if __name__ == "__main__":
    sign(Path(sys.argv[1]).resolve(), Path.home()/".quanxin-release"/"game-ops-v1.pem")
