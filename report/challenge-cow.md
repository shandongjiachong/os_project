# Lab 5 Challenge：Copy on Write 设计与验证

负责人：2411259-成钧翔

## 目标与实现范围

普通 `fork` 会立即复制父进程的用户页。本扩展让父子进程在创建时共享物理页，只有写入共享页的进程才获得私有副本。用户程序仍通过各自的页表访问内存；`CLONE_VM` 共享同一个地址空间时沿用原有语义，不进入本扩展的复制路径。

核心实现位于 `code/kern/mm/mmu.h`、`pmm.c`、`vmm.c`、`kern/trap/trap.c` 和 `kern/process/proc.c`。`PTE_COW` 使用 RISC-V 页表项的软件保留位，表示“逻辑上可写、硬件上暂时只读”。`copy_range_cow()` 在 `fork` 时共享页框并增加引用计数，把原来可写的父子页表项都改为 `PTE_W=0, PTE_COW=1`。原本真正只读的页保持只读，绝不设置 `PTE_COW`。

用户写共享页触发 store page fault。异常处理仅对用户态、具有 `PTE_COW` 标记且落在可写 VMA 的页调用 `cow_make_writable()`：引用计数大于 1 时分配新页并复制 4096 字节，替换当前进程的映射；引用计数等于 1 时直接恢复写权限。成功后不推进 `sepc`，让 `sret` 重试原写指令。分配失败保持页表项和引用计数不变，异常沿原有退出路径处理。

内核写回用户地址时也必须处理 COW。`do_wait()` 通过 `copy_to_user()` 写退出码；该函数在关中断的临界区内重新检查目标页表项，逐页解除 COW，再以新的页框地址写入。`user_write_check()` 同时检查 VMA 与实际映射，拒绝未映射页和真正只读页。这避免内核借助直接映射绕过用户页表的写保护。

## 状态与转换

一个“进程虚拟页映射”的状态由页表位和物理页引用计数共同决定：

| 状态 | 页表项 | 物理页引用计数 | 含义 |
| --- | --- | --- | --- |
| W：独占可写 | `PTE_W=1, PTE_COW=0` | 通常为 1 | 普通写入无需缺页 |
| S(n)：共享待复制 | `PTE_W=0, PTE_COW=1` | n≥2 | 用户写入会触发 COW |
| E：独占待恢复 | `PTE_W=0, PTE_COW=1` | 1 | 其他映射已释放，可原地恢复写权限 |
| R：真正只读 | `PTE_W=0, PTE_COW=0` | ≥1 | 写入非法，不得因 COW 变为可写 |
| U：未映射 | `PTE_V=0` 或无页表项 | 不适用 | 本实验不进行按需调页 |

`W --fork--> S(2)`；`S(n) --fork--> S(n+1)`。在 `S(n)` 中写入时，写入者获得一张新页并进入 `W`，旧页剩余映射处于 `S(n-1)` 或 `E`。`E --写入--> W` 不分配新页。`S(n) --退出/解除映射--> S(n-1) 或 E`，最后一个引用释放时页框归还分配器。`R --写入--> 异常退出`。`S(n) --新页分配失败--> S(n)`，旧映射不变。

`fork` 建立子进程映射时先增加共享页引用，再改父进程的写位。如果后续页表分配失败，子进程的部分映射由退出清理路径撤销；父进程可能暂时留在 `E`，下一次写入会原地恢复，数据不会丢失。

```mermaid
stateDiagram-v2
    W --> S: fork，共享页并去掉写位
    S --> S: 再次 fork，引用数增加
    S --> W: 写缺页，复制出私有页
    S --> E: 其他映射退出，引用数变为 1
    E --> W: 写缺页，原地恢复写位
    S --> S: 分配失败，原映射不变
    R --> R: fork，仍为真正只读
    R --> [*]: 非法写入，进程退出
```

## Dirty COW 类似错误的模拟与处理

