#include <stdint.h>
#include <stdatomic.h>

/* Single-owner generational handle slot for BloodRead's BloodView instance. */
static _Atomic uint64_t g_handle_gen = 1u;
static _Atomic uint64_t g_slot_handle = 0u;
static _Atomic uintptr_t g_slot_ptr = 0u;

uint64_t bloodread_slot_put(uint64_t ptr) {
    uint64_t h = atomic_fetch_add_explicit(&g_handle_gen, 1u, memory_order_relaxed);
    if (h == 0u) {
        h = atomic_fetch_add_explicit(&g_handle_gen, 1u, memory_order_relaxed);
    }
    atomic_store_explicit(&g_slot_ptr, (uintptr_t)ptr, memory_order_release);
    atomic_store_explicit(&g_slot_handle, h, memory_order_release);
    return h;
}

uint64_t bloodread_slot_get(uint64_t handle) {
    if (handle == 0u) return 0u;
    if (atomic_load_explicit(&g_slot_handle, memory_order_acquire) != handle) return 0u;
    return (uint64_t)atomic_load_explicit(&g_slot_ptr, memory_order_acquire);
}

uint64_t bloodread_slot_take(uint64_t handle) {
    if (handle == 0u) return 0u;
    if (atomic_load_explicit(&g_slot_handle, memory_order_acquire) != handle) return 0u;
    uint64_t ptr = (uint64_t)atomic_load_explicit(&g_slot_ptr, memory_order_acq_rel);
    atomic_store_explicit(&g_slot_handle, 0u, memory_order_release);
    atomic_store_explicit(&g_slot_ptr, 0u, memory_order_release);
    return ptr;
}
