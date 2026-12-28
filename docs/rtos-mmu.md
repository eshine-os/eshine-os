<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 Julian Chu -->

# VM0 Address Space, Mapping Attributes, and ASID Lifecycle

This document records the EL1/EL0 translation contract implemented in `rtos/include/rt_mmu_defs.h` and `rtos/mm/rt_as.c`.

## 1. Mapping Attribute Table

| Region / Object | Macro | Granule | Permissions (AP / PXN / UXN) | `nG` (bit 11) | ASID | Owner & Visibility |
| --- | --- | --- | --- | --- | --- | --- |
| Process private user pages (`UBLK_USER`, `UBLK_MMAP`) | `AS_PAGE_DESC(pa)` + `as_page_perms(prot)` | 4 KiB L3 page | User `AS_AP_BOTH` (plus `AS_AP_RO` if non-writable), `AS_PXN=1`, `AS_UXN=1` unless `AS_PROT_EXEC` and RO (`W^X`) | `AS_NG=1` | Process ASID (`1..15`) | Owning process only; refcounted in `page_ref[]` |
| Shared memory backing pages (`RT_VMA_SHM`) | `AS_PAGE_DESC(pa)` + `as_page_perms(prot)` | 4 KiB L3 page | Per-VMA user perms, `AS_PXN=1`, `AS_UXN` per prot | `AS_NG=1` | Each attaching process's ASID | Backing pages owned by shm segment (`rt_shm_put`); each process keeps a process-local non-global translation |
| Kernel RAM block (`l1[0]`) | `AS_BLOCK_EL1_DESC(RT_RAM_BASE)` | 2 MiB L2 block | `AS_AP_EL1` (EL1 RW), `AS_UXN=1`, `AS_PXN=0` | `0` (global) | Shared across all TTBR0 roots | Kernel; identical across every process root |
| Page pool window (`l1[2..5]`) | `AS_BLOCK_EL1_DESC(...) \| AS_PXN` | 2 MiB L2 block | `AS_AP_EL1`, `AS_UXN=1`, `AS_PXN=1` | `0` (global) | Shared | Kernel direct access to backing pool pages |
| DTB window (`l1[7]`) | `AS_BLOCK_EL1_RO(...) \| AS_PXN` | 2 MiB L2 block | `AS_AP_EL1 \| AS_AP_RO`, `AS_UXN=1`, `AS_PXN=1` | `0` (global) | Shared | Read-only DTB for EL1 |
| Cross-VM shared window (`l1[9]`) | `AS_BLOCK_EL1_DESC(RT_XVM_BASE) \| AS_PXN` | 2 MiB L2 block | `AS_AP_EL1`, `AS_UXN=1`, `AS_PXN=1` | `0` (global) | Shared | Kernel access to explicit XVM shared memory |
| MMIO devices (`l0[0]` -> `rt_mm0_l1_dev`) | `AS_BLOCK_DEVICE(pa)` | 2 MiB L2 block | `AS_AP_EL1`, `AS_UXN=1`, `AS_PXN=1`, Device attr | `0` (global) | Shared | Kernel device access only; unmapped from EL0 |

Only identical EL1 blocks are global (`nG=0`). Every user-accessible page (including shared physical memory) sets `AS_NG=1` so translations are tagged with the owning process ASID.

## 2. ASID Allocation and Reuse Contract

- `as_alloc_asid()` allocates from `asid_bitmap` over range `1..15` (ASID `0` is reserved for the kernel/boot root `rt_mm0_l0`).
- `as_free_asid()` runs under `proc_slot_lock` **only after** stale translations are invalidated.
- In `rt_proc_exit()`, the exiting task first switches `ttbr0_el1` to `rt_mm0_l0` (clearing `rt_cur->ttbr = 0`) with interrupts masked so it cannot restore the dying root during teardown, then calls `as_drop_image(p)` (which clears `l1[AS_BLK_USER]`, `l1[AS_BLK_MMAP]`, `l1[AS_BLK_XSPACE]` and calls `as_tlb_flush()`), then frees L2 tables (`as_l2_free(p)`), and finally releases the ASID (`as_free_asid(p->asid)`).

## 3. Translation Lifecycle: Invalidation Completion vs Reuse Point

`as_tlb_flush()` executes:
```c
dsb ishst
tlbi vmalle1is
dsb ish
isb
```
The completion point is the `dsb ish; isb` barrier inside `as_tlb_flush()`.

| Path | Invalidation Point | Allowed Reuse / Visibility Point |
| --- | --- | --- |
| **Create (`as_build_tables` / `rt_proc_create`)** | Fresh zeroed `l0`/`l1` plus unique unused ASID | Safe on first switch to process `TTBR0_EL1` |
| **Page fault / demand alloc** | Invalid descriptor replaced with valid `AS_PAGE_DESC` | Visible after store + exception return (`eret`) |
| **Copy / fork** | Parent/child descriptors updated before returning to EL0; `as_tlb_flush()` on COW/protection change | After `as_tlb_flush()` completes |
| **Permission change (`mprotect`)** | Descriptor rewritten with updated `AS_AP_RO`/`AS_UXN`, followed by `as_tlb_flush()` | After `dsb ish; isb`; `W^X` enforced (`rt_as_exec_valid` requires `AS_AP_RO` and `!AS_UXN`) |
| **Unmap / `shm_detach`** | `rt_as_shm_clear()` removes mappings, followed by `as_tlb_flush()` | Backing pages freed or shm ref dropped only after invalidation |
| **Image replacement (`rt_as_exec_install`)** | `as_drop_image(p)` clears user L1 slots and calls `as_tlb_flush()` before freeing old pages; new table installed and `as_tlb_flush()` + `as_sync_icache()` called for exec segments | New image executable only after `as_tlb_flush()` and I-cache sync |
| **Process exit (`rt_proc_exit`)** | Switch exiting task to `rt_mm0_l0`, `as_drop_image(p)` runs `as_tlb_flush()` before `as_pool_free_if_owned()` / `as_l2_free()` / `as_free_asid()` | Pages, L2 slots, and ASID reusable only after `as_drop_image(p)` returns |

## 4. Gate Coverage and Simulator Boundaries

- Historical `4c` gate records (`.work/c1b/logs/result`): Gates `19` (`W^X`), `27`, `30` (IPC + fork isolation), and `68`.
- **Not covered by QEMU TCG**: microarchitectural TLB prefetch/speculation across cores, hardware cache-coherency timing on `tlbi vmalle1is` without real SMP memory buses, and physical silicon ASID width variations beyond the 4-bit (`1..15`) pool used by VM0.
