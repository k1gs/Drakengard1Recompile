"""Launch the verified local PAL build. Review uses the same game and renderer."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import time

from intake import ROOT, fingerprint
from native_processes import NativeProcesses
from native_experiment_profile import IOP_RUNTIME_PRESETS
from run_native import ELF_SHA256, ISO_SHA256

INPUTS = (
    ("work/iop-boot-plan-001/boot-plan.bin", "8b2afc8f8d41d28acd83096086a060e5ef5245b13682935bc2bd46313c46270c"),
    ("work/iop-hardware-002/hardware-state.bin", "9894494b628ec94e262df7273cebb768072a55b3eca45ab698c6a62632bb0a12"),
    ("work/pcsx2-reference/bios/Europe.bin", "ee7ae4cc152588b7da1dab17494a321ceafafaf799769baea4e8a28afa5044b1"),
    ("work/pcsx2-reference/bios/Europe.mec", "fbbfc6c156266ac7e9afb37f0cc53fb78fadf2f09f580e56b2da57e6539e463b"),
)


def launch_options(args, run):
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("DRAKENGARD_")}
    flags = dict(INTERNAL_SCALE=args.scale, ASPECT="16:9", GPU_PRIMARY=1,
                 CPU_GS_WORKER=1, GS_DIRECT_TINY=1, IOP_VIDEO_EVENTS=1, VIRTUAL_PAD=1,
                 FULLSCREEN=int(args.fullscreen), DEBUG_OVERLAY=int(args.overlay),
                 IOP_RUNTIME_BUDGET=args.iop)
    if run:
        flags.update(PAD_CONTROL=run / "pad-control.txt", DIAGNOSTIC_HIDDEN=1,
                     WINDOW_REVIEW=run / "window")
    env.update({"DRAKENGARD_" + key: str(value) for key, value in flags.items()})
    return env


def execute(command, cwd, log):
    with Path(log).open("wb") as output:
        return subprocess.call(command, cwd=cwd, stdout=output, stderr=subprocess.STDOUT)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--disc", type=Path, default=ROOT / "game/Drakengard (Europe) (En,Fr,De,Es,It).iso")
    parser.add_argument("--scale", type=int, choices=(1, 2, 3, 4), default=3)
    parser.add_argument("--iop", type=int, choices=(*IOP_RUNTIME_PRESETS, 256000), default=256000)
    parser.add_argument("--fullscreen", action="store_true")
    parser.add_argument("--overlay", action="store_true")
    parser.add_argument("--review", type=int)
    parser.add_argument("--seconds", type=int, default=240)
    args = parser.parse_args()
    if args.review is not None and not (1 <= args.review <= 999 and 1 <= args.seconds <= 600):
        parser.error("Review requires a fresh number 1..999 and 1..600 seconds")
    exe = ROOT / "build/native/ps2xRuntime/Release/ps2EntryRunner.exe"
    elf = ROOT / "work/extracted-001/SLES_523.22"
    command = [str(exe), str(elf), str(args.disc.resolve(strict=True))]
    if fingerprint(elf)["sha256"] != ELF_SHA256:
        parser.error("Wrong Europe ELF")
    for relative, expected in INPUTS:
        if fingerprint(ROOT / relative)["sha256"] != expected:
            parser.error("Unexpected input " + relative)
        command.extend((str(ROOT / relative), expected))
    command.append("--ee-firmware-entry")
    run = ROOT / "work" / f"native-run-{args.review:03d}" if args.review else None
    env = launch_options(args, run)
    log = run / "runtime.log" if run else ROOT / "work/play-last.log"
    metadata = dict(command=command, cwd=str(elf.parent), executable=fingerprint(exe),
                    elf_sha256=ELF_SHA256, disc_expected_sha256=ISO_SHA256,
                    settings={k: v for k, v in env.items() if k.startswith("DRAKENGARD_")})
    if run:
        run.mkdir()
        (run / "window").mkdir()
        (run / "pad-control.txt").write_bytes(b"D1PAD1 0 FFFF 0\n")
        metadata["timeout_seconds"] = args.seconds
    manifest = run / "launch.json" if run else log.with_suffix(".json")
    manifest.write_text(json.dumps(metadata, indent=2))
    print(f"Drakengard PAL | {args.scale}x | 16:9 | {log}", flush=True)
    if not run:
        print("Enter Start, X Cross, Z Square, arrows D-pad, WASD move, F3 stats, F11 fullscreen")
        return subprocess.call(command, cwd=elf.parent, env=env, stderr=log.open("wb"))
    start = time.monotonic()
    with NativeProcesses(ROOT, env) as owner:
        owner.start("game", __file__, ["--child", str(manifest)], log=run / "worker.log")
        outcome = owner.wait_for("game", timeout=args.seconds, cancel_file=run / "stop")
    outcome["elapsed"] = time.monotonic() - start
    (run / "result.json").write_text(json.dumps(outcome, indent=2))
    print(outcome)
    return outcome.get("native_exit_code", 124 if outcome["kind"] == "supervisor_deadline" else 130)


if __name__ == "__main__":
    if sys.argv[1:2] == ["--child"]:
        path = Path(sys.argv[2])
        data = json.loads(path.read_text())
        raise SystemExit(execute(data["command"], data["cwd"], path.parent / "runtime.log"))
    raise SystemExit(main())

