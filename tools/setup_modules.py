"""Compatibility entry point. New builds can run xrobot setup directly."""

from pathlib import Path
import subprocess


if __name__ == "__main__":
    subprocess.run(
        ["xrobot", "setup", "--frozen"],
        cwd=Path(__file__).resolve().parents[1],
        check=True,
    )
