# Vertex position projection

EFMR recognises two reviewed pairs of geometry and pixel programs used to pick and deform clothing. A legacy INI must keep the known point-list pass, output commands and matching program pair. The full shader source is checked with CRLF normalised to LF. Filenames alone cannot select this path. Other geometry shaders keep their existing handling.

## What the pass records

The private draw executes the original Vulkan vertex program with its entry point, specialization constants and current replacement streams. The geometry stage addresses a single pixel at `primitive + z0` in an `x0` by `y0` image. Its pixel stage writes the raw four-component clip position. The viewport conversion affects only the location of the atlas pixel. No camera matrix, screen projection or depth is estimated.

The result is a single-layer, single-mip RGBA32F texture. Later writes copy the preceding private image so disjoint ranges and different instance slots survive. The first image starts clear. Each successful write is visible to the next compute command in the same script invocation. A failed draw restores the previous texture references. Outstanding users retain their own versions across reloads.

## Requirements and diagnostics

The game must enable the geometry shader feature when it creates its Vulkan device. EFMR does not request extra features. The runtime reserves a private queue capable of graphics and compute at startup. If the game already uses that queue, the pass is refused. An F10 reload cannot add a missing queue.

Only single-instance direct draws in a known colour pass with two outputs, depth and a full target viewport qualify. The replay needs an original vertex program with no external push constants, script-owned vertex streams, readable constant buffers and one read-only structured bone stream. The renderer copies the verified inputs and waits only for its own private submission. It rejects missing or ambiguous input, unsupported shader capabilities, out-of-range coordinates and foreign images. The script keeps the original game draw in these cases.

The startup and reload logs report `projectionPasses`, `geometryShader` and `privateGraphics`. The first rejected requests identify the unavailable stage or resource in `efmr.log`. Recognised passes do not by themselves show that the game activated the script's conditions.

## Offline test

With GPU tests enabled, run the `position_projection` test. It uses a synthetic vertex program and checks the full GPU result through a compute shader, including disjoint ranges, a high first vertex, actor slots, invalid inputs, retained views and reload. It runs with both settings of the geometry point-size feature and Vulkan synchronization validation.

To check the original program pairs as well, run `position_projection_tests.exe` with the path to a local Mod's `res` directory. The test copies the three local pairs into its own fixture and runs them through the script compiler, private draw and immediate GPU consumer. It never starts the game or writes to the Mod directory.
