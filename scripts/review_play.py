"""Review consecutive game-window frames. A quiet detector cannot certify gameplay."""
import argparse
from collections import deque
import json
from pathlib import Path
import re


def flashes(frames, span=6):
    """Find short excursions with a return to the same picture, including held fields."""
    recent = deque(maxlen=span + 1)
    for name, pixels in frames:
        if recent:
            previous = recent[-1][1]
            if abs(pixels - previous).mean() >= 12:
                for first, before in reversed(list(recent)[:-1]):
                    if abs(pixels - before).mean() <= 4:
                        yield first, recent[-1][0], name
                        break
        recent.append((name, pixels))


def pictures(paths):
    import numpy as np
    from PIL import Image
    for path in paths:
        with Image.open(path) as frame:
            yield path.stem, np.array(frame.convert("RGB").resize((64, 36)), dtype=np.int16)


def review(folder, first, last):
    paths = sorted((folder / "window").glob("*.png"))
    if first < 1 or last - first < 2 or last > len(paths):
        raise ValueError("Incomplete window sequence")
    selection = paths[first - 1:last]
    if any(int(p.stem.split("-")[0]) != n for n, p in enumerate(selection, first)):
        raise ValueError("Missing window frame")
    return list(flashes(pictures(selection)))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    parser.add_argument("first", type=int)
    parser.add_argument("last", type=int)
    args = parser.parse_args()
    candidates = review(args.folder, args.first, args.last)
    print(json.dumps(dict(suspected_flashes=candidates, visible_playtest_required=True)))
    raise SystemExit(bool(candidates))
