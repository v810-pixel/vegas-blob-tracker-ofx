# BlobTracker OFX

TouchDesigner-style blob & feature tracking OpenFX plugin for **VEGAS Pro** (and any OpenFX 1.4 host on Windows x64).

![Settings](screenshot.png)

Detects bright/high-contrast feature points and homogeneous flat regions per frame, overlaying:
- Adaptive bounding boxes & flat region shapes
- Monospace numeric values (`ID`, `X-Y`, `Luma`, `Age`, `W-H`)
- Proximity-based constellation/plexus lines

## Parameters
- **Detection**: `Threshold`, `Max Points`, `Min Distance`, `Grid Step`
- **Temporal Tracking**: `Next Point Range (px)`, `Max Hold Frames (0=Inf)`
- **Boxes**: `Show Boxes`, `Box Width`, `Box Height`, `Box Thickness`, `Box Color`
- **Lines**: `Show Lines`, `Link Radius`, `Max Links Per Point`, `Line Opacity`, `Line Color`
- **Values**: `Show Values`, `Value Mode (0:ID 1:XY 2:Luma 3:Age)`, `Text Scale`, `Text Color`
- **Flat Regions**: `Flat: Enable Regions`, `Flat: Max Regions`, `Flat: Tolerance`, `Flat: Min Size`, `Flat: Max Size`, `Flat: Min Distance`, `Flat: Border Thickness`, `Flat: Fill Opacity`, `Flat: Show Size (W-H)`, `Flat: Color`

## Build (Windows x64)

Requires [Zig](https://ziglang.org/) (`zig cc`):

```powershell
.\build.ps1
```

## Install

Copy the generated `BlobTracker.ofx.bundle` folder into:

```text
C:\Program Files\Common Files\OFX\Plugins\
```

Restart VEGAS Pro and find **Blob Tracker** under **Iris FX**.
