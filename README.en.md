# Cleveil

[中文](README.md) ｜ **English**

![Platform](https://img.shields.io/badge/platform-Windows%2010%20%2F%2011-0078D6?logo=windows&logoColor=white)
![C++](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus&logoColor=white)
![Qt](https://img.shields.io/badge/Qt-6%20Widgets-41CD52?logo=qt&logoColor=white)
![License](https://img.shields.io/badge/license-MIT-blue)

A Windows uninstaller and leftover cleaner. Download `Cleveil-1.2.3-win64-setup.exe` from [Releases](https://github.com/zyidev/Cleveil/releases). It installs to `Program Files\Cleveil` and **requires administrator rights** during setup. If you are upgrading from 1.2.2 or earlier per-user installs, uninstall the old version first.



## Table of contents

- [1. Features](#1-features)
- [2. Build](#2-build)
- [3. License and disclaimer](#3-license-and-disclaimer)

---

## 1. Features

- **Scan**: merges the registry, MSI, Store packages, OEM driver packages, services, and installer uninstall files. The same program is one row, with its sources marked. Shortcuts, EXE version info, and directory snapshots identify portable apps; they stay hidden by default and cannot be uninstalled directly.
- **Uninstall**: normal, silent, and force uninstall, plus a batch wizard that can be stopped mid-run.
- **Leftover cleanup**: scans the registry, folders, shortcuts, services, and scheduled tasks. Files go to the Recycle Bin; registry keys are exported first. Shared system components such as runtimes cannot be uninstalled by default.
- **Also**: live install monitor (including Store packages), CSV / HTML export.

---

## 2. Build

Requirements:

| Component | Version (as tested) |
| --- | --- |
| Visual Studio | 2022 / 2026 with the "Desktop development with C++" workload (MSVC 19.5x) |
| Qt | 6.10 or newer, MSVC kit (tested 6.11.1 `msvc2022_64`) |
| CMake | 3.21+ (tested 3.30.5) |
| Ninja | 1.10+ (tested 1.12.1) |

One command (the script injects the MSVC environment itself, no developer prompt needed):

```powershell
cd Cleveil-1.2.3            # the project root after clone/extract
.\build.ps1                 # Release build + windeployqt deployment
.\build.ps1 -Config Debug   # Debug build
.\build.ps1 -Clean          # wipe build/ and start over
```



---

## 3. License and disclaimer

Released under the **MIT License** — see [LICENSE](LICENSE).

> **Disclaimer**: uninstalling and cleaning leftovers are irreversible operations; the author is not liable for
> data loss, system damage or business interruption caused by using this tool.

If documentation and implementation disagree, the source code wins — issues are welcome.
