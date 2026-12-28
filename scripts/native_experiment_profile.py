"""Configuration for the existing finite Chapter I diagnostic workflow, not a game checkpoint."""
from dataclasses import dataclass
import hashlib
import json
from pathlib import Path
import re

CHAPTER_IOP_PRESETS = (2048, 2560, 3200, 4096, 5120)
IOP_RUNTIME_PRESETS = (256, 512, 1024, *CHAPTER_IOP_PRESETS)

@dataclass(frozen=True)
class NativeExperimentProfile:
    root: Path
    path: Path
    run: int
    seconds: int
    frame_interval: int
    frame_limit: int
    runner_sha256: str
    hypothesis: str
    required_helpers: tuple[str, ...]
    iop_millions: int = 2048

    @property
    def output(self):
        return self.root / 'work' / f'chapter1-{self.run}'

    @property
    def native(self):
        return self.root / 'work' / f'native-run-{self.run:03d}'

def load_profile(path, root, *, expected_sha256=None):
    path, root = Path(path).resolve(), Path(root).resolve()
    contents = path.read_bytes()
    if expected_sha256 is not None and hashlib.sha256(contents).hexdigest() != expected_sha256:
        raise ValueError('Experiment profile changed after preflight')
    data = json.loads(contents.decode('utf-8'))
    keys = {'run', 'seconds', 'frame_interval', 'frame_limit', 'runner_sha256', 'hypothesis', 'required_helpers'}
    if not isinstance(data, dict) or set(data) not in (keys, keys | {'iop_millions'}):
        raise ValueError('Experiment profile must contain exactly the documented fields')
    budget = data.get('iop_millions', 2048)
    if type(budget) is not int or budget not in CHAPTER_IOP_PRESETS:
        raise ValueError('Expected a supported fixed Chapter I IOP budget')
    for key in ('run', 'seconds', 'frame_interval', 'frame_limit'):
        if type(data[key]) is not int:
            raise ValueError(f'{key} must be an integer, not a boolean or string')
    if not 1 <= data['run'] <= 999:
        raise ValueError('run must be 1..999')
    if not (1 <= data['seconds'] <= 600 or data['seconds'] == 1800):
        raise ValueError('Only finite 1..600 or 1800 second profiles are supported')
    if data['frame_interval'] <= 0 or data['frame_limit'] <= 0:
        raise ValueError('Capture values must be positive; the actual runtime parser checks supported bounds')
    if not isinstance(data['runner_sha256'], str) or not re.fullmatch('[0-9a-f]{64}', data['runner_sha256']):
        raise ValueError('Expected exact rebuilt runner SHA-256')
    if not isinstance(data['hypothesis'], str) or not data['hypothesis'].strip():
        raise ValueError('A concrete experiment question is required')
    helpers = data['required_helpers']
    allowed = {'controllers', 'capture', 'resource', 'presentation', 'detail'}
    if not isinstance(helpers, list) or any(not isinstance(name, str) or name not in allowed for name in helpers):
        raise ValueError('Unknown required helper')
    if len(helpers) != len(set(helpers)) or not {'controllers', 'capture', 'resource'} <= set(helpers):
        raise ValueError('Controllers, primary verified identity and fresh EE fader source are required')
    return NativeExperimentProfile(root, path, data['run'], data['seconds'], data['frame_interval'],
                                   data['frame_limit'], data['runner_sha256'], data['hypothesis'], tuple(helpers), budget)
