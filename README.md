<div align="center">

# Drakengard for Windows

An unofficial Windows x64 port of the European PlayStation 2 release, built through static recompilation.

[![Checks](https://github.com/k1gs/Drakengard1Recompile/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/k1gs/Drakengard1Recompile/actions/workflows/ci.yml?query=branch%3Amain)
[![License: MIT](https://img.shields.io/badge/project_code-MIT-blue.svg)](LICENSE)
![Target: Windows x64](https://img.shields.io/badge/target-Windows_x64-003791)
![Region: Europe PAL](https://img.shields.io/badge/region-Europe_%C2%B7_PAL-6750A4)
![Status: In development](https://img.shields.io/badge/status-in_development-D97706)

[Project site](https://dod1.keggs.ru) · [Telegram channel](https://t.me/dodrecomp)

[Progress](#progress) · [Screenshots](#chapter-i-screenshots) · [Getting started](#getting-started)

</div>

> **Chapter I runs on Windows.** You can move Caim and attack with a controller.
> Combat tests have confirmed an infantry defeat and damage to a marked commander.
> The frame rate remains below playable speed.
> Sustained combat, uninterrupted audio, in-game saving and recovery still need testing.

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

At 3× internal resolution (1920 × 768), Chapter I averaged **3.91 FPS** in the
opening (83 frames) and **3.51 FPS** on the battlefield (73 frames). CPU drawing
averaged 74.47 ms per frame in the opening and 87.90 ms on the battlefield.

## Chapter I screenshots

![Caim with his sword drawn at the start of Chapter I](assets/screenshots/chapter-i-opening.png)

*The opening battlefield, rendered at 3× internal resolution.*

![Caim running past a boat on the battlefield](assets/screenshots/chapter-i-battlefield.png)

*Crossing the battlefield using the analog stick, also at 3×.*

![Caim fighting soldiers near the fort](assets/screenshots/chapter-i-melee.png)

*Melee near the fort at 1× internal resolution. Later in this fight,
a finisher reduced the marked commander's HP from 33 to 28.*

### Earlier screenshots

![Radar and an on-screen message](assets/screenshots/radar-and-message.png)

*An early look at the radar and message overlay.*

![Caim approaching soldiers in Chapter I](assets/screenshots/chapter-i-approach.png)

*An early controller test shows Caim approaching a group of soldiers.*

## Getting started

The public checks need no game or BIOS. Install **Python 3.10+** and **Git**:

```powershell
python scripts/doctor.py
python -m unittest discover -s tests -v
python scripts/check_public_tree.py
```

Standalone C++ service checks additionally require **CMake 3.21+** and a **C++20 compiler**.
[CI](.github/workflows/ci.yml) tests the preparation tools and individual components on Windows and Linux.

Running the game on Windows requires additional local setup and a copy of the European
release. Keep the original disc image outside the repository. The fingerprint tool
reports hashes for the files you supply.

## Audio output

The strict IOP path mixes SPU2 core0/core1 output and sends each completed stereo
frame to a bounded 48 kHz PCM16 host stream. MMIX routing, direct volumes, FX
handoff and dynamic output buffers have component coverage. Host underruns emit
silence; overflow drops are counted without altering guest execution. Noise,
volume sweeps and other unsupported device modes still stop explicitly.

An optional device-only check in `native/audio_smoke` uses raylib and muted synthetic PCM
to exercise the host audio device. Uninterrupted in-game audio still needs testing.

## Contributing

Focused work on device contracts, CPU behavior and synthetic tests is welcome.
For runtime reports, include the tool revision, input fingerprint, first blocker and a reproducible
procedure. Keep game data, BIOS, generated guest code, saves and raw traces out of issues and patches.

Unsupported behavior stops explicitly. Changes should demonstrate the real operation and its
failure cases before extending coverage.

## Source-only & licensing

This repository distributes original project source, synthetic tests, configuration templates
and the project README, along with the screenshots shown above. It includes
**no game inputs, BIOS, original executables or generated game code**. Supply your own
local inputs; keep them in ignored directories.

Original project code and documentation are licensed under [MIT](LICENSE). No upstream runtime
or generated game code is vendored. Any future third-party integration needs its own license review.

*Independent, unofficial research project. Not affiliated with the game's rights holders.*
