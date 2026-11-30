# Issue 7 · Crash after mission one

The reporter saw a Windows 10 access violation after completing the first mission. Local runs from v1.3.0 (`e95b1d6`) on Windows and Linux reproduced the stale shader definition when the game loaded `LEVEL01.XBox`. The reporter's exact release and matching minidump are unknown. [Issue #7](https://github.com/Anthonyp85/Psi-Ops-The-Mindgate-Conspiracy-ReComp/issues/7)

## What the trace establishes

| Evidence | Interpretation |
| --- | --- |
| Stack words at `esp` and `esp+8` are `0x002F6FB0` and `0x00300266`. | Both are exact return sites. The outer call sets `ESI = 0x005DEB20`. The inner call reads the shader resource at `[ESI+8]` and passes the resource's first word to `D3DDevice_SetPixelShaderProgram` at `0x00481A50`. |
| `EAX = 0x0049A290`, `ECX = 0x0049ABB4`, and `[esp+4] = ECX`. | The retail wrapper constructs a temporary shader object at device base plus `0x924`, stores its incoming definition pointer at object offset `+8`, replaces the stack argument with the object's address, and tail-calls `D3DDevice_SetPixelShader` at `0x00481E90`. |
| `EDX = 0x519ABACB`, exactly the address reported for the failed guest read. | The local release DLL imports the setter from the host executable. For a guest-created shader object the setter follows the pointer at `+8`, then compares or copies 240 bytes without checking guest readability. A matching dump would distinguish the exact host instruction. [Shared setter](../XboxXBERecomp/runtime/xdk/d3d8.cpp) |
| The shader owner's retail vtable resolves the name `MotionBlurMesh`. | A read-only scan of 236 retail archives found one `MotionBlurMesh.psh`, in `data/global/GLOBAL.XBox`. Its record starts at archive offset `0x19CB80`, points to its own body at `0x19CB88`, and declares the expected 240 bytes. This gives a reference for checking the live relocated data. |

## Cause and fix

The effect constructor at `0x002F7115` caches a borrowed SHRX archive record. The renderer later follows its first word to bind the shader. In a build with the shared read guard alone, the first motion-blur bind matched the disc at guest address `0x8237DB88`. On both platforms the mission load reused the underlying storage, and the same temporary D3D handle then supplied unreadable definition addresses `0xA89AAC00` and `0xC9090181`.

Both SHRX lookup helpers now return a guest-owned copy for packed pixel shaders. Equal definitions share one record for the lifetime of the guest. Across the supported retail archives, all 418 pixel shader entries have an eight-byte header followed by the 240-byte definition. All 12 vertex shader entries have a different payload length. [Lookup hooks](../src/game/hooks.cpp)

The shared D3D setter reads the wrapper field and definition through the guest memory manager. It checks each mapped page under the same lock used for decommit. Only a complete read can replace the current shader and its combiner state. Queued draws keep their original snapshots when the temporary handle is reused. [SDK patch](../patches/xboxxberecomp.patch)

## Mission and checkpoint verification

The transition test starts at the retail mission-one elevator sensor `sA8_z01_trigger_01`. A private test executable reads the USA disc in place and substitutes the starting transform and adjacent room references in memory. The game handles the exit trigger, end-of-mission save screen, next level load and checkpoint restart. The render trace compares the bound motion-blur definition to the disc's 240 bytes (FNV-1a `EFBB90B0`).

| Platform | Mission transitions | Retail shader digest after level load | Player movement and checkpoint restart |
| --- | --- | --- | --- |
| Windows 11 25H2, D3D12, RTX 3090 | 2/2 | Matched both times | Passed both times |
| Native Ubuntu 22.04 executable under WSL2, Vulkan, llvmpipe | 2/2 | Matched both times | Passed both times |

Each run exited cleanly with zero rejected shader reads and zero runtime shader compilations. Each renderer created two pipeline states on the first visit and reused them on the repeat. A separate binding check on each platform covered the explicit null unbind, handle reuse with changed data, preservation of older draw snapshots, partially mapped fields and definitions, and address overflow.

The save created at the end-of-mission prompt contains the checkpoint tag `level_01_end`. Both standard release builds loaded that save through the main menu, accepted lateral movement after the elevator ride and returned to the elevator spawn with Restart Checkpoint. The regression copies the private slot directory containing `SaveMeta.xbx` and the save payload into a fresh runtime for each run. [Checkpoint regression](../tools/test_issue7_checkpoint.py)

```sh
python tools/test_issue7_checkpoint.py --platform win64 --save-slot "<slot-directory>"
python3 tools/test_issue7_checkpoint.py --platform linux --save-slot "<slot-directory>"
```

All four release shader-precompile cases and all seven audit gates passed. Seven of eight release controller-replay cases passed on the first run. The Windows replay with synthetic mouse and keyboard input missed one pause/resume cycle and passed an isolated retry with the same recording, inputs and comparison.