[Dirty COW 项目说明](https://dirtycow.ninja/)将 CVE-2016-5195 描述为 Linux 内核在处理私有只读映射的 COW 解除过程中出现的竞争条件，可能让用户写到本应只读的底层页。本实验的 ucore 没有 Linux 的 `get_user_pages` 等相同路径，因此测试**不声称复现该 CVE 本身**。

这里用确定性的交错步骤模拟同类危险：

1. 保存一个物理页的内核直接映射别名，之后再执行 `fork`，让该页变为共享只读。如果内核沿用保存的别名直接写，两个进程都会看见修改。这证明用户 PTE 的只读位不会约束内核直接映射。
2. 测试代码只在 `LAB5_COW_TEST` 下执行这次故意错误的写入，随后恢复测试字节。生产路径不提供这种原始写接口。
3. 修复路径在每次内核写回时重新检查 VMA、PTE 和 COW 标记；需要复制时先建立私有页，再取得当前 PTE 指向的页框写入。对真正只读页直接拒绝。即使先前检查通过、期间又有一次 `fork`，仍按最新映射处理。

本实验运行在单核 QEMU 配置中，临界区通过关闭本 CPU 中断保护页表修改。该实现不包含多核页表锁、跨核 TLB shootdown 或 Linux 的完整竞争环境；若扩展到多核，需要再加入这些同步机制。

## 测试用例与结果

| 用例 | 检查点 | 结果 |
| --- | --- | --- |
| `fork` 共享 | 父子 PTE 均为 COW，指向同一物理页，引用计数为 2 | PASS |
| 分配失败 | 模拟无空闲页，解除 COW 返回 `-E_NO_MEM`，PTE 和引用计数不变 | PASS |
| 共享页写入 | 写入者得到独立页，另一进程数据不变 | PASS |
| 独占页写入 | 其他引用退出后原地恢复写位，无额外分配 | PASS |
| 跨页内核写回 | 写入两页边界，父进程数据不变；未映射页拒绝写入 | PASS |
| 错误别名模拟 | 不安全直接映射可改到共享页；安全写回拒绝真正只读页 | PASS |
| 过期检查交错 | 保存页框别名后再次 `fork`；安全写回重新验证并拆页 | PASS |
| 用户进程多页隔离 | 父子轮流改写六个页面，各自读回自己的值 | PASS |
| 等待退出码写回 | `waitpid` 在 COW 页上写退出码，嵌套 `fork` 的另一映射不受影响 | PASS |
| 真正只读页 | 用户写入触发异常，进程以 `-E_KILLED` 退出，原字节不变 | PASS |
| 资源回收 | 进程退出后页引用计数与空闲内存恢复 | PASS |
| 原有 Lab 5 回归 | 课程 `make grade` 的全部基础测试 | 130/130 |

运行环境为 WSL、RISC-V 交叉工具链、QEMU 4.1.1。因本机 GCC 15 对旧代码有指针类型警告，并且 `divzero` 在 `-O2` 下受编译优化影响，使用以下测试参数：

```sh
cd /mnt/d/os/lab5_publish/code
make build-cow DEFS="-Wno-error=int-conversion -Wno-error=incompatible-pointer-types -O0 -DLAB5_COW_TEST"
qemu-system-riscv64 -machine virt -nographic -bios default \
  -device loader,file=bin/ucore.img,addr=0x80200000
make grade DEFS="-Wno-error=int-conversion -Wno-error=incompatible-pointer-types -O0 -DLAB5_COW_TEST"
```

在 QEMU 中看到 `cow pass.` 和 `init check memory pass.` 即完成挑战测试；使用 `Ctrl+A`、`X` 退出 QEMU。完整输出见 [COW 运行日志](./logs/lab5-cow-qemu.log) 与 [Lab 5 回归评分日志](./logs/lab5-cow-grade.log)。COW 自检只在 `LAB5_COW_TEST` 下运行；普通启动不执行故意不安全的模拟步骤。
