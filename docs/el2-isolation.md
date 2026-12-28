<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 Julian Chu -->

# EL2 Stage-2 Permissions, Exception Attribution, and Resource Isolation

This document consolidates the architecture contracts for A1a (`stage2.c` / `mm.h`), A1b (`exc_policy.h` / `vectors.S` / `exceptions.c`), and A2c (`resource_policy.h` / `vcpu.c` / `vm_life.c`).

## 1. Stage-2 Descriptor Attributes (A1a)

Per Arm DDI 0487 D8.4.2 (Stage-2 direct permissions), `hypervisor/arch/arm64/include/mm.h` defines `XN[1:0]` at bits `[54:53]`:

- `0b00` (`S2_DESC_XN_NONE`): executable at EL1 and EL0.
- `0b10` (`S2_DESC_XN_ALL`): execute-never at EL1 and EL0 when `FEAT_XNX` is implemented, and satisfies bit 53 `RES0` + bit 54 `XN=1` when `FEAT_XNX` is not implemented.

| Mapping Type | Source in `stage2.c` | Descriptor Macro | Level / Granule | `XN[54:53]` | Notes |
| --- | --- | --- | --- | --- | --- |
| Emulated device (`S2_ATTR_EMULATED`) | skipped in `stage2_build_ipa` | unmapped (`0`) | none | n/a | Accesses trap to EL2 (`mmio_dispatch`) |
| Mapped device (`S2_ATTR_DEVICE`) | `dev[]` loop | `DSC_PAGE(cur_pa, d->attr) \| DSC_XN` | L3 4 KiB page | `0b10` | Non-executable at EL1 and EL0; `RES0`-clean without `FEAT_XNX`; non-inner-shareable device attr |
| Normal guest RAM (`S2_ATTR_NORMAL`) | `mem[]` loop | `DSC_MAP(cur_pa, r->attr)` | L1 1 GiB or L2 2 MiB block | `0b00` | Executable, inner-shareable (`DSC_SH_INNER`), `S2AP=0b11`, `AF=1` |

On teardown (`stage2_destroy`), every allocated L3, L2, and PGD pool page is zeroed (`s2_pool_free_locked`) before returning its slot to `s2_pool_bitmap`. Rebuilt domains start from freshly zeroed tables with the same descriptor rules. Note that Gate `02` checks EL2 Stage-1 `W^X` and does **not** substitute for runtime Stage-2 device-page execution checks.

## 2. EL2 Exception Attribution Matrix (A1b)

The entire `eshine-os` architecture (EL2 hypervisor, VM0 RTOS, guest ABI, and all guests across EL2, EL1, and EL0) is strictly **AArch64-only** and does **not** support AArch32 execution at any privilege level, regardless of `ID_AA64PFR0_EL1`. The AArch32 checks below exist solely as **fail-closed fault containment** (retiring any misbehaving guest to `VM_DEAD`), not as AArch32 support.

`hypervisor/kernel/include/exc_policy.h` defines all 16 vector slots (`VBAR_EL2 + slot * 0x80`). Lower-EL support matrix (Arm DDI 0487 D1.10.2):

- **EL1 AArch64**: supported (`HCR_EL2.RW=1`).
- **EL0 AArch64**: supported.
- **EL1 AArch32**: unsupported (prevented by `HCR_EL2.RW=1`).
- **EL0 AArch32**: unsupported even if `ID_AA64PFR0_EL1.EL0 == 2`.

When `HCR_EL2.RW=1`, exceptions taken from AArch32 EL0 enter EL2 via the **Lower-EL AArch64** slots (`0x400` sync, `0x480` IRQ, `0x580` SError) with `SPSR_EL2.M[4] == 1` (`EXC_SPSR_AARCH32`). `el1_sync`, `el2_irq_guest`, and `el1_serror` check `exc_spsr_is_aarch32()` and route such guests to `el1_a32_fault` / `err_guest_fatal(v, ERR_UNSUPPORTED_EXEC)` with `[EXC-A32]` diagnostics. Slots `0x600`/`0x680`/`0x780` remain wired as defense-in-depth if `HCR_EL2.RW == 0`.

