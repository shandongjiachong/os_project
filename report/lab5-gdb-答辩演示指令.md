# Lab 5 答辩演示指令：基础测试与双 GDB

这份指令按本机 WSL 的路径编写。先演示评分和普通运行，再用 hello 的 getpid() 演示“用户态 ecall → 内核系统调用 → sret 返回用户态”。源码无需修改。

**现场采用手动断点方式。** 按第一至四节完成基础测试、构建和连接，再选择下方的“现场精简版”；第五至八节保留详细过程供查阅。完整的逐行手动操作也可直接查看 [TXT 操作指导](./lab5-双GDB完整手动操作.txt)。

**所有 bash 命令在 WSL 的 Bash 中执行。** 如果当前显示 PS D:\…>，先输入 wsl。代码路径为 /mnt/d/os/lab5_publish/code；宿主 QEMU 固定使用带调试符号的 4.1.1 版本。不要同时运行另一台占用 1234 端口的 QEMU。

## 一、基础实验：评分与运行

在一个 WSL 终端输入：

```bash
cd /mnt/d/os/lab5_publish/code
export PATH="/opt/riscv-elf-toolchains/bin:$PATH"

/home/lab/tools/qemu-4.1.1/riscv64-softmmu/qemu-system-riscv64 --version
riscv64-unknown-elf-gcc --version
riscv64-unknown-elf-gdb --version
```

确认 QEMU 显示 4.1.1，再执行完整评分命令：

```bash
make grade \
  QEMU=/home/lab/tools/qemu-4.1.1/riscv64-softmmu/qemu-system-riscv64 \
  DEFS="-Wno-error=int-conversion -Wno-error=incompatible-pointer-types -O0" \
  GRADE_TMP="$(mktemp -d /tmp/lab5-grade.XXXXXX)"
```

- QEMU 显式指定旧版模拟器，避免使用系统默认的新版 QEMU。
- DEFS 保持本机 GCC 15 的兼容参数。-O0 关闭优化，供 divzero 测试及后续源码调试使用。
- GRADE_TMP 使用新建的唯一目录，避免沿用其他用户或先前运行留下的固定 /tmp/lab5_grade。评分目标会清理这个临时目录。
- 等待出现 Total Score: 130/130。**截图 A：基础评分结果与总分。**
- 此命令只验证课程基础测试；GDB 分支任务还需继续下面的双 GDB 演示。

接着启动默认 exit 用户程序：

```bash
make qemu \
  QEMU=/home/lab/tools/qemu-4.1.1/riscv64-softmmu/qemu-system-riscv64 \
  DEFS="-Wno-error=int-conversion -Wno-error=incompatible-pointer-types -O0"
```

看到以下输出即完成普通运行演示：

```text
exit pass.
all user-mode processes have quit.
init check memory pass.
```

**截图 B：用户程序结果和内存回收检查。** 进入 K> 监视器后，先按 Ctrl+A，松开后按 X 退出 QEMU。这是 QEMU 的键盘快捷键，不是输入字符串“Ctrl+A X”。

## 二、重新构建 GDB 演示用的 hello

继续在原 WSL 终端输入：

```bash
cd /mnt/d/os/lab5_publish/code
make clean
make build-hello \
  QEMU=/home/lab/tools/qemu-4.1.1/riscv64-softmmu/qemu-system-riscv64 \
  DEFS="-Wno-error=int-conversion -Wno-error=incompatible-pointer-types -O0"
ls -l bin/kernel bin/ucore.img obj/__user_hello.out
```

make clean 清理编译产物；重建 hello 避免沿用 exit、cow 或带测试宏的旧镜像。上面三个文件都应存在。GDB 演示期间不要重新编译或运行 make grade，以免镜像与符号表不一致。

以下需要两个 WSL 终端：

| 终端 | 启动的工具 | 观察对象 |
| --- | --- | --- |
| A：宿主 GDB | Linux 的 gdb | QEMU 模拟器 C 源码及模拟的 CPU 状态 |
| B：客体 GDB | riscv64-unknown-elf-gdb | ucore、用户程序及 RISC-V 寄存器 |

## 三、终端 A：用宿主 GDB 启动 QEMU

```bash
cd /mnt/d/os/lab5_publish/code
gdb --quiet --nx --args \
  /home/lab/tools/qemu-4.1.1/riscv64-softmmu/qemu-system-riscv64 \
  -machine virt \
  -display none \
  -monitor none \
  -serial file:lab5-demo-console.log \
  -bios default \
  -device loader,file=bin/ucore.img,addr=0x80200000 \
  -s -S
```

出现 (gdb) 后输入：

```gdb
set pagination off
run
```

-s 开放客体 GDB 的 1234 端口，-S 暂停客体 CPU。终端 A 显示 Continuing… 并等待是正常状态。通过宿主 GDB 直接启动 QEMU，可以检查其源代码，也无需另外 attach 进程。--nx 避免用户级 GDB 配置影响演示。

此处把串口输出写入 lab5-demo-console.log，保证 Ctrl+C 能交给宿主 GDB。不要将这条启动命令换回 -nographic，否则 QEMU 会接管终端输入。双 GDB 界面中不显示启动文字是正常的；若要同时查看串口输出，可另开一个可选 WSL 终端执行 tail -f /mnt/d/os/lab5_publish/code/lab5-demo-console.log。

## 四、终端 B：连接并停在 getpid 的 ecall 前

新开一个 WSL 终端 B：

```bash
cd /mnt/d/os/lab5_publish/code
export PATH="/opt/riscv-elf-toolchains/bin:$PATH"
riscv64-unknown-elf-gdb --quiet --nx bin/kernel
```

出现 (gdb) 后输入：

```gdb
set pagination off
set remotetimeout unlimited
target remote 127.0.0.1:1234
add-symbol-file obj/__user_hello.out
break user/libs/syscall.c:19 if num == 18
set $ubreak = $bpnum
continue
```

加载符号若提示 (y or n)，输入 y。18 是 getpid 调用号，条件断点跳过 putc 等调用。只加载 bin/kernel 时，GDB 不认识用户程序源码，必须 add-symbol-file。

断下后，输入以下整段 GDB 命令。while 后的 > 是 GDB 自己显示的提示符，无需输入：

```gdb
while *(unsigned int *)$pc != 0x00000073
  si
end
set $resume = $pc + 4
disable $ubreak
x/i $pc
info registers pc a0
```

0x00000073 是 ecall 的机器码。循环逐条执行到 ecall 之前，不执行 ecall 本身；它也适用于刚好已经停在 ecall 的情况。$resume 记录预期用户返回地址。disable 禁用已完成任务的断点，避免后续重复触发。

预期当前指令为 ecall，a0 为 18（十六进制 0x12）。**截图 1：用户 ecall 指令、PC 与调用号。** 暂时不要继续终端 B。

## 现场精简版：只展示四个画面

本路线已在本机双 GDB 实测通过。接第四节：终端 B 已停在 getpid 的 ecall 前，$resume 和 $ubreak 已设置，用户断点已禁用；终端 A 仍在运行 QEMU。不要从详细版中途切换到本路线。

### 画面 1：用户发起系统调用（终端 B）

第四节末尾的 x/i $pc、info registers pc a0 已经显示这个画面。讲一句：

> 当前在用户程序里，即将执行 ecall；a0=18，表示请求 getpid 系统调用。

### 画面 2：QEMU 接收用户态异常（终端 A）

终端 A 按 Ctrl+C，输入：

```gdb
break riscv_cpu_do_interrupt if cs->exception_index == 8 && ((RISCVCPU *)cs)->env.priv == 0 && ((RISCVCPU *)cs)->env.gpr[10] == 18
set $ebreak = $bpnum
continue
```

终端 B 输入一条：

```gdb
si
```

切到终端 A，断下后输入：

```gdb
set $qenv = &((RISCVCPU *)cs)->env
set $qresume = $qenv->pc + 4
p cs->exception_index
p $qenv->priv
p/x $qenv->pc
```

预期显示原因 8、priv=0、原用户 PC。讲一句：

> QEMU 收到 U 态 ecall 异常，随后按 medeleg 委托给 S 态，保存 sepc、scause，跳到 stvec 指向的内核入口。

仍在终端 A，把返回断点提前设置好并继续：

```gdb
disable $ebreak
break helper_sret if env == $qenv && env->sepc == $qresume && env->scause == 8
set $sbreak = $bpnum
continue
```

### 画面 3：QEMU 准备执行 sret（终端 A）

终端 B 的 si 完成后，输入：

```gdb
tbreak *$resume
continue
```

tbreak 是一次性断点，设在预期用户返回地址。客体运行内核处理系统调用时，终端 A 会先停在 helper_sret；此时终端 B 等待，切回终端 A 输入：

```gdb
p env->priv
p/x env->sepc
p/d ((env->mstatus >> 8) & 1)
p env->gpr[10]
```

预期 priv=1（S 态）、SPP=0（目标为 U 态）、sepc 为 ecall 地址加 4、a0 为 PID。讲一句：

> 内核已经处理完 getpid，返回值在 a0。QEMU 正模拟 sret，按 SPP 返回 U 态，并从 sepc 继续执行。

然后终端 A 输入：

```gdb
disable $sbreak
continue
```

### 画面 4：用户收到返回值（终端 B）

终端 B 会停在刚才设置的一次性断点，输入：

```gdb
x/i $pc
info registers pc a0
p $pc == $resume
```

预期位于用户 ecall 的下一条指令，a0 为 PID，地址比较结果为 1。讲一句：

> 已返回用户程序，PC 越过了 ecall，a0 由调用号 18 变成了返回的 PID。

**到此结束双 GDB 演示，按第九节退出即可。** TCG 只需口头补充：QEMU 先翻译客体指令，ecall 产生异常路径，sret 调用返回处理 helper；详细代码和调用栈放在报告。

<details>
<summary>第五至八节：展开查看详细调试过程，现场精简演示无需执行</summary>

## 五、观察 QEMU 如何处理 ecall

### 5.1 终端 A 按 Ctrl+C，然后输入

```gdb
break riscv_cpu_do_interrupt if cs->exception_index == 8 && ((RISCVCPU *)cs)->env.priv == 0 && ((RISCVCPU *)cs)->env.gpr[10] == 18
set $ebreak = $bpnum
continue
```

此断点筛选 U 态的 getpid ecall，排除时钟中断等事件。整条 break 命令输入在同一行。

### 5.2 终端 B 输入

```gdb
si
```

客体 GDB 可能继续等待，因为宿主 GDB 会把 QEMU 暂停。此时切回终端 A。

### 5.3 终端 A 断下后输入

```gdb
set $qenv = &((RISCVCPU *)cs)->env
set $qresume = $qenv->pc + 4
p cs->exception_index
p $qenv->priv
p/x $qenv->pc
p/x $qenv->stvec
p/x $qenv->medeleg
bt 3
disable $ebreak
```

预期 exception_index=8，priv=0（U 态），pc 等于截图 1 的 ecall 地址。这里从参数 cs 取得 CPU 状态，避免直接查看尚未初始化或被优化的局部变量 env。

**截图 2：QEMU 异常入口、用户 PC、异常原因与调用栈。** 可在源代码中讲解：QEMU 检查 medeleg，将异常交给 S 态，设置 sepc、scause 和中断状态，再把 PC 设为 stvec 指向的入口。

然后终端 A 输入：

```gdb
continue
```

终端 B 的 si 才会完成。后续只要宿主 GDB 停住，客体 GDB 等待都属于正常情况。

## 六、终端 B：展示内核分发及返回值

在终端 B 输入：

```gdb
break kern/syscall/syscall.c:syscall
set $kbreak = $bpnum
continue
p current->pid
p current->tf->cause
p current->tf->gpr.a0
set $frame = current->tf
finish
p $frame->gpr.a0
disable $kbreak
```

限定 kern/syscall/syscall.c 是为了与用户库里同名的 syscall 区分。预期 cause=8、调用前 a0=18；finish 执行完内核 syscall 后，$frame->gpr.a0 变成当前 PID（本地运行通常是 2）。此时 TrapFrame 中 epc 已加 4。

**截图 3：内核 syscall 入口及返回的 PID。**

继续输入：

```gdb
break kern/trap/trapentry.S:136
set $rbreak = $bpnum
continue
x/i $pc
info registers pc a0
disable $rbreak
```

当前版本源码第 136 行为 sret，应停在执行前。**截图 4：内核 sret 指令与返回值 a0。**

若以后源码行号变化，先 disassemble __trapret 找到 sret 的实际地址，再使用 break *实际地址；不要照搬旧截图中的地址。

## 七、观察 QEMU 如何处理 sret

### 7.1 终端 A 按 Ctrl+C，然后输入

```gdb
break helper_sret if env == $qenv && env->sepc == $qresume && env->scause == 8
set $sbreak = $bpnum
continue
```

用前面记录的 CPU 和返回地址筛选同一次调用，避免命中首次启动用户程序或其他中断的 sret。

### 7.2 终端 B 输入

```gdb
si
```

### 7.3 终端 A 断下后输入

```gdb
p env->priv
p/x env->sepc
p/x env->mstatus
p/d ((env->mstatus >> 8) & 1)
p env->gpr[10]
bt 3
disable $sbreak
```

预期：

- priv=1：此刻正在 S 态执行 sret。
- sepc 等于截图 1 的 ecall 地址加 4。
- (mstatus >> 8) & 1 即 SPP，为 0，意味着返回 U 态。
- gpr[10] 即 a0，为 getpid 的返回 PID。

**截图 5：QEMU helper_sret 的返回地址、SPP 和 PID。** 讲解 QEMU 读取 sepc、按 SPP 恢复特权级，并更新中断相关状态。

终端 A 输入 continue，让终端 B 的单步完成：

```gdb
continue
```

## 八、终端 B：验证已经返回用户态

```gdb
x/i $pc
info registers pc a0
p $pc == $resume
```

预期 PC 位于用户库 ecall 后的指令，a0 为 PID，最后一条表达式结果为 1。**截图 6：用户态返回地址正确、返回值正确。**

两个 GDB 的 $resume/$qresume 属于各自会话，已经分别在前面保存；不能在另一个 GDB 中直接使用对方的变量。

</details>

## 九、退出

先在终端 B：

```gdb
delete breakpoints
detach
quit
```

再到终端 A 按 Ctrl+C：

```gdb
kill
quit
```

kill 如提示确认则输入 y。此处终止的是被宿主 GDB 启动的 QEMU 进程。

## 十、答辩讲解要点

1. 用户将调用号 18 放入 a0，ecall 触发用户环境调用异常。
2. QEMU 模拟硬件，依据 medeleg 委托到 S 态，保存 sepc/scause、跳到 stvec。
3. ucore 保存 TrapFrame，epc 加 4，分发 getpid 并把 PID 写入 a0。
4. 内核恢复现场并执行 sret；QEMU 的 helper_sret 按 SPP 回到 U 态，PC 回到 sepc。
5. TCG 把客体指令翻译为宿主执行的操作。QEMU 4.1.1 中 trans_ecall() 生成异常路径，trans_sret() 生成 helper_sret() 调用。

相关 QEMU 文件：

```text
/home/lab/tools/qemu-4.1.1/target/riscv/insn_trans/trans_privileged.inc.c
/home/lab/tools/qemu-4.1.1/target/riscv/cpu_helper.c
/home/lab/tools/qemu-4.1.1/target/riscv/op_helper.c
```

## 十一、常见故障

| 现象 | 操作 |
| --- | --- |
| Ignoring packet error，客体 GDB 超时 | 在连接前输入 set remotetimeout unlimited；宿主暂停时让终端 A continue 后再等终端 B |
| make grade 的临时目录权限错误 | 使用本页完整 GRADE_TMP 命令；不要再用固定的 /tmp/lab5_grade |
| 新版 QEMU 固件输出后无进展 | 确认使用本页指定的 4.1.1 绝对路径 |
| 1234 端口被占用 | 先退出自己上次的 QEMU/GDB 会话，再按第三节启动；不要同时跑 make debug 和本页 QEMU |
| 找不到 user/libs/syscall.c | 先构建 hello，并 add-symbol-file obj/__user_hello.out |
| QEMU 源码路径无法定位 | 若 GDB 提示旧编译路径，在宿主 GDB 使用 set substitute-path 旧源码根目录 /home/lab/tools/qemu-4.1.1 |
| 暂停在旧断点，另一端一直等 | 检查是否已按文档 disable 旧断点；info breakpoints 查看断点状态 |
| 宿主 Ctrl+C 后提示 syscall_cancel.S 找不到 | 这是 Linux C 库源码缺失提示；继续输入本页的 QEMU 断点命令即可，不影响模拟器源码断点 |
| 手动输入 while 后看到 > | 按第四节继续输入 si 和 end，这是 GDB 等待多行命令 |
| Bash 提示命令找不到 | 确认正在 WSL、已设置工具链 PATH；反斜杠后不要添加空格 |

## 十二、本次验证记录

本文件的基础评分、默认 exit 运行和双 GDB 操作在当前源码的测试副本中验证，使用同一套工具和参数。测试不改课程断言；正式操作时按上文进入 lab5_publish/code。

本次实测均通过：

| 检查 | 实际结果 |
| --- | --- |
| 完整 make grade 命令 | Total Score: 130/130 |
| 指定 QEMU 的 make qemu | exit pass.、init check memory pass. |
| 客体 getpid ecall 前 | PC=0x800172，a0=18 |
| QEMU 异常入口 | exception_index=8，priv=0 |
| ucore 系统调用处理 | TrapFrame 的 a0 从 18 变为 2 |
| QEMU helper_sret | priv=1，sepc=0x800176，返回值 a0=2 |
| 客体返回后 | PC=0x800176，a0=2，$pc == $resume 为 1 |

地址与 PID 只是当前镜像的实测值，重新编译后以本次 GDB 输出为准，命令通过记录变量跟踪地址。

原始记录：[基础评分](./logs/lab5-demo-grade.log)、[默认程序运行](./logs/lab5-demo-qemu-exit.log)、[宿主 GDB](./logs/lab5-demo-host-gdb.log)、[客体 GDB](./logs/lab5-demo-guest-gdb.log)。
