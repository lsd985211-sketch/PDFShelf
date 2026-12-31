"""Extract pinned Windows x64 dependencies from PyPI without installing Python packages."""
from hashlib import sha256
from io import BytesIO
from pathlib import Path
from urllib.request import urlopen
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]


def wheel(url, digest):
    print("Downloading", url.rsplit("/", 1)[1], flush=True)
    with urlopen(url, timeout=90) as response:
        data = response.read()
    if sha256(data).hexdigest() != digest:
        raise ValueError(f"Unexpected SHA-256 for {url}")
    return ZipFile(BytesIO(data))


def extract(archive, name, target):
    path = ROOT / target
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(archive.read(name))


def subtree(archive, prefix, target):
    members = [n for n in archive.namelist() if n.startswith(prefix) and not n.endswith("/")]
    if not members:
        raise ValueError(f"Missing {prefix}")
    for name in members:
        extract(archive, name, Path(target) / name.removeprefix(prefix))


if __name__ == "__main__":
    with wheel(
        "https://files.pythonhosted.org/packages/2e/5d/1a03f53eb0449900469335fcfc742ca28e3ba159b7d650e0921d50b8b308/pymupdf-1.28.0-cp310-abi3-win_amd64.whl",
        "e01e90fd86abfeb37ceb921eddb951f988a11d45ff6ce6b7664f2039849068ec",
    ) as mu:
        subtree(mu, "pymupdf/mupdf-devel/include/mupdf/", "third_party/mupdf/include/mupdf")
        extract(mu, "pymupdf/mupdfcpp64.dll", "third_party/bin/mupdfcpp64.dll")
        extract(mu, "pymupdf-1.28.0.dist-info/COPYING", "third_party/licenses/MuPDF-COPYING.txt")
    with wheel(
        "https://files.pythonhosted.org/packages/27/50/73023b28115d518e2e6a5b8f55e597bc6f64302bedc0fb80abb90fbe2e1c/pypdfium2-5.16.1-py3-none-win_amd64.whl",
        "90e3484ee3eec10daddf2d1509e7d7bd06e845437b76941e870720633df13391",
    ) as pdfium:
        extract(pdfium, "pypdfium2_raw/pdfium.dll", "deps/pdfium.dll")
        subtree(pdfium, "pypdfium2-5.16.1.dist-info/licenses/BUILD_LICENSES/", "deps/pdfium-notices")
    print("Ready.")
