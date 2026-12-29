<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 Julian Chu -->
# 第三方组件

以 [manifest.yaml](manifest.yaml) 为准。用 `python3 tools/deps/bundled.py ledger` 生成两条标记之间的表格。

<!-- generated -->
| Component | Version | License | Location | Purpose |
|---|---|---|---|---|
| musl | 1.2.5 | MIT | 3rd/musl-1.2.5.tar.gz | Static EL0 libc for VM0 and shared demos |
| busybox | 1.36.1 | GPL-2.0 | external | VM0 shell and both Linux userlands |
| cjson | 1.7.18 | MIT | 3rd/cjson-1.7.18-core.tar.gz | cJSON parser for jsontest |
| zlib | 1.3.1 | Zlib | 3rd/zlib-1.3.1-core.tar.gz | Compression for ztest |
| linux-image | 6.6 | GPL-2.0 | external | VM2 kernel and VM1 base |
| gcc | 13.3.0 | GPL-3.0-with-GCC-exception | external | Cross compiler and runtime objects |
| binutils | 2.42 | GPL-3.0 | external | Cross assembler and linker |
| qemu | 10.2.1 | GPL-2.0 | external | Verification platform |
| linux-rt | 6.6-rt15 | GPL-2.0-only | external | VM1 PREEMPT_RT patch |
| glibc | 2.39 | LGPL-2.1-or-later | external | Linux loader and shared libraries |
<!-- generated -->

## 更新和验证

- 入仓前核对来源、版本和上游声明。保留完整 musl。cJSON 和 zlib 仅保留构建所需文件和随附说明。
- 用 `python3 tools/deps/bundled.py prune cjson INPUT OUTPUT` 重建裁剪包。zlib 同理。更新时先核对原包 SHA-256，再更新文件白名单和裁剪包摘要。
- 外部下载由 [artifacts.json](../tools/artifacts.json) 固定地址及摘要。Linux、RT 补丁和 BusyBox 源码及构建产物留在仓外。glibc 版本为参考环境值，实际版本、库摘要和声明见 full.cpio 内的 /etc/glibc-runtime 和 /etc/glibc-copyright。
- 同步 [NOTICE](../NOTICE)、[REUSE.toml](../REUSE.toml) 和 [上游声明](notices/)，运行 `python3 tools/sbom-check.py`。许可分层见 [LICENSING.md](../LICENSING.md)。
- 设备树的派生依据见各 DTS 文件头。GCC 运行时归属和适用条件见 NOTICE。

## 变更历史

- zlib 1.3.1 完整归档已由 24 个核心文件组成的裁剪包替代，移除未编译的 contrib 目录。
- cJSON 1.7.18 完整归档已由 cJSON.c、cJSON.h 和 LICENSE 替代，移除示例和 Unity 测试依赖。