| Slot Range | Vector Class | Owner | Disposition | Reads `ESR`/`FAR` |
| --- | --- | --- | --- | --- |
| `0..3` | Current EL2, `SP_EL0` | `EL2` | Sync diag (`0`) / fatal (`1..3`) | Sync: ESR+FAR; SError: ESR; IRQ/FIQ: none |
| `4..7` | Current EL2, `SP_ELx` | `EL2` | Sync (`4`), IRQ (`5`), fatal (`6..7`) | Sync: ESR+FAR; SError: ESR; IRQ/FIQ: none |
| `8` | Lower AArch64 Sync | `GUEST` (or `EL2` fatal if `!cur_vcpu`) | `el1_sync`; if `SPSR.M[4]==1` -> `ERR_UNSUPPORTED_EXEC` | ESR+FAR |
| `9` | Lower AArch64 IRQ | `GUEST` (or `EL2` fatal if `!cur_vcpu`) | `el2_irq_guest`; if `SPSR.M[4]==1` -> `ERR_UNSUPPORTED_EXEC` | none |
| `10` | Lower AArch64 FIQ | `EL2` | Fatal (`HCR_EL2.FMO == 0`, unrouted) | none |
| `11` | Lower AArch64 SError | `GUEST` (or `EL2` fatal if `!cur_vcpu`) | `el1_serror`; if `SPSR.M[4]==1` -> `ERR_UNSUPPORTED_EXEC` | ESR only |
| `12, 13, 15` | Lower AArch32 Sync / IRQ / SError | `GUEST` (or `EL2` fatal if `!cur_vcpu`) | `ERR_UNSUPPORTED_EXEC` (defense-in-depth) | Sync: ESR+FAR; SError: ESR; IRQ: none |
| `14` | Lower AArch32 FIQ | `EL2` | Fatal (`HCR_EL2.FMO == 0`, unrouted) | none |

`ERR_UNSUPPORTED_EXEC` is appended at value `9` to preserve existing `err_class` encodings (Gate `61` CRC32 pins `ERR_VWDG_TIMEOUT=3`). Because AArch32 is unsupported architecture-wide, AArch32 execution is out of scope for runtime acceptance; VM1 retains optional fault-injection commands (`a32sync`, `a32irq`) only to exercise the fail-closed path on CPUs advertising `ID_AA64PFR0_EL1.EL0 == 2`. Gate `57` covers SMC trap denial on AArch64 guests.

## 3. Extension Trap Policy and Memory Retention (A2c)

### Extension Controls (`CPTR_EL2_GUEST`, `MDCR_EL2_GUEST`)

| Extension | Policy | Trap Bits | Scrub on Retire | Compatibility Boundary |
| --- | --- | --- | --- | --- |
| FPSIMD | `RES_POLICY_SUPPORTED_CTXSW` | `CPTR_EL2.TFP=0`, `TCPAC=0` | Yes (`vcpu_scrub_private`) | Context-switched per vCPU |
| Debug | `RES_POLICY_VIRTUALIZED` | `MDCR_EL2.TDA=1` | Yes (`vcpu_scrub_private`) | `MDSCR_EL1` virtualized per vCPU |
| PMU | `RES_POLICY_UNTRAPPED_INERT` | `MDCR_EL2.HPMN=0`, `TPM=0`, `TPMCR=0` | No | Kept untrapped so `PMCR_EL0` ID reads stay compatible with **Gate 50**. Enabling `MDCR_EL2_GUEST_STRICT_PMU` (`TPM\|TPMCR`) is an opt-in compatibility change requiring separate approval. |
| SVE | `RES_POLICY_DISABLED_TRAPPED` | `CPTR_EL2.TZ=1` | No | Trapped to EL2 (`RES1` when `FEAT_SVE` absent) |
| Trace | `RES_POLICY_DISABLED_TRAPPED` | `CPTR_EL2.TTA=1` | No | Trapped to EL2 |

`vcpu_init()` and `vcpu_run()` program `CPTR_EL2_GUEST` / `MDCR_EL2_GUEST`, and `_Static_assert`s in `vcpu.c` enforce the trap invariants at compile time.

### Memory Sanitization and Retention Classes

| Class | Same-Domain Reboot | Cross-Owner Reuse | ACL Revoke / Peer Exit | Diag Read |
| --- | --- | --- | --- | --- |
| `RES_MEM_PRIVATE_RAM_INPLACE` (4c `rtos.bin`, `guest2.bin`) | Retain image, scrub EL2 state | Full scrub before handoff | Retain image, scrub EL2 state | Invalid |
| `RES_MEM_PRIVATE_RAM_RELOADABLE` (source-backed Linux RAM, DTB slack, Stage-2 pool, private vCPU/dev state) | Reload source, scrub state | Full scrub before handoff | Full scrub before handoff | Invalid |
| `RES_MEM_EXPLICIT_SHARED` (`PLAT_XVM_SHM_PA`) | Retain contents, unmap only | Full scrub before handoff | Retain contents, unmap only | Invalid |
| `RES_MEM_RETAINED_DIAG` (`.reboot_record`) | Retain persistent | Retain persistent | Retain persistent | Retain persistent |

`vm_scrub_private_state()` zeroes all `vcpu` structs (`vcpu_scrub_private`), wake retry counters, `vgic`, `vuart`, `virtio*`, FRT accounting, and VM memory/device descriptor arrays on teardown without erasing `PLAT_XVM_SHM_PA`, `.reboot_record`, lifetime counters, or in-place preloaded guest RAM.
