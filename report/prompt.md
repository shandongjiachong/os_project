# Lab 工程提示词汇总

## 功能模块一：系统调用、用户态 Trap 返回与进程控制

负责人：2411259-成钧翔。以下四段式提示词根据模块一的实际接口、实现和验证记录整理，可用于从已接入 Lab 2～4 基础功能的 Lab 5 代码起点重新完成该模块。

### [PROMPT] 任务与边界

请在当前 riscv64-ucore Lab 5 工程中实现“用户程序通过系统调用进入内核，再安全返回用户态”的完整模块，并提供用户进程让出 CPU、发出终止请求和查看页表的接口。直接修改工程文件，保留原有启动、物理内存、调度和中断基础逻辑。

可修改范围仅限：

1. `code/kern/syscall/syscall.c`：系统调用封装、分发表及 `syscall()`。
2. `code/kern/trap/trap.c`：`exception_handler()` 的用户态系统调用/异常分支，以及 `trap()` 返回用户态前的退出与调度检查。
3. `code/kern/trap/trapentry.S`：`RESTORE_ALL` 和回到用户态所需的 `sscratch` 约定；保持 `SAVE_ALL` 的 TrapFrame 布局。
4. `code/kern/process/proc.c`：只补全 `do_yield()`、`do_kill()`。
5. `code/kern/mm/pmm.c`：只补全 `print_pgdir()` 及该功能需要的文件内辅助函数。

保留现有结构体、宏、公开接口签名和 `lab5 functionN` 标记；本模块负责的占位注释将 `YOUR CODE` 替换为 `2411259`。不实现或重写 `load_icode`、`do_execve`、`do_fork`、`do_wait`、`do_exit`、`copy_mm` 等其他模块的函数，不改测试断言，也不加入 COW Challenge。允许在上述文件中增加 `static` 辅助函数。

交付时列出修改文件、关键控制流、验证命令和实际结果。A 模块可先通过独立测试夹具验证；完整 `make grade` 需待用户程序装载和进程复制/退出模块接入后再运行。遇到链接缺失时指出缺失依赖，不以修改其他模块来掩盖问题。

### [RELY] 最小依赖

- 调用号来自 `libs/unistd.h`：`SYS_exit=1`、`SYS_fork=2`、`SYS_wait=3`、`SYS_exec=4`、`SYS_yield=10`、`SYS_kill=12`、`SYS_getpid=18`、`SYS_putc=30`、`SYS_pgdir=31`。`libs/riscv.h` 定义 `CAUSE_USER_ECALL=8`；用户态执行 `ecall` 后，返回地址必须越过该 4 字节指令。
- `struct trapframe` 含 `gpr`、`status`、`epc`、`tval`、`cause`。`gpr.a0` 是系统调用号及返回值，`gpr.a1`～`gpr.a5` 是参数，`gpr.sp` 是被打断时的栈指针。`current->tf` 指向当前 TrapFrame。
- `struct proc_struct` 的相关字段为 `pid`、`mm`、`tf`、`flags`、`state`、`wait_state`、`need_resched`；可调用 `find_proc`、`wakeup_proc`、`schedule`。`PF_EXITING` 表示待退出，`WT_INTERRUPTED` 表示睡眠可被中断。`idleproc` 和 `initproc` 不可作为普通 kill 目标。
- 已声明的进程接口为 `do_exit(int)`、`do_fork(uint32_t, uintptr_t, struct trapframe *)`、`do_wait(int, int *)`、`do_execve(const char *, size_t, unsigned char *, size_t)`、`do_yield(void)`、`do_kill(int)`。用户指针校验使用 `user_mem_check(mm, addr, len, write)`；错误码使用现有的 `-E_INVAL`、`-E_KILLED`。
- `SAVE_ALL` 保存 32 个通用寄存器和 `sstatus/sepc/stval/scause`；`RESTORE_ALL` 必须按同一偏移恢复。`SSTATUS_SPP` 决定 `sret` 返回 U 态还是 S 态。`sscratch=0` 表示当前在内核栈；返回 U 态前应将下次 Trap 使用的内核栈指针放入 `sscratch`。
- `print_pgdir()` 使用现有 Sv39 页表、`satp`、`PTE_V/R/W/X/U`、`PTE_ADDR`、`KADDR`、`PGSIZE`、`PGSHIFT` 和 `NPTEENTRY`。当前页表项只有有效位而无 R/W/X 位时是下级页表；有 R/W/X 位时是叶映射。

以上名称以工程头文件为准；不得按其他 ucore 版本猜测寄存器约定或改动页表位定义。

### [GUARANTEE] 对外交付

| 位置 | 必须完成的接口或路径 | 对外约定 |
| --- | --- | --- |
| `kern/syscall/syscall.c` | `void syscall(void)` 及九个系统调用封装 | 调用号和参数来自当前 TrapFrame；返回值写回 `gpr.a0` |
| `kern/trap/trap.c` | `void exception_handler(struct trapframe *tf)`、用户态 `trap()` 收尾 | 用户 `ecall` 分发；其他用户异常退出；返回前处理 `PF_EXITING`、`need_resched` |
| `kern/trap/trapentry.S` | `RESTORE_ALL`、`__trapret` 的 `sret` 路径 | 恢复寄存器与 CSR，按 `SPP` 返回正确特权级 |
| `kern/process/proc.c` | `int do_yield(void)`、`int do_kill(int pid)` | 保持 `proc.h` 公开签名 |
| `kern/mm/pmm.c` | `void print_pgdir(void)` | 只读遍历当前页表，不创建或释放映射 |

可以添加文件内 `static` 辅助函数；不得改变其他模块提供的 `do_fork/do_execve/do_wait/do_exit` 语义。

### [SPECIFICATION] 可验证行为

**1. 系统调用分发。** 从 `current->tf->gpr.a0` 读取调用号，先检查表索引是否越界或表项为空；无效调用将 `-E_INVAL` 写回 `gpr.a0`，不得访问表外内存。有效调用把 `a1`～`a5` 按顺序传给对应封装，将封装的有符号返回值写回 `gpr.a0`。`exit/fork/wait/exec/yield/kill/getpid/putc/pgdir` 的行为分别对应现有进程或控制台接口。`fork` 将当前用户栈指针与 TrapFrame 传给 `do_fork(0, …)`；`getpid` 返回当前 PID；`putc` 输出一个字符；`pgdir` 调用页表打印函数。`wait` 的非空退出码地址须允许写，`exec` 的名称和镜像范围须允许读；校验失败返回 `-E_INVAL`，不能调用下层处理函数。

**2. Trap 与异常。** 对用户态 `ecall`，先将 `tf->epc` 加 4，再调用 `syscall()`，确保返回后继续执行 `ecall` 下一条指令。其他用户异常保留现场供诊断，并以 `-E_KILLED` 终止当前进程；不得把所有异常都当成系统调用。保留既有内核态异常和时钟中断的处理路径。`trap()` 临时将 `current->tf` 指向本次现场，分发后恢复旧指针；仅在从用户态返回时检查 `PF_EXITING` 和 `need_resched`，分别执行退出或调度。

**3. 异常返回。** `RESTORE_ALL` 先根据保存的 `sstatus.SPP` 判断返回级别：返回 U 态时向 `sscratch` 写内核栈顶，返回 S 态时保持 `sscratch=0`。随后恢复 `sstatus`、`sepc` 与通用寄存器，最后恢复 `sp` 并执行 `sret`。用户栈不能被误用为内核栈；连续 `ecall` 后寄存器和栈仍需正确。

**4. 进程控制。** `do_yield()` 设置当前进程 `need_resched=1` 并返回 0，实际切换由 Trap 收尾完成。`do_kill(pid)` 在受中断保护的状态更新区查找目标：不存在、`idleproc`、`initproc` 或僵尸目标返回 `-E_INVAL`；已经标记退出返回 `-E_KILLED`；其余目标设置 `PF_EXITING`，若处于可中断等待则唤醒，并返回 0。调用者不得直接释放目标 PCB 或内核栈。

**5. 页表输出。** `print_pgdir()` 从 `satp` 取当前 Sv39 根页表物理地址，逐级遍历有效项，区分下级表与叶项，输出虚拟地址范围、物理地址和权限；正确展示高半区内核虚拟地址与大页叶项。遍历过程中不能分配、修改或释放页表。

**6. 验收。** A 模块独立测试至少覆盖无效调用号、参数顺序、负返回值、用户指针拒绝、`fork` 分发、`kill` 标记及唤醒、`yield`、`pgdir`、连续用户态 `ecall` 与用户异常退出。记录独立验证结果，并明确其不等同于完整 Lab 5 评分；与其余模块联调后再运行 `make grade`，检查 `hello`、`yield`、`badarg`、`exit` 等用户程序。

---



## 功能模块二：创建加载首个用户进程

负责人：2413551-李睿   AI 工具：VS Code 内置 Copilot（底层模型 deepseek_v4_flash）

````

## [PROMPT]

**任务**：修改 `code/kern/process/proc.c`，实现「从内核线程启动到第一个用户程序在用户态运行」的完整功能链，包括内核启动线程的改造、用户进程的镜像装载、地址空间替换、用户态返回上下文构造，以及父进程对子进程退出的等待与回收。

本任务只涉及一个文件，但其中的函数分属同一条启动链，必须一起实现：

- `kern/process/proc.c`：新增 `load_icode`、`do_execve`、`kernel_execve`、`user_main`、`do_wait`，并把 `init_main` 从 Lab4 的内核线程版本改造成 Lab5 的用户程序启动版本；`alloc_proc` 与 `kernel_thread` 需要核对是否满足用户进程需求，只在确有缺失时补全。

**操作要求**：

- 你必须在项目中修改实际文件，而不是仅展示代码片段。
- 保留文件中的现有代码、现有注释和所有 `lab5` 标记；只在标记位置及其相邻位置补全，不要删除或重写既有的 Lab4 逻辑。
- 本次任务负责人的学号姓名是 `2413551-李睿`。凡是由你补全的位置，原注释中的 `YOUR CODE` 字样必须替换为 `2413551-李睿`，`lab5 functionN` 前缀保持原样。
- 目标文件中的 `//lab5 function2 YOUR CODE` 与 `//lab5 function2 YOUR CODE`（`init_main` 之前）是本模块的插入位置；`do_wait` 可以放在 `do_execve` 之后，但必须属于本次交付。
- 禁止修改：`kern/trap/trap.c`、`kern/trap/trapentry.S`、`kern/syscall/syscall.c`、`kern/schedule/sched.c`、`kern/mm/pmm.c`、`kern/mm/vmm.c`、`kern/process/proc.h`。
- 禁止实现：`do_exit`、`do_yield`、`do_kill`、`copy_mm`、`copy_thread`、`do_fork` 的流程改造。这些属于模块三/四，本任务只允许调用它们。
- 新增函数只允许是 `static`，不得改变 `proc.h` 中已有的公开接口签名；允许新增模块内部使用的 `static` 辅助函数、宏和静态变量。

**输出要求**：直接进行文件操作。以本提示词 `[RELY]` 中给出的真实宏、结构体、函数签名为准，不要凭记忆替换名称，不要引入本实验不需要的功能（如文件系统、写时复制、共享地址空间线程）。

---

## [RELY]

### 1. 地址布局与页表宏（`kern/mm/memlayout.h`、`kern/mm/mmu.h`）

```c
#define KSTACKPAGE          2
#define KSTACKSIZE          (KSTACKPAGE * PGSIZE)   // 8192

#define USERTOP             0x80000000
#define USTACKTOP           USERTOP
#define USTACKPAGE          256
#define USTACKSIZE          (USTACKPAGE * PGSIZE)   // 1 MiB
#define USERBASE            0x00200000

#define USER_ACCESS(start, end) \
    (USERBASE <= (start) && (start) < (end) && (end) <= USERTOP)

#define PGSIZE              4096
#define PGSHIFT             12
```

### 2. 特权级与页表项位（`libs/riscv.h`、`kern/mm/mmu.h`、`kern/mm/pmm.h`）

```c
#define SSTATUS_SIE         0x00000002
#define SSTATUS_SPIE        0x00000020
#define SSTATUS_SPP         0x00000100
#define SATP_MODE_SV39      8

#define PTE_V               0x001
#define PTE_R               0x002
#define PTE_W               0x004
#define PTE_X               0x008
#define PTE_U               0x010
#define PTE_USER            (PTE_R | PTE_W | PTE_X | PTE_U | PTE_V)

static inline void flush_tlb(void);          // sfence.vma
// PADDR(kva) / KADDR(pa) / page2kva(page) / page2pa(page) / pte2page(pte)
// proc_run() 中的既有写法：write_csr(satp,
//     (SATP_MODE_SV39 << 60) | (proc->pgdir >> RISCV_PGSHIFT));
```

### 3. 进程控制块（`kern/process/proc.h`）

```c
enum proc_state {
    PROC_UNINIT = 0, PROC_SLEEPING, PROC_RUNNABLE, PROC_ZOMBIE
};

struct proc_struct {
    enum proc_state state;
    int pid;
    int runs;
    uintptr_t kstack;
    volatile bool need_resched;
    struct proc_struct *parent;
    struct mm_struct *mm;
    struct context context;
    struct trapframe *tf;
    uintptr_t pgdir;          // 在 proc_run 中被直接用于填写 satp，必须是页表物理地址
    uint32_t flags;
    char name[PROC_NAME_LEN + 1];
    list_entry_t list_link;
    list_entry_t hash_link;
    int exit_code;
    uint32_t wait_state;
    struct proc_struct *cptr, *yptr, *optr;
};

#define PF_EXITING          0x00000001
#define WT_CHILD            (0x00000001 | WT_INTERRUPTED)
#define WT_INTERRUPTED      0x80000000
```

### 4. 中断帧与内核栈（`kern/trap/trap.h`）

```c
struct trapframe {
    struct pushregs gpr;   // 32 个通用寄存器，含 gpr.sp、gpr.a0~a5
    uintptr_t status;      // 保存 sstatus 快照
    uintptr_t epc;         // 保存 sepc 快照
    uintptr_t tval;
    uintptr_t cause;
};
// 内核栈范围：[kstack, kstack + KSTACKSIZE)，内核栈顶通常放 trapframe。
```

### 5. 虚拟内存管理（`kern/mm/vmm.h`）

```c
struct mm_struct {
    list_entry_t mmap_list;
    struct vma_struct *mmap_cache;
    pde_t *pgdir;          // 内核虚拟地址（page2kva 的结果）
    int map_count;
    void *sm_priv;
    int mm_count;
    lock_t mm_lock;
};

#define VM_READ   0x00000001
#define VM_WRITE  0x00000002
#define VM_EXEC   0x00000004
#define VM_STACK  0x00000008

struct mm_struct *mm_create(void);
void mm_destroy(struct mm_struct *mm);
int mm_map(struct mm_struct *mm, uintptr_t addr, size_t len,
           uint32_t vm_flags, struct vma_struct **vma_store);
void exit_mmap(struct mm_struct *mm);
struct vma_struct *find_vma(struct mm_struct *mm, uintptr_t addr);
bool user_mem_check(struct mm_struct *mm, uintptr_t start, size_t len, bool write);
```

### 6. 物理页与页表操作（`kern/mm/pmm.h`）

```c
#define alloc_page()    alloc_pages(1)                            // 注意：这是宏，不是函数

struct Page *alloc_pages(size_t n);
struct Page *pgdir_alloc_page(pde_t *pgdir, uintptr_t la, uint32_t perm);
pte_t *get_pte(pde_t *pgdir, uintptr_t la, bool create);
int page_insert(pde_t *pgdir, struct Page *page, uintptr_t la, uint32_t perm);
void *page2kva(struct Page *page);                                // pmm.h 内联函数
size_t nr_free_pages(void);
size_t kallocated(void);                                          // kern/mm/kmalloc.h
```

`PADDR(kva)` 把内核虚拟地址转成物理地址，`kva2page`、`pa2page`、`pte2page` 用于页框换算；内核虚拟地址与物理地址之间不能混用。

### 7. ELF 结构（`libs/elf.h`）

```c
#define ELF_MAGIC       0x464C457FU
#define ELF_PT_LOAD     1
#define ELF_PF_X        1
#define ELF_PF_W        2
#define ELF_PF_R        4

struct elfhdr {
    uint32_t e_magic; uint8_t e_elf[12];
    uint16_t e_type, e_machine; uint32_t e_version;
    uint64_t e_entry;   // 程序入口虚拟地址
    uint64_t e_phoff;   // 程序头表在镜像中的偏移
    uint64_t e_shoff; uint32_t e_flags;
    uint16_t e_ehsize, e_phentsize, e_phnum;
    uint16_t e_shentsize, e_shnum, e_shstrndx;
};

struct proghdr {
    uint32_t p_type;    // ELF_PT_LOAD 才需要装载
    uint32_t p_flags;   // ELF_PF_R/W/X
    uint64_t p_offset;  // 段内容在镜像中的偏移
    uint64_t p_va;      // 段的目标虚拟地址
    uint64_t p_pa;      // 不使用
    uint64_t p_filesz;  // 文件中实际字节数
    uint64_t p_memsz;   // 内存中占用字节数（含 bss）
    uint64_t p_align;
};
```

### 8. 本文件中已存在的函数与全局变量（可直接调用）

```c
extern struct proc_struct *idleproc, *initproc, *current;
extern list_entry_t proc_list;

static struct proc_struct *alloc_proc(void);
int kernel_thread(int (*fn)(void *), void *arg, uint32_t clone_flags);
int do_fork(uint32_t clone_flags, uintptr_t stack, struct trapframe *tf);
static void copy_thread(struct proc_struct *proc, uintptr_t esp, struct trapframe *tf);
static int setup_kstack(struct proc_struct *proc);
static void put_kstack(struct proc_struct *proc);
static int setup_pgdir(struct mm_struct *mm);   // 新页目录已拷贝内核映射
static void put_pgdir(struct mm_struct *mm);    // 释放页目录页（虚拟地址入参）
static int get_pid(void);
static void hash_proc(struct proc_struct *proc);
static void unhash_proc(struct proc_struct *proc);
static void set_links(struct proc_struct *proc);
static void remove_links(struct proc_struct *proc);
struct proc_struct *find_proc(int pid);
void wakeup_proc(struct proc_struct *proc);
void schedule(void);
char *set_proc_name(struct proc_struct *proc, const char *name);

// 基础设施
void panic(const char *fmt, ...);
int cprintf(const char *fmt, ...);
void *memset(void *s, int c, size_t n);
void *memcpy(void *dst, const void *src, size_t n);
size_t strlen(const char *s);
uintptr_t read_csr(unsigned int csr);
void write_csr(unsigned int csr, uintptr_t val);
```

### 9. 用户态返回路径与用户程序入口

- `kern/trap/trapentry.S` 导出 `__trapret`：以当前 `sp` 指向的 `trapframe` 为现场，按 `status & SSTATUS_SPP` 决定 `sret` 后返回 S 态还是 U 态；返回 U 态时会把内核栈顶写入 `sscratch`。
- `kern/process/entry.S` 的 `kernel_thread_entry`：`a0 = s1`、`jalr s0`，`fn` 返回后执行 `do_exit`。
- `kernel_thread` 构造的内核线程首次返回 S 态（`SPP = 1`）；本模块要启动的用户程序必须首次返回 U 态（`SPP = 0`）。
- 用户程序由 `tools/user.ld` 链接到 `0x800020`，入口符号 `_start` 调用 `umain()`，`umain` 调用 `main()`，`main` 返回后调用 `exit(ret)`。
- 用户程序镜像由构建系统以二进制对象嵌入内核，符号名为 `_binary_obj___user_<prog>_out_start` / `_binary_obj___user_<prog>_out_size`。
- `proc.c` 中已定义 `KERNEL_EXECVE(x)` 与 `KERNEL_EXECVE2(x, xstart, xsize)` 宏（`proc.c` 末尾附近），直接使用即可，不要重复定义。

### 10. 当前代码状态（必须知道的起点）

- `init_main` 仍是 Lab4 版本：只打印三行信息后 `return 0`，不会创建用户进程。
- `do_execve`、`load_icode`、`kernel_execve`、`user_main`、`do_wait` 在当前工程中**完全不存在**。
- `alloc_proc` 用 `memset` 清零后再设置 `state/pid/pgdir/list_link/hash_link`；`kernel_thread` 已是可用的内核线程实现。
- `copy_mm` 当前只支持内核线程（`current->mm == NULL` 时直接返回 0），属于模块三，本任务不要修改。
- `do_fork` 当前把 `proc->pgdir` 固定为 `boot_pgdir_pa`，属于模块三的改造点，本任务不要修改；本模块只依赖它创建内核线程。
- `sys_exec` 已在上层对 `name`、`binary` 做了 `user_mem_check` 校验，`do_execve` 不必重复拒绝内核地址（首次 exec 时 `name` 指向内核字符串，`current->mm == NULL`）。
- `mm->pgdir` 是内核虚拟地址，而 `proc_run` 直接把它填入 `satp`，因此写入 `proc->pgdir` 或写 `satp` 前必须转换成物理地址。

---

## [GUARANTEE]

必须实现或修改的接口（必须出现在最终代码中，签名与声明保持一致）：

```c
/* 新增，static，单文件内使用 */
static int load_icode(unsigned char *binary, size_t size);
static int kernel_execve(const char *name, unsigned char *binary, size_t size);
static int user_main(void *arg);

/* 新增，公开接口（proc.h 已声明，不要改动声明） */
int do_execve(const char *name, size_t len, unsigned char *binary, size_t size);
int do_wait(int pid, int *code_store);

/* 修改，保留原签名 */
static int init_main(void *arg);

/* 核对/必要时补全，签名不变 */
static struct proc_struct *alloc_proc(void);
int kernel_thread(int (*fn)(void *), void *arg, uint32_t clone_flags);
```

你可以根据需要添加：

- 辅助函数（必须为 `static`，仅在本文件内使用）；
- 模块内部使用的宏定义；
- 模块内部的静态变量。

---

## [SPECIFICATION]

### `load_icode`

**Pre-Condition**：

- 调用者是当前进程自身，`binary` 指向 `size` 字节的合法 ELF 可执行镜像。
- 该镜像由 `tools/user.ld` 链接，所有 `PT_LOAD` 段的虚拟地址都落在用户地址空间 `[USERBASE, USERTOP)` 内。

**Post-Condition**：

- 当前进程拥有一个全新的用户地址空间：`current->mm` 指向新建的 `mm_struct`，`mm->pgdir` 为新页目录（已包含内核映射），`current->pgdir` 与 `satp` 指向该页目录的**物理地址**，TLB 已刷新。
- 新页表中每个 `PT_LOAD` 段从 `p_va` 到 `p_va + p_memsz` 均建立用户可访问的映射，权限来自 `p_flags`（`ELF_PF_R/W/X` 分别对应 `PTE_R/W/X`）并带 `PTE_U`。
- 每个段的页内容为：前 `p_filesz` 字节来自 `binary + p_offset`，`p_memsz - p_filesz` 字节（bss）为 0。
- 用户栈 VMA 已建立：区间为 `[USTACKTOP - USTACKSIZE, USTACKTOP)`，标志包含 `VM_READ | VM_WRITE | VM_STACK`；该区间内的页已实际分配并映射为可读写用户页。
- 当前进程拥有一个新的 `trapframe`，位于内核栈顶端（`kstack + KSTACKSIZE - sizeof(struct trapframe)`），并被 `current->tf` 引用；其中：`epc = elfhdr.e_entry`，`gpr.sp = USTACKTOP`，`status` 中 `SSTATUS_SPP = 0`、`SSTATUS_SPIE = 1`（即 `sret` 后进入 U 态并重新开中断），其余通用寄存器（尤其 `gpr.a0`）为 0。
- 函数返回 0 时，进程尚未真正运行用户程序——真正切换发生在 `kernel_execve`。

**Case 1**：镜像头非法（`e_magic != ELF_MAGIC`）、程序头数量为 0、段类型不支持、段长度越界、`p_filesz > p_memsz` 或地址不在用户空间。此时不建立任何用户映射，返回负错误码（如 `-E_INVAL_ELF` / `-E_INVAL`）。

**Case 2**：装载过程中资源不足（页目录、页表页或物理页分配失败）。此时必须回收本次已经创建的页表页、物理页、VMA 和 `mm_struct`，保证 `current->mm` 不会指向半成品、也不残留未映射的 VMA；返回 `-E_NO_MEM`。

**Case 3**：全部段与用户栈装载成功。按 Post-Condition 建立完整地址空间与 `trapframe`，返回 0。

**Requirements**：

- 建立用户栈 VMA 与映射用户栈页时，栈顶必须严格等于 `USTACKTOP`，不得把映射建立在 `USERTOP` 之上。
- 新页目录通过 `setup_pgdir` 创建，从而自动继承内核地址空间映射；装载过程中访问内核数据结构必须仍然有效。
- 在 `satp` 切到新页表之后，不得再访问任何只存在于旧用户地址空间的内容。
- 本函数只负责建立地址空间和现场，**不负责**启动调度、不负责释放旧地址空间、不负责返回用户态。

### `do_execve`

**Pre-Condition**：

- 当前进程处于内核态，可能是内核线程（`current->mm == NULL`），也可能是已有用户地址空间的进程。
- `name` 为长度 `len` 的程序名，`binary` 为长度 `size` 的 ELF 镜像；允许位于内核地址空间（首次 exec）或用户地址空间（普通 exec）。

**Post-Condition**：

- 若进程原本有用户地址空间，旧地址空间已被完整销毁：用户页映射解除、页目录页释放、`mm_struct` 销毁，`current->mm` 不再指向旧结构。
- 新程序已由 `load_icode` 装载完成，`current->mm`、`current->pgdir`、`satp`、`current->tf` 均指向新映像。
- 当前进程名已更新为 `name`。
- 函数返回 0；此后控制流仍在内核态，用户态切换由调用方（`kernel_execve` 或系统调用返回路径）完成。

**Case 1**：旧地址空间存在。按「先解除用户页映射、再释放页目录页、最后销毁 `mm` 结构」的顺序回收；在回收完成前不得覆盖 `current->mm`，回收后必须把它置为可安全替换的状态。

**Case 2**：`load_icode` 成功。更新进程名并返回 0；不得销毁刚建立的新地址空间，也不得释放新页表。

**Case 3**：`load_icode` 失败。此时进程已无可用映像，必须调用 `do_exit(错误码)` 终止当前进程（依赖模块四提供的 `do_exit`），不得带着半初始化的地址空间返回调用者，也必须在退出前保证资源回收路径不会重复释放。

**Requirements**：

- 旧地址空间的回收与新地址空间的装载必须严格串行，不能出现「旧 `mm` 已销毁但 `current->mm` 仍指向它」的中间状态。
- 不得释放当前进程的内核栈和 PCB；这两者属于退出流程。
- `name` 长度由调用方保证有效；本函数不修改 `binary` 内容。

### `kernel_execve`

**Pre-Condition**：

- 当前进程在内核态运行（典型场景：`user_main` 内核线程），`do_execve` 已经或即将把新用户映像与 `trapframe` 准备好。
- 当前 `sscratch` 处于内核态约定值（内核态下为 0）。

**Post-Condition**：

- 成功时控制流经通用异常返回路径进入用户态：`sret` 之后 CPU 处于 U 态，从 ELF 入口开始执行用户程序，`sp = USTACKTOP`，中断按 `status` 中的 `SPIE` 打开。
- 成功路径**永不返回**到原内核线程。
- 失败时返回负错误码，进程状态不发生用户态切换。

**Case 1**：`do_execve` 成功。以 `current->tf` 作为栈顶现场，直接进入 `__trapret` 走恢复寄存器 + `sret` 的返回路径，完成首次 U 态切换；此路径之后不再执行任何 C 代码。

**Case 2**：`do_execve` 失败。直接返回负错误码，由上层（`user_main`）决定 `panic` 或继续处理。

**Requirements**：

- 不得通过伪造 `ecall` 再走系统调用返回来模拟切换；必须复用已有的异常返回路径（`__trapret`）。
- 进入返回路径前，`sp` 必须指向该进程内核栈顶的 `trapframe`（即 `current->tf`），否则恢复现场会读到错误数据。
- 成功后不得留下可在用户态执行的内核栈访问路径；`sscratch` 的最终值由返回路径按 `SPP` 自动设置，本函数不得手动改乱。

### `user_main`

**Pre-Condition**：

- 由 `init_main` 通过 `kernel_thread` 创建，当前运行在 S 态内核线程上下文。

**Post-Condition**：

- 成功时通过 `kernel_execve` 转成用户进程并开始执行目标用户程序，本函数不再返回。
- 失败时执行 `panic`，不得静默返回。

**Case 1**：编译时定义了 `TEST` 宏。使用 `KERNEL_EXECVE2(TEST, TESTSTART, TESTSIZE)` 装载构建系统指定的测试程序。

**Case 2**：未定义 `TEST` 宏。使用 `KERNEL_EXECVE(exit)` 装载默认的 `exit` 用户程序。

**Requirements**：

- 必须使用现有的 `KERNEL_EXECVE` / `KERNEL_EXECVE2` 宏，不要自行拼接用户程序符号名。
- 不得在 `user_main` 中直接调用 `do_execve` 后返回——那样执行流仍停留在 S 态。
- 本函数不负责等待子进程、不负责回收资源。

### `init_main`

**Pre-Condition**：

- 当前为 `initproc` 内核线程（`pid = 1`），`current->mm == NULL`，系统已完成内存管理初始化。
- 参数 `arg` 为启动信息字符串。

**Post-Condition**：

- 原有三行启动打印信息保持不变。
- 已成功创建一个执行 `user_main` 的内核线程（其子进程），并获得合法 `pid > 0`。
- 所有用户进程退出后，该函数完成收尾并打印 `all user-mode processes have quit.` 与 `init check memory pass.`，返回 0（随后由 `kernel_thread_entry` 引向 `do_exit`）。
- 系统在用户进程全部退出后，空闲物理页数与内核堆分配量恢复到启动用户进程之前的水平。

**Case 1**：`kernel_thread(user_main, NULL, 0)` 返回非正数。此时直接 `panic`，不得继续等待。

**Case 2**：子进程创建成功。循环等待自己的子进程：每次成功回收一个子进程后继续等待；当已无子进程可等待时结束循环。

**Case 3**：等待过程中当前进程被标记为退出（`PF_EXITING`）。按进程退出语义结束等待流程，不得继续阻塞。

**Requirements**：

- 在创建 `user_main` 之前记录 `nr_free_pages()` 与 `kallocated()`；在所有用户进程退出后断言两者与记录值相等，再打印 `init check memory pass.`。
- 使用 `do_wait(0, NULL)` 等待任意子进程，不得只等待固定 `pid`；不得在等待循环中跳过调度机会。
- 不得让 `initproc` 自己变成可被回收的对象，也不得在 `init_main` 中调用 `do_exit`。
- 必须保留 `set_proc_name(initproc, "init")` 与 `proc_init` 中的其他既有逻辑。

### `do_wait`

**Pre-Condition**：

- 当前进程可能已经有子进程；`pid` 为 0 表示等待任意子进程，`pid > 0` 表示等待指定子进程。
- `code_store` 可为空；非空时由上层（`sys_wait`）保证它是可写的用户地址。

**Post-Condition**：

- 成功回收一个僵尸子进程：其 `exit_code`（若 `code_store` 非空）被写入，子进程已从进程线性链表与哈希表摘除，其内核栈与 PCB 已释放，返回 0。
- 若本次调用没有可回收的僵尸子进程且仍存在符合条件的子进程，调用方在睡眠后被唤醒并重新扫描，直到能够回收或确定无子进程。
- 若不存在符合条件的子进程，返回 `-E_BAD_PROC`，且当前进程状态、等待标志均未被修改。

**Case 1**：`pid != 0`。在进程表中查找该 pid 且 `parent == current` 的进程；若它是僵尸态则进入回收路径；若存在但未退出则进入等待路径；若不存在或不是当前进程的子进程，返回 `-E_BAD_PROC`。

**Case 2**：`pid == 0`。遍历当前进程的子进程链；找到任意僵尸子进程则回收；存在未退出的子进程则等待；一个子进程都没有则返回 `-E_BAD_PROC`。

**Case 3**：需要等待。当前进程置为睡眠态并记录 `WT_CHILD`，让出 CPU；被唤醒后重新执行查找逻辑。若唤醒原因是当前进程被终止（`PF_EXITING`），则转入退出流程而不是继续等待。

**Case 4**：回收僵尸子进程。先取出退出码，再在关中断临界区内完成哈希表与进程树的摘除，最后释放子进程的内核栈与 PCB；不得先释放内核栈再访问 PCB，也不得释放当前进程自身的资源。

**Requirements**：

- 不得等待或回收 `idleproc` 与 `initproc`。
- 对进程树（`cptr/yptr/optr`）、哈希表和 `nr_process` 的修改必须与既有 `remove_links`、`unhash_proc` 语义一致，并放在关中断临界区内。
- `do_wait(-1, NULL)` 必须返回 `-E_BAD_PROC` 且不睡眠（与模块一的自测用例一致）。
- 父进程永远不应因为子进程已经退出而永久睡眠：回收与唤醒必须与 `do_exit` 的状态转换匹配。

### `alloc_proc`（核对/补全）

**Pre-Condition**：

- 内存管理器已初始化，`kmalloc` 可用。

**Post-Condition**：

- 返回一个所有字段都处于确定状态的 PCB：`state = PROC_UNINIT`、`pid = -1`、`pgdir = boot_pgdir_pa`、`mm = NULL`、`tf = NULL`、`parent = NULL`、`flags = 0`、`exit_code = 0`、`wait_state = 0`、`cptr/yptr/optr = NULL`、链表节点已初始化、`context` 全零。
- 分配失败返回 `NULL`。

**Requirements**：

- 现有 `memset` 实现已满足上述条件时不要改动实现，只更新注释中的 `YOUR CODE` 标记。
- 不得改变函数签名，不得让 `pgdir` 处于未初始化状态。

### `kernel_thread`（核对/补全）

**Pre-Condition**：

- 可在系统启动早期（`current` 为 `idleproc` 或 `initproc`）调用，也可在普通内核线程中调用。

**Post-Condition**：

- 通过 `do_fork` 创建一个新内核线程，其首次被调度时从 `kernel_thread_entry` 开始执行：`a0 = arg`，调用 `fn(arg)`；`fn` 返回后进入 `do_exit`。
- 返回新线程的 `pid`；失败返回负值。

**Requirements**：

- 新线程首次 `sret` 后必须回到 S 态（`SPP = 1`），且 `sret` 后允许中断（`SPIE = 1`）。
- 本任务不修改 `do_fork`、`copy_thread`、`copy_mm`；不得把内核线程与用户进程的创建路径合并成共享地址空间语义。

````

## 功能模块3 进程复制、退出与等待回收

负责人 2412224-王泊凯。任务范围由课程手册和小组分工确定，函数接口以仓库现有代码为准，部分基础实现沿用 Lab 2 和 Lab 4。Codex 参与规格整理、代码实现与调试。下面的行为规格根据实际代码和联调记录核对。

### [PROMPT]

1. 先按小组分工核对两条调用链。进程复制从 `fork` 进入 `do_fork()`，退出和回收由 `do_exit()` 与 `do_wait()` 衔接。对照头文件和调用方，确认返回值、页表地址和资源由谁负责释放。
2. 对照 Lab 2 和 Lab 4 的实现，复用现有页管理、上下文切换和调度代码。补齐本模块涉及的函数，保留 `lab5` 实验标记和负责人学号。
3. 联调时检查父子进程各自的返回值、普通 `fork` 的页复制、分配失败后的清理，以及 `wait` 对退出码和僵尸进程的处理。用仓库现有的用户程序和评分脚本验证，并记录实际结果。

### [RELY]

- A 的系统调用分发会调用 `do_fork()`、`do_exit()`、`do_wait()`。从 Trap 返回前的退出检查也可能调用 `do_exit()`。双方统一参数类型、错误码、用户指针校验和返回值约定。
- B 提供 PCB 初值、线程创建模板和用户程序装载。确认 `proc->pgdir` 的物理地址与 `mm->pgdir` 的内核虚拟地址分别在哪些地方使用，并对齐 `copy_thread()` 的内核栈和 TrapFrame 布局。
- 优先使用当前框架的进程关系、页表和内存区管理接口。确认每个接口何时取得或释放页面与 `mm` 引用，以及部分初始化失败时由谁清理。
- C 接入 Lab 2 的物理页管理、`page_init()`，以及 Lab 4 的页映射、`copy_thread()`、`proc_run()`、`cpu_idle()`、`schedule()` 和 `switch_to()` 等基础代码。旧代码按实际缺失位置移植，保留框架已有的实现。

### [GUARANTEE]

| 文件 | 本模块实现 | 交接约定 |
|---|---|---|
| `kern/process/proc.c` | `do_fork()`、`copy_mm()`、`do_exit()`、`do_wait()` 以及 C 负责的旧函数 | `do_wait()` 在 `function2`，`do_exit()` 在 `function4`。进程登记、唤醒和回收遵循同一套父子关系规则。 |
| `kern/mm/vmm.c` | `dup_mmap()` | 保留 VMA 的边界、顺序与访问标志，按区域调用页复制。 |
| `kern/mm/pmm.c` | `copy_range()` 以及 C 负责的旧页管理与映射代码 | 保留已映射页的访问权限，普通 `fork` 的父子页各自独立。 |

### [SPECIFICATION]

#### 创建与复制

- `do_fork()` 调用 PCB、内核栈、地址空间和执行现场的准备函数。准备成功后再登记 PID 和父子关系，最后唤醒子进程。父进程返回子 PID，子进程恢复时从 `fork` 返回 0。分配失败时按逆序清理已取得的资源，父进程可以继续运行。
- `copy_mm()` 处理三个场景。内核线程没有用户地址空间。`CLONE_VM` 共享 `mm` 并记录引用。普通 `fork` 创建自己的 `mm` 和页表，复制 VMA 和数据页。
- `dup_mmap()` 按 VMA 复制用户区域。调用 `copy_range()` 时按页对齐，保留原映射的权限，并跳过尚未映射的页。普通 `fork` 中，父子随后写同一虚拟地址时，各自看到自己的数据。复制失败时，检查调用链是否能释放已经完成的映射和 VMA。

#### 退出与等待

- `do_exit()` 先切离当前用户页表，再处理 `mm` 引用，最后一个引用退出后才释放地址空间。保存退出码，将自己转为僵尸并通知等待自己的父进程。有子进程时按框架规则转交给 `initproc`，再交出 CPU。
- `do_wait()` 根据 PID 范围找本进程的子进程。有匹配子进程但尚未退出时进入等待，被唤醒后重新检查。回收僵尸前处理退出码输出和用户指针，再解除进程关系、释放子进程的内核栈与 PCB。没有匹配的子进程时按框架返回错误。
- 联调按小组手册先编译并跑 `hello`，再跑 `yield`、`exit`、`spin`、`forktest` 和课程评分。检查父子页面独立、退出码和多次创建回收。使用实际构建的用户 ELF 做双 GDB，记录 C 负责的宿主断点和 TCG 现场。
