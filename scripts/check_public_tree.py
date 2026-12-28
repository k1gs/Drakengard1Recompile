"""Conservative tracked/index publication gate; not a substitute for diff review."""
from pathlib import PurePosixPath
import hashlib
import subprocess
import sys

ROOT_FILES = {"README.md", "LICENSE",
              ".gitignore", ".gitattributes"}
# Explicitly requested and visually reviewed progress images.
REVIEWED_IMAGES = {
    "assets/screenshots/chapter-i-approach.png":
        "93bbcf811af8bb45f07be3c3ea88e17810c8e283097db79573790c62f9ed65dc",
    "assets/screenshots/chapter-i-opening.png":
        "ac6b10d7124cb192169abd22dabbd3d6a63e115de71347bf9d207a9a1ea9f2c4",
    "assets/screenshots/chapter-i-battlefield.png":
        "16c309d389ab4bebe4e98d46404837f6a0c039c5805515ba8126479ceb04ce3c",
    "assets/screenshots/chapter-i-melee.png":
        "f224af2dd132bd439373110ed857869e97edf40d589a0d4b1975b19e63d16bd1",
    "assets/screenshots/radar-and-message.png":
        "bdd8a2d60faf8cf75e671e85fc91f608f97644574660faaa16bbb0d2c340d45f",
}
EXTENSIONS = {"scripts": {".py", ".java"}, "tests": {".py"},
              "native": {".cpp", ".h", ".cmake", ".txt"},
              ".github": {".yml", ".yaml", ".md"}}


def allowed_path(name):
    path = PurePosixPath(name)
    return name in ROOT_FILES or name in REVIEWED_IMAGES or (
        len(path.parts) > 1 and path.parts[0] in EXTENSIONS
        and path.suffix in EXTENSIONS[path.parts[0]])


def content_errors(name, data):
    if name in REVIEWED_IMAGES:
        if not data.startswith(b"\x89PNG\r\n\x1a\n") or hashlib.sha256(data).hexdigest() != REVIEWED_IMAGES[name]:
            return [f"Reviewed image content changed: {name}"]
        return []
    errors = []
    if len(data) > 256 * 1024 or b"\0" in data:
        errors.append(f"Oversized/binary file: {name}")
    try:
        data.decode("utf-8")
    except UnicodeDecodeError:
        errors.append(f"Not UTF-8 source: {name}")
    return errors


def main():
    paths = subprocess.check_output(["git", "ls-files", "-z"]).decode("utf-8").split("\0")
    if not any(paths):
        print("No tracked/index files to review; stage the intended source first.", file=sys.stderr)
        return 1
    errors = []
    for name in filter(None, paths):
        if not allowed_path(name):
            errors.append(f"Not on source allowlist: {name}")
            continue
        # Read index bytes, including staged files later deleted/modified in the worktree.
        entry = subprocess.check_output(["git", "ls-files", "-s", "--", name]).decode()
        if not entry.startswith("100644 ") and not entry.startswith("100755 "):
            errors.append(f"Unsupported index mode: {name}")
            continue
        data = subprocess.check_output(["git", "show", f":{name}"])
        errors.extend(content_errors(name, data))
    if errors:
        print("\n".join(errors), file=sys.stderr)
        return 1
    print("Public tree gate passed (tracked/index source; manual review still required).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
