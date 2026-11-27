#!/usr/bin/env python3
"""Install the desktop WAV files from a local SPEAK v27 archive."""

import argparse
import hashlib
import shutil
import zipfile
from pathlib import Path

SHA256 = "93b480e8c915b5b3a1e2eff2a8005b3d7ec5a95d7fe1992d34f2d97066116e00"
CLIPS = ("bkg_intro.wav", "act_pickup.wav")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument(
        "data_directory", nargs="?", type=Path,
        help="directory containing assets (auto-detected in the desktop ZIP/tarball)",
    )
    args = parser.parse_args()

    root = Path(__file__).resolve().parent
    data_directory = args.data_directory
    if data_directory is None:
        data_directory = root if (root / "assets").is_dir() else root / "bin"
    if not (data_directory / "assets").is_dir():
        parser.error(f"{data_directory} does not contain an assets directory")

    with args.archive.open("rb") as archive:
        digest = hashlib.sha256()
        for chunk in iter(lambda: archive.read(1024 * 1024), b""):
            digest.update(chunk)
        if digest.hexdigest() != SHA256:
            parser.error("archive SHA-256 does not match SPEAK v27")
        archive.seek(0)
        with zipfile.ZipFile(archive) as upstream:
            destination = data_directory / "assets" / "audio"
            destination.mkdir(exist_ok=True)
            for clip in CLIPS:
                with upstream.open(f"Brogue174-SPEAKv27/audio/{clip}") as source:
                    with (destination / clip).open("wb") as target:
                        shutil.copyfileobj(source, target)

    print(f"Installed Brogue audio to {destination}")


if __name__ == "__main__":
    main()
