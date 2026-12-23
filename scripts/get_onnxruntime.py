#!/usr/bin/env python3
"""Downloads ONNX Runtime for this computer into third_party/onnxruntime. Checksums are fixed here."""
import hashlib, io, pathlib, platform, shutil, sys, tarfile, urllib.request, zipfile

VERSION = "1.22.0"
FILES = {
    ("Windows", "x64"): ("win-x64", "zip", "174c616efc0271194488642a72f1a514e01487da4dfe84c49296d66e40ebe0da"),
    ("Windows", "arm64"): ("win-arm64", "zip", "7008f7ff82f8e7de563a22f2b590e08e706a1289eba606b93de2b56edfb1e04b"),
    ("Linux", "x64"): ("linux-x64", "tgz", "8344d55f93d5bc5021ce342db50f62079daf39aaafb5d311a451846228be49b3"),
    ("Linux", "arm64"): ("linux-aarch64", "tgz", "bb76395092d150b52c7092dc6b8f2fe4d80f0f3bf0416d2f269193e347e24702"),
    ("Darwin", "any"): ("osx-universal2", "tgz", "cfa6f6584d87555ed9f6e7e8a000d3947554d589efe3723b8bfa358cd263d03c"),
}
machine = {"amd64": "x64", "x86_64": "x64", "aarch64": "arm64"}.get(platform.machine().lower(), platform.machine().lower())
system = platform.system()
name, kind, digest = FILES[(system, "any" if system == "Darwin" else machine)]
url = f"https://github.com/microsoft/onnxruntime/releases/download/v{VERSION}/onnxruntime-{name}-{VERSION}.{kind}"
data = urllib.request.urlopen(url).read()
found = hashlib.sha256(data).hexdigest()
print(name, found)
if found != digest:
    sys.exit(f"checksum mismatch for {url}")
root = pathlib.Path(__file__).resolve().parent.parent / "third_party"
target, temp = root / "onnxruntime", root / "onnxruntime-unpack"
shutil.rmtree(target, ignore_errors=True); shutil.rmtree(temp, ignore_errors=True)
if kind == "zip":
    zipfile.ZipFile(io.BytesIO(data)).extractall(temp)
else:
    tarfile.open(fileobj=io.BytesIO(data)).extractall(temp, filter="data")
shutil.move(str(next(temp.iterdir())), target)
shutil.rmtree(temp)
