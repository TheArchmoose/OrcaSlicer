# GPU seam visibility — High Level Design

## Purpose and scope

The seam placer casts 25 rays from each of 30,000 points on an object to find the
places that are hard to see. `GpuVisibility` casts them on a GPU of any vendor,
over Direct3D 12, Vulkan or Metal. The seams, and so the G-code, are the same as
without it. Models with negative volumes need all hits of a ray and stay on the
CPU.

## Sharing the work

The GPU works next to the CPU, not instead of it: `raycast_visibility()` hands the
samples out in chunks, and the GPU and each CPU thread take the next one when they
are done. So there is no threshold to tune for weak GPUs, and no case where
waiting for the GPU costs much more than casting on the CPU alone. Chunks for the
GPU are sized to take about 4 ms, which also keeps the screen responsive.

## The same result in single precision

WGSL has no double precision, which the CPU tests the triangles in. The shader
therefore bounds its rounding errors and sorts every ray into blocked, free, or
uncertain. A ray is uncertain when triangles seen from both sides, or a hit and a
miss, are within the error of being first. The CPU casts those rays again, about
one in a thousand. The bounds also cover the directions, which the GPU may round
differently, for instance with fused multiply-adds.

Changes to the intersection test or the tolerance in `AABBTreeIndirect`, or to the
side test in `SeamPlacer.cpp`, need the same change in the shader.

## The library

The program uses the C API of wgpu-native. It is loaded at run time from next to
the program, or from the `lib` folder beside that, never from the system's search
path. Nothing links to it, so a missing or unsupported library or driver just
means that the CPU does all the work. `deps/WGPU` gets the library and
`deps_src/webgpu` has the matching headers.

`Print::process()` starts opening the device on another thread, and slicing never
waits for it: an object whose seams are due before the device is ready uses the
CPU. An error of any kind, including a driver restart, switches the GPU off until
the program is restarted, and the CPU casts the rays of the failed chunk.

## Switching it off, and testing

The environment variable `ORCA_GPU` set to `off` leaves the GPU alone. Set to
`any`, it accepts software devices too, such as llvmpipe or WARP, which are
slower than the CPU code but run the same shader. The unit test uses that, and is
skipped where no device is found. The log tells which device is in use and, at
debug level, how many samples it cast.
