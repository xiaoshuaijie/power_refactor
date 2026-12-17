"""Prepare the pinned INA228 driver before XRobot validates every board config."""

from pathlib import Path
import subprocess

import yaml


ROOT = Path(__file__).resolve().parents[1]
DRIVER = ROOT / "Modules/xrobot-org/INA228"
PATCH = ROOT / "tools/ina228-adc.patch"


def main():
    lock = yaml.safe_load((ROOT / "xrobot.lock").read_text(encoding="utf-8"))
    pin = lock["modules"]["xrobot-org/INA228"]
    if not DRIVER.exists():
        DRIVER.parent.mkdir(parents=True, exist_ok=True)
        subprocess.run(
            ["git", "clone", "--no-checkout", "-c", "core.autocrlf=false",
             "--", pin["repo"], str(DRIVER)], check=True
        )
        subprocess.run(["git", "checkout", "--detach", pin["commit"]], cwd=DRIVER, check=True)

    # Never reset an existing checkout or overwrite a developer's driver edits.
    if not (DRIVER / ".git").exists():
        raise SystemExit(f"Expected a Git checkout at {DRIVER}")
    head = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=DRIVER, text=True).strip()
    if head != pin["commit"]:
        raise SystemExit(f"INA228 is at {head}, expected {pin['commit']}. Check local changes first.")
    reverse = subprocess.run(
        ["git", "apply", "--reverse", "--check", str(PATCH)], cwd=DRIVER, stderr=subprocess.PIPE
    )
    if reverse.returncode:
        subprocess.run(["git", "diff", "--quiet", "HEAD", "--", "INA228.hpp"], cwd=DRIVER, check=True)
        subprocess.run(["git", "apply", str(PATCH)], cwd=DRIVER, check=True)

    subprocess.run(
        ["xrobot", "setup", "--frozen", "--context-ref", "refs/heads/master"],
        cwd=ROOT, check=True
    )


if __name__ == "__main__":
    main()
