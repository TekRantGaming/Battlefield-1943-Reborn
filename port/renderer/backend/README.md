# port/renderer/backend

The Vulkan backend core of our render layer (task T-0153): instance, GPU choice, device and queues, memory,
staging, command buffers, host points, surface and swap chain. docs/renderer-backend.md has the interface, who
calls what, the features and the test results. PC code (host C++20 with the standard library), not decompiled game
code: `scripts/ci/check_cpp.py` does not build it.

Task T-0245 (NativeXRenderer 0.4.8.7, N01 and N06): the device notes every Vulkan result it gets; on
VK_ERROR_DEVICE_LOST it is lost (`Device::lost`, logged once). Then submits fail, waits end at once and fail, points
count as passed, and acquire fails, so nothing waits on a GPU that is gone. `Device::fallback_sampler` is the
sampler of a view whose own sampler failed: linear, clamp to edge, no LOD clamp, transparent black border, with a
warning for the first 16 uses.

Test, from the repository root:

```
python -I port/renderer/backend/test/run.py --platform both
```
