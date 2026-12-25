"""Fetch the Android SDK agreement for the ROM-free builder."""
from pathlib import Path
import urllib.request


OUT = Path("build/recomp")


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    terms = OUT / "repository.xml"
    if not terms.exists():
        with urllib.request.urlopen("https://dl.google.com/android/repository/repository2-3.xml",
                                    timeout=60) as response:
            terms.write_bytes(response.read())


if __name__ == "__main__":
    main()
