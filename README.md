<div align="center">

# Drakengard 1 · Europe

### Static recompilation research for PlayStation 2

A source-only project working toward a native PC port of **Drakengard**.

[![Checks](https://github.com/k1gs/Drakengard1Recompile/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/k1gs/Drakengard1Recompile/actions/workflows/ci.yml?query=branch%3Amain)
[![License: MIT](https://img.shields.io/badge/project_code-MIT-blue.svg)](LICENSE)
![Platform: PS2](https://img.shields.io/badge/platform-PlayStation_2-003791)
![Region: Europe PAL](https://img.shields.io/badge/region-Europe_%C2%B7_PAL-6750A4)
![Stage: Research](https://img.shields.io/badge/stage-experimental_research-D97706)

[Project site](https://dod1.keggs.ru) · [Telegram channel](https://t.me/dodrecomp)

[Progress](#progress) · [Screenshots](#chapter-i-screenshots) · [Getting started](#getting-started)

</div>

> **Research in progress. No playable build is available.**
> The native diagnostic runner progresses beyond the **Chapter I mission briefing**
> and renders **Caim with his weapon, terrain, objects, radar and HUD**.
> Ordinary controller input moves Caim and triggers melee attacks. Chapter I runs have confirmed
> an infantry defeat and damage to a marked commander. Sustained combat, uninterrupted audio,
> in-game saving and recovery still need verification.

## The project

The goal is to bring **Drakengard (PS2, Europe)** to PC through static recompilation,
with explicit runtime support for the hardware and services its original code uses.
Windows x64 is the initial host target. Linux portability is a later goal.

The observed input is **SLES-52322 · version 1.00 · PAL**. Exact ISO and ELF fingerprints
are recorded in local intake output; the serial alone does not establish
revision or dump authenticity. Game-specific bindings require the verified ELF hash.

## Progress

| Area | Verified milestone | Remaining work |
| --- | --- | --- |
| Input & toolchain | Read-only intake, pinned tools and local European ELF lift | Broader translation and runtime coverage |
| EE ↔ IOP | Guest-owned reboot, two actual BOOTEND stores and SIF transfers | Broader device and service coverage |
| Guest modules & input | Original IOP modules execute; SIO2 accepts ordinary button presses/releases and menu selections | Broader controller coverage and in-game validation |
| Disc services | 226 CDVD transfers and 5,997,856 bytes read from the verified ISO | Validate later disc operations |
| Graphics & gameplay | Main menu, prologue, Chapter I briefing, visible Caim/terrain/objects, actual analog movement and a Square-triggered melee attack animation after the opening script releases control | Verify a counted commander defeat and sustained combat at playable speed |
| Audio, saves & recovery | Not yet verified | Verify these in actual gameplay |

Passing CI validates preparation tools and synthetic service contracts.
It does **not** establish a working port.

## Chapter I screenshots

![Caim with his sword drawn at the start of Chapter I](assets/progress/chapter-i-opening-native440.png)

*Opening, native440. At 3× (1920×768), the runner showed 83 frames at 3.91 FPS.
CPU drawing averaged 74.47 ms per frame. The field section of the same run reached 3.51 FPS.*

![Caim running past a boat on the battlefield](assets/progress/chapter-i-field-native439.png)

*Field movement, native439. Caim ran under ordinary controller input. This 3×
interval showed 73 frames at 3.53 FPS.*

![Caim fighting soldiers near the fort](assets/progress/chapter-i-melee-native437.png)

*Melee, native437. This frame comes from the CPU renderer at 1×. Later in the
same encounter, a finisher reduced the marked commander's HP from 33 to 28.*

### Earlier captures

![Native runner: radar and in-scene message](assets/progress/native-scene-hud.png)

*Earlier GS output from the native runner: radar and message were visible, but
character/environment rendering was not yet established in this captured checkpoint.
The image is not evidence of playable gameplay or an independent host-window check.*

![Caim approaching soldiers in Chapter I](assets/progress/chapter-i-approach.png)

*Chapter I in the native diagnostic runner. Caim approached the soldiers using analog input.
The image updated 87 times over 88.5 seconds of measured movement (about 0.98 updates per second).
The run ended before the melee contact test.*

## Getting started

The public checks need no game or BIOS. Install **Python 3.10+** and **Git**:

```powershell
python scripts/doctor.py
python -m unittest discover -s tests -v
python scripts/check_public_tree.py
```

Standalone C++ service checks additionally require **CMake 3.21+** and a **C++20 compiler**.
[CI](.github/workflows/ci.yml) runs synthetic checks on Windows and Linux.
This does not build or validate the private native game runner on Ubuntu.

To work with your own completed local input, follow the local runner instructions and keep
the original image outside the repository.
The fingerprint tool inspects inputs; it does not extract an ISO or establish authenticity.
The native runner is a diagnostic experiment and requires additional local preparation.

## Audio output

The strict IOP path mixes SPU2 core0/core1 output and sends each completed stereo
frame to a bounded 48 kHz PCM16 host stream. MMIX routing, direct volumes, FX
handoff and dynamic output buffers have component coverage. Host underruns emit
silence; overflow drops are counted without altering guest execution. Noise,
volume sweeps and other unsupported device modes still stop explicitly.

An optional device-only check in `native/audio_smoke` uses the runner's local
raylib dependency and synthetic PCM, with output intentionally muted. It does
not establish game audio quality. Native acceptance of uninterrupted audio,
sustained gameplay, saves and recovery remains incomplete.

## Contributing

Focused work on device contracts, CPU behavior and synthetic tests is welcome.
For runtime reports, include the tool revision, input fingerprint, first blocker and a reproducible
procedure. Keep game data, BIOS, generated guest code, saves and raw traces out of issues and patches.

Unsupported behavior stops explicitly. Changes should demonstrate the real operation and its
failure cases before extending coverage.

## Source-only & licensing

This repository distributes original project source, synthetic tests, configuration templates
and the project README, plus the reviewed progress images shown above. It includes
**no game inputs, BIOS, original executables or generated game code**. Supply your own
local inputs; keep them in ignored directories.

Original project code and documentation are licensed under [MIT](LICENSE). No upstream runtime
or generated game code is vendored. Any future third-party integration needs its own license review.

*Independent, unofficial research project. Not affiliated with the game's rights holders.*
