"""Offline package smoke test. No tap, Homebrew installation or Git checkout required."""
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile


ROOT = Path(__file__).resolve().parents[1]


def run(*args, **kwargs):
    subprocess.run(args, check=True, **kwargs)


def main():
    generator = [sys.executable, ROOT / "tools/homebrew.py"]
    run(*generator)
    output = ROOT / "build-homebrew"
    formula = output / "Formula/ringlet.rb"
    if shutil.which("ruby"):
        run("ruby", "-c", formula)
    text = formula.read_text()
    version = re.search(r'^  version "([^"]+)"$', text, re.MULTILINE)[1]
    archive = output / f"ringlet-{version}-source.tar.gz"
    digest = hashlib.sha256(archive.read_bytes()).hexdigest()
    assert f'url "{archive.as_uri()}"' in text
    assert f'sha256 "{digest}"' in text
    run(*generator)
    assert digest == hashlib.sha256(archive.read_bytes()).hexdigest()
    assert subprocess.run([*generator, "--tag", "invalid"], capture_output=True).returncode != 0
    with tempfile.TemporaryDirectory() as scratch:
        with tarfile.open(archive) as tar:
            for item in tar:
                name = Path(item.name)
                assert item.isfile() and name.parts[0] == f"ringlet-{version}"
                assert ".." not in name.parts and ".git" not in name.parts
                assert not any(p.startswith("build") for p in name.parts)
            tar.extractall(scratch)
        src = Path(scratch) / f"ringlet-{version}"
        build = Path(scratch) / "build"
        run("cmake", "-S", src, "-B", build, "-DBUILD_TESTING=OFF", "-DCMAKE_BUILD_TYPE=Release")
        run("cmake", "--build", build, "--parallel", "4")
        exe = build / "ringlet"
        assert subprocess.check_output([exe, "--version"], text=True).strip() == f"ringlet {version}"
        fixture = Path(scratch) / "fixture"
        fixture.mkdir()
        (fixture / "note.txt").write_text("ringlet")
        report = json.loads(subprocess.check_output([exe, "--json", "--apparent", fixture]))
        assert report["files"] == 1 and report["bytes"] == 7


if __name__ == "__main__":
    main()
