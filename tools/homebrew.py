"""Generate a source archive and Homebrew tap formula without installing or publishing."""
import argparse
import gzip
import hashlib
from pathlib import Path
import re
import tarfile


ROOT = Path(__file__).resolve().parents[1]
SOURCES = (
    "CMakeLists.txt", "LICENSE", "README.md", "RELEASING.md",
    "src/*.cpp", "src/*.hpp", "src/*.inc", "docs/*.png", "docs/*.md", "docs/releases/*.md",
    "tests/*.cpp", "tests/*.exp", "tests/*.sh", "tests/*.py",
    "tools/*.cpp", "tools/*.sh", "tools/*.py",
)


def pack(archive, version):
    # Use the working tree, including uncommitted sources. Keep host metadata out
    # of the archive so rebuilding the same sources produces the same checksum.
    files = sorted(path for pattern in SOURCES for path in ROOT.glob(pattern))
    with gzip.GzipFile(str(archive), "wb", mtime=0) as compressed:
        with tarfile.open(mode="w", fileobj=compressed) as tar:
            for path in files:
                if not path.is_file() or path.resolve() != path:
                    raise ValueError(f"Expected a regular source file at {path}")
                entry = tarfile.TarInfo(f"ringlet-{version}/{path.relative_to(ROOT)}")
                entry.mode = 0o755 if path.suffix == ".sh" else 0o644
                entry.size = path.stat().st_size
                with path.open("rb") as stream:
                    tar.addfile(entry, stream)
    return hashlib.sha256(archive.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--github", metavar="OWNER/REPO", help="target a GitHub release asset")
    parser.add_argument("--tag", help="require the release tag matching CMake's project version")
    args = parser.parse_args()
    cmake = (ROOT / "CMakeLists.txt").read_text()
    match = re.search(r"project\(Ringlet VERSION (\d+\.\d+\.\d+)\b", cmake)
    if not match:
        parser.error("Missing Ringlet version in CMakeLists.txt")
    version = match[1]
    if args.github is not None or args.tag is not None:
        if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9-]*/[A-Za-z0-9_][A-Za-z0-9_.-]*", args.github or ""):
            parser.error("Provide --github OWNER/REPO and --tag together")
        if args.tag != f"v{version}":
            parser.error(f"The release tag must be v{version}")
    output = ROOT / ("build-homebrew-release" if args.github else "build-homebrew")
    formula = output / "Formula/ringlet.rb"
    formula.parent.mkdir(parents=True, exist_ok=True)
    archive = output / f"ringlet-{version}-source.tar.gz"
    homepage = (ROOT / "README.md").as_uri()
    url = archive.as_uri()
    if args.github:
        homepage = f"https://github.com/{args.github}"
        url = f"{homepage}/releases/download/{args.tag}/{archive.name}"

    checksum = pack(archive, version)
    formula.write_text(f'''class Ringlet < Formula
  desc "Read-only disk usage analyzer for the terminal"
  homepage "{homepage}"
  url "{url}"
  version "{version}"
  sha256 "{checksum}"
  license "MIT"

  depends_on "cmake" => :build

  on_linux do
    depends_on "pkgconf" => :build
    depends_on "cairo"
  end

  def install
    system "cmake", "-S", ".", "-B", "build", "-DBUILD_TESTING=OFF", *std_cmake_args
    system "cmake", "--build", "build"
    system "cmake", "--install", "build"
  end

  test do
    assert_equal "ringlet #{{version}}", shell_output("#{{bin}}/ringlet --version").strip
    (testpath/"fixture").mkpath
    (testpath/"fixture/note.txt").write "ringlet"
    report = JSON.parse(shell_output("#{{bin}}/ringlet --json --apparent fixture"))
    assert_equal 1, report.fetch("files")
    assert_equal 7, report.fetch("bytes")
  end
end
''')
    print(archive.relative_to(ROOT))
    print(formula.relative_to(ROOT))


if __name__ == "__main__":
    main()
