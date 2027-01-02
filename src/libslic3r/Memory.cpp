#include "Memory.hpp"

#include <oneapi/tbb/scalable_allocator.h>

#ifdef SLIC3R_MIMALLOC
    #include <mimalloc.h>

    #include <cstddef>
    #include <new>
#endif

#ifdef __APPLE__
    #include <malloc/malloc.h>
#endif
#if defined(__linux__) && defined(__GLIBC__)
    #include <malloc.h>
#endif

#ifdef SLIC3R_MIMALLOC

// Slicing allocates many small blocks on all threads at once, which mimalloc does faster than the system allocators.
// These replace all allocations with new in this program, including those of the standard containers. malloc() stays as it is:
// libraries and plugins pass its blocks between them.

// As the standard asks for, and without mi_new(), which ends the program when it is out of memory instead of throwing.
template<typename Allocate> static void *allocate_or_throw(const Allocate &allocate)
{
    for (;;) {
        if (void *ptr = allocate())
            return ptr;
        const std::new_handler handler = std::get_new_handler();
        if (handler == nullptr)
            throw std::bad_alloc();
        handler();
    }
}

void *operator new(std::size_t size) { return allocate_or_throw([size] { return mi_malloc(size); }); }
void *operator new[](std::size_t size) { return ::operator new(size); }
void *operator new(std::size_t size, std::align_val_t align)
{
    return allocate_or_throw([size, align] { return mi_malloc_aligned(size, std::size_t(align)); });
}
void *operator new[](std::size_t size, std::align_val_t align) { return ::operator new(size, align); }

void *operator new(std::size_t size, const std::nothrow_t &) noexcept
{
    try {
        return ::operator new(size);
    } catch (...) {
        return nullptr;
    }
}
void *operator new[](std::size_t size, const std::nothrow_t &tag) noexcept { return ::operator new(size, tag); }
void *operator new(std::size_t size, std::align_val_t align, const std::nothrow_t &) noexcept
{
    try {
        return ::operator new(size, align);
    } catch (...) {
        return nullptr;
    }
}
void *operator new[](std::size_t size, std::align_val_t align, const std::nothrow_t &tag) noexcept { return ::operator new(size, align, tag); }

void operator delete(void *ptr) noexcept { mi_free(ptr); }
void operator delete[](void *ptr) noexcept { mi_free(ptr); }
void operator delete(void *ptr, std::size_t) noexcept { mi_free(ptr); }
void operator delete[](void *ptr, std::size_t) noexcept { mi_free(ptr); }
void operator delete(void *ptr, std::align_val_t) noexcept { mi_free(ptr); }
void operator delete[](void *ptr, std::align_val_t) noexcept { mi_free(ptr); }
void operator delete(void *ptr, std::size_t, std::align_val_t) noexcept { mi_free(ptr); }
void operator delete[](void *ptr, std::size_t, std::align_val_t) noexcept { mi_free(ptr); }
void operator delete(void *ptr, const std::nothrow_t &) noexcept { mi_free(ptr); }
void operator delete[](void *ptr, const std::nothrow_t &) noexcept { mi_free(ptr); }
void operator delete(void *ptr, std::align_val_t, const std::nothrow_t &) noexcept { mi_free(ptr); }
void operator delete[](void *ptr, std::align_val_t, const std::nothrow_t &) noexcept { mi_free(ptr); }

#endif // SLIC3R_MIMALLOC

namespace Slic3r {

bool trim_process_memory()
{
    bool trimmed = false;

    if (scalable_allocation_command(TBBMALLOC_CLEAN_ALL_BUFFERS, nullptr) == TBBMALLOC_OK)
        trimmed = true;

#ifdef SLIC3R_MIMALLOC
    mi_collect(true);
    trimmed = true;
#endif

#if defined(__linux__) && defined(__GLIBC__)
    if (malloc_trim(0) == 1)
        trimmed = true;
#endif

#ifdef __APPLE__
    malloc_zone_pressure_relief(nullptr, 0);
    trimmed = true;
#endif

    return trimmed;
}

} // namespace Slic3r
