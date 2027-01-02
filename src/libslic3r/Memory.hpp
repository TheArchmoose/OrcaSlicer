#pragma once

namespace Slic3r {

// Releases unused/cached heap memory back to the operating system:
// - mimalloc, behind operator new: mi_collect(true)
// - glibc: malloc_trim(0)
// - tbbmalloc: scalable_allocation_command(TBBMALLOC_CLEAN_ALL_BUFFERS, nullptr)
// - macOS: malloc_zone_pressure_relief
// Returns true if memory trimming was executed.
bool trim_process_memory();

} // namespace Slic3r
