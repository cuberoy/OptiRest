# OptiRest

A real-time C++20 computer vision utility that enforces the 20-20-20 rule through automatic, non-intrusive screen dimming that only restores when you complete a 20-second rest away from your screens, by tracking your head orientation and eye gaze through a laptop webcam.

---

## Context

I frequently spend long uninterrupted hours working on my laptop, especially at night, causing me to lose track of time and forgetting to take a break, increasing eye fatigue and discomfort.

The **20-20-20 rule** (every 20 minutes of screen time, look at an object 20ft (6m) away, for 20 seconds) is a simple habit to prevent digital eye strain.

Existing break-reminder tools rely on static countdowns that neither verify whether the user is actually looking at a screen nor enforce a genuine visual break leading to ignored notifications or unnecessary interruptions.

OptiRest solves this by using the laptop webcam to detect whether you are actively looking at screens across a multi-monitor setup and gently dimming display brightness after 20 minutes of continuous exposure until you take a real 20-second visual break.

I hope to help daily laptop users who also lose track of time while working.

---

## Key Features

- **Dual-Monitor & Gaze Awareness:** Uses `dlib` 68-point facial landmarks and pupil centroid intensity tracking (`getEyeGazeRatio`) to distinguish between your primary laptop screen, a secondary monitor on the right, and looking away to the left.
- **Side-Profile Optical Flow Fallback:** Automatically transitions to bidirectional Lucas-Kanade optical flow (`cv::calcOpticalFlowPyrLK`) when extreme head turns occlude one side of the face from `dlib`'s frontal face detector.
- **Active Break Enforcement:** Tracks continuous screen exposure (`MM:SS`). If 20 minutes pass without a 20-second away period, screen brightness drops to `0%` and remains dimmed until a full 20-second gaze break is completed.
- **Native Windows WMI Brightness Control:** Queries `WmiMonitorBrightness` and invokes `WmiSetBrightness` via hidden PowerShell to save, dim, and restore display brightness — including automatic restoration if the app exits during a break.

---

## Prerequisites & Installation

### System & Toolchain Requirements
- **OS:** Windows 10/11 (required for WMI brightness control via `powershell`)
- **Compiler:** MSVC (`cl.exe`) with C++20 support
- **Build Tools:** CMake `3.15+`, Ninja, and `vcpkg`
- **Dependencies:** `opencv` and `dlib` (declared in `vcpkg.json`)

### Setup Steps

1. **Clone the repository and download the landmark model:**
   Download [shape_predictor_68_face_landmarks.dat](https://dlib.net/face_landmark_detection.py.html), and place it in your build output directory alongside `OptiRest.exe`.

2. **Ensure `vcpkg` is available at `C:/vcpkg`** (or update `CMAKE_TOOLCHAIN_FILE` in `CMakePresets.json` to match your local `vcpkg` root).

---

## Usage / Quick Start

Configure and build using the `x64-release` preset defined in `CMakePresets.json` (`Release` optimization is required for real-time `dlib` frame rates):

```powershell
# Configure the project and install vcpkg dependencies (opencv, dlib)
cmake --preset x64-release

# Build the executable
cmake --build --preset x64-release
```

---

## License
This project is licensed under the terms of the MIT license. Therefore, it's free for use or modification. See the [LICENSE](https://github.com/cuberoy/OptiRest/blob/master/LICENSE) for more info.