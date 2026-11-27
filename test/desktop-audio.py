"""Exercise SDL playback with short PCM WAVs on the build host."""

import subprocess
import sys
import tempfile
import wave
from pathlib import Path


def main():
    with tempfile.TemporaryDirectory() as directory:
        # Check each source format on its own so one clip cannot mask a failed load.
        for filename, sample in (("bkg_intro.wav", b"\x10\x20"), ("act_pickup.wav", b"\xa0")):
            root = Path(directory) / Path(filename).stem
            audio = root / "assets" / "audio"
            audio.mkdir(parents=True)
            with wave.open(str(audio / filename), "wb") as clip:
                clip.setparams((1, len(sample), 22050, 0, "NONE", "not compressed"))
                clip.writeframes(sample * 64)
            subprocess.run([sys.argv[1], str(root)], check=True, timeout=10)


if __name__ == "__main__":
    main()
