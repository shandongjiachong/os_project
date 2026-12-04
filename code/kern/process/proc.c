#include <proc.h>
#include <kmalloc.h>
#include <kmonitor.h>
#include <string.h>
#include <sync.h>
#include <pmm.h>
#include <error.h>
#include <sched.h>
#include <elf.h>
#include <vmm.h>
#include <trap.h>
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include <unistd.h>

/* ------------- process/thread mechanism design&implementation -------------
(an simplified Linux process/thread mechanism )
introduction:
  ucore implements a simple process/thread mechanism. process contains the independent memory sapce, at least one threads
for execution, the kernel data(for management), processor state (for context switch), files(in lab6), etc. ucore needs to
manage all these details efficiently. In ucore, a thread is just a special kind of process(share process's memory).
------------------------------
process state       :     meaning               -- reason
    PROC_UNINIT     :   uninitialized           -- alloc_proc
    PROC_SLEEPING   :   sleeping                -- try_free_pages, do_wait, do_sleep
    PROC_RUNNABLE   :   runnable(maybe running) -- proc_init, wakeup_proc,
    PROC_ZOMBIE     :   almost dead             -- do_exit

-----------------------------
process state changing:

  alloc_proc                                 RUNNING
      +                                   +--<----<--+
      +                                   + proc_run +
      V                                   +-->---->--+
PROC_UNINIT -- proc_init/wakeup_proc --> PROC_RUNNABLE -- try_free_pages/do_wait/do_sleep --> PROC_SLEEPING --
                                           A      +                                                           +
                                           |      +--- do_exit --> PROC_ZOMBIE                                +
                                           +                                                                  +
                                           -----------------------wakeup_proc----------------------------------
-----------------------------
process relations
parent:           proc->parent  (proc is children)
children:         proc->cptr    (proc is parent)
older sibling:    proc->optr    (proc is younger sibling)
younger sibling:  proc->yptr    (proc is older sibling)
-----------------------------
related syscall for process:
SYS_exit        : process exit,                           -->do_exit
SYS_fork        : create child process, dup mm            -->do_fork-->wakeup_proc
SYS_wait        : wait process                            -->do_wait
SYS_exec        : after fork, process execute a program   -->load a program and refresh the mm
SYS_clone       : create child thread                     -->do_fork-->wakeup_proc
SYS_yield       : process flag itself need resecheduling, -- proc->need_sched=1, then scheduler will rescheule this process
SYS_sleep       : process sleep                           -->do_sleep
SYS_kill        : kill process                            -->do_kill-->proc->flags |= PF_EXITING
                                                                 -->wakeup_proc-->do_wait-->do_exit
SYS_getpid      : get the process's pid

*/

// the process set's list
list_entry_t proc_list;

#define HASH_SHIFT 10
#define HASH_LIST_SIZE (1 << HASH_SHIFT)
#define pid_hashfn(x) (hash32(x, HASH_SHIFT))

// has list for process set based on pid
static list_entry_t hash_list[HASH_LIST_SIZE];

// idle proc
struct proc_struct *idleproc = NULL;
// init proc
struct proc_struct *initproc = NULL;
// current proc
struct proc_struct *current = NULL;

static int nr_process = 0;

void kernel_thread_entry(void);
void forkrets(struct trapframe *tf);
void switch_to(struct context *from, struct context *to);
// 中断通用返回路径（kern/trap/trapentry.S），以 sp 指向的 trapframe 为现场恢复并 sret
void __trapret(void);

//lab4 restored kernel-thread declarations
static struct proc_struct *alloc_proc(void);
static int init_main(void *arg);
void cpu_idle(void)
{
    while (1)
    {
        if (current->need_resched)
        {
            schedule();
        }
    }
}

void proc_run(struct proc_struct *proc)
{
    if (proc != current)
    {
        bool intr_flag;
        local_intr_save(intr_flag);
        struct proc_struct *prev = current;
        current = proc;
        write_csr(satp, ((uintptr_t)SATP_MODE_SV39 << 60) |
                       (proc->pgdir >> RISCV_PGSHIFT));
        flush_tlb();
        switch_to(&prev->context, &proc->context);
        local_intr_restore(intr_flag);
    }
}

//lab5 function2 2413551-李睿
// memset 已把 mm/tf/parent/flags/exit_code/wait_state/cptr/yptr/optr/context 全部清零，
// 这里只需要补齐几个语义上不能为 0 的字段。
static struct proc_struct *
alloc_proc(void)
{
    struct proc_struct *proc = kmalloc(sizeof(*proc));
    if (proc != NULL)
    {
        memset(proc, 0, sizeof(*proc));
        proc->state = PROC_UNINIT;
        proc->pid = -1;
        proc->pgdir = boot_pgdir_pa;
        list_init(&proc->list_link);
        list_init(&proc->hash_link);
    }
    return proc;
}


// set_proc_name - set the name of proc
char *
set_proc_name(struct proc_struct *proc, const char *name)
{
    memset(proc->name, 0, sizeof(proc->name));
    return memcpy(proc->name, name, PROC_NAME_LEN);
}

// get_proc_name - get the name of proc
char *
get_proc_name(struct proc_struct *proc)
{
    static char name[PROC_NAME_LEN + 1];
    memset(name, 0, sizeof(name));
    return memcpy(name, proc->name, PROC_NAME_LEN);
}

// set_links - set the relation links of process
static void
set_links(struct proc_struct *proc)
{
    list_add(&proc_list, &(proc->list_link));
    proc->yptr = NULL;
    if ((proc->optr = proc->parent->cptr) != NULL)
    {
        proc->optr->yptr = proc;
    }
    proc->parent->cptr = proc;
    nr_process++;
}

// remove_links - clean the relation links of process
static void
remove_links(struct proc_struct *proc)
{
    list_del(&(proc->list_link));
    if (proc->optr != NULL)
    {
        proc->optr->yptr = proc->yptr;
    }
    if (proc->yptr != NULL)
    {
        proc->yptr->optr = proc->optr;
    }
    else
    {
        proc->parent->cptr = proc->optr;
    }
    nr_process--;
}

// get_pid - alloc a unique pid for process
static int
get_pid(void)
{
    static_assert(MAX_PID > MAX_PROCESS);
    struct proc_struct *proc;
    list_entry_t *list = &proc_list, *le;
    static int next_safe = MAX_PID, last_pid = MAX_PID;
    if (++last_pid >= MAX_PID)
    {
        last_pid = 1;
        goto inside;
    }
    if (last_pid >= next_safe)
    {
    inside:
        next_safe = MAX_PID;
    repeat:
        le = list;
        while ((le = list_next(le)) != list)
        {
            proc = le2proc(le, list_link);
            if (proc->pid == last_pid)
            {
                if (++last_pid >= next_safe)
                {
                    if (last_pid >= MAX_PID)
                    {
                        last_pid = 1;
                    }
                    next_safe = MAX_PID;
                    goto repeat;
                }
            }
            else if (proc->pid > last_pid && next_safe > proc->pid)
            {
                next_safe = proc->pid;
            }
        }
    }
    return last_pid;
}






// forkret -- the first kernel entry point of a new thread/process
// NOTE: the addr of forkret is setted in copy_thread function
//       after switch_to, the current proc will execute here.
static void
forkret(void)
{
    forkrets(current->tf);
}

// hash_proc - add proc into proc hash_list
static void
hash_proc(struct proc_struct *proc)
{
    list_add(hash_list + pid_hashfn(proc->pid), &(proc->hash_link));
}

// unhash_proc - delete proc from proc hash_list
static void
unhash_proc(struct proc_struct *proc)
{
    list_del(&(proc->hash_link));
}

// find_proc - find proc frome proc hash_list according to pid
struct proc_struct *
find_proc(int pid)
{
    if (0 < pid && pid < MAX_PID)
    {
        list_entry_t *list = hash_list + pid_hashfn(pid), *le = list;
        while ((le = list_next(le)) != list)
        {
            struct proc_struct *proc = le2proc(le, hash_link);
            if (proc->pid == pid)
            {
                return proc;
            }
        }
    }
    return NULL;
}

//lab5 function2 2413551-李睿
int kernel_thread(int (*fn)(void *), void *arg, uint32_t clone_flags)
{
    struct trapframe tf;
    // 系统启动初期没有可复制的父进程，用 memset 构造一个干净的中断帧模板
    memset(&tf, 0, sizeof(struct trapframe));

    // s0 存放线程入口，s1 存放参数（见 kernel_thread_entry）
    tf.gpr.s0 = (uintptr_t)fn;
    tf.gpr.s1 = (uintptr_t)arg;

    // 新线程第一次 sret 后应回到 S 态执行 kernel_thread_entry：
    //   SPP = 1  → 返回后处于内核态
    //   SPIE = 1 → sret 之后重新开中断
    //   SIE  = 0 → 当前这段构造代码里先关中断，切换过去后再打开
    tf.status = (read_csr(sstatus) & ~SSTATUS_SIE) | SSTATUS_SPP | SSTATUS_SPIE;
    tf.epc = (uintptr_t)kernel_thread_entry;

    // 交给 do_fork 去完成 PCB、内核栈、登记等工作
    return do_fork(clone_flags, 0, &tf);
}


// setup_kstack - alloc pages with size KSTACKPAGE as process kernel stack
static int
setup_kstack(struct proc_struct *proc)
{
    struct Page *page = alloc_pages(KSTACKPAGE);
    if (page != NULL)
    {
        proc->kstack = (uintptr_t)page2kva(page);
        return 0;
    }
    return -E_NO_MEM;
}

// put_kstack - free the memory space of process kernel stack
static void
put_kstack(struct proc_struct *proc)
{
    free_pages(kva2page((void *)(proc->kstack)), KSTACKPAGE);
}

// setup_pgdir - alloc one page as PDT
static int
setup_pgdir(struct mm_struct *mm)
{
    struct Page *page;
    if ((page = alloc_page()) == NULL)
    {
        return -E_NO_MEM;
    }
    pde_t *pgdir = page2kva(page);
    memcpy(pgdir, boot_pgdir_va, PGSIZE);

    mm->pgdir = pgdir;
    return 0;
}

// put_pgdir - free the memory space of PDT
static void
put_pgdir(struct mm_struct *mm)
{
    free_page(kva2page(mm->pgdir));
}

//lab5 function3 2412224 update copy_mm
static int
copy_mm(uint32_t clone_flags, struct proc_struct *proc)
{
    struct mm_struct *source = current->mm;
    if (source == NULL)
    {
        proc->pgdir = boot_pgdir_pa;
        return 0;
    }

    struct mm_struct *mm = source;
    if (!(clone_flags & CLONE_VM))
    {
        mm = mm_create();
        if (mm == NULL)
        {
            return -E_NO_MEM;
        }
        int ret = setup_pgdir(mm);
        if (ret != 0)
        {
            mm_destroy(mm);
            return ret;
        }
        lock_mm(source);
        ret = dup_mmap(mm, source);
        unlock_mm(source);
        if (ret != 0)
        {
            exit_mmap(mm);
            put_pgdir(mm);
            mm_destroy(mm);
            return ret;
        }
    }

    bool intr_flag;
    local_intr_save(intr_flag);
    mm_count_inc(mm);
    local_intr_restore(intr_flag);
    proc->mm = mm;
    proc->pgdir = PADDR(mm->pgdir);
    return 0;
}

static void
release_mm(struct mm_struct *mm)
{
    bool intr_flag;
    local_intr_save(intr_flag);
    int references = mm_count_dec(mm);
    local_intr_restore(intr_flag);
    if (references == 0)
    {
        exit_mmap(mm);
        put_pgdir(mm);
        mm_destroy(mm);
    }
}



//lab5 function2 2413551-李睿
// load_icode - 把 ELF 镜像装载进当前进程新建的用户地址空间
static int
load_icode(unsigned char *binary, size_t size)
{
    if (current->mm != NULL)
    {
        panic("load_icode: current->mm must be empty.\n");
    }
    if (binary == NULL || size < sizeof(struct elfhdr))
    {
        return -E_INVAL;
    }

    int ret = -E_NO_MEM;
    struct mm_struct *mm;
    struct Page *page = NULL;
    struct elfhdr *elf = (struct elfhdr *)binary;
    struct proghdr *ph, *ph_end;
    uint32_t vm_flags, perm;

    // 1. 新建 mm_struct 与独立的用户页目录。
    //    setup_pgdir 会把内核页目录整页复制过来，保证新页表里内核映射依然有效。
    if ((mm = mm_create()) == NULL)
    {
        goto bad_mm;
    }
    if (setup_pgdir(mm) != 0)
    {
        goto bad_pgdir_cleanup_mm;
    }

    // 2. 校验 ELF 头与程序头表是否落在镜像范围内
    if (elf->e_magic != ELF_MAGIC || elf->e_phnum == 0)
    {
        ret = -E_INVAL_ELF;
        goto bad_elf_cleanup_pgdir;
    }
    if (elf->e_phoff + (uint64_t)elf->e_phnum * sizeof(struct proghdr) > size)
    {
        ret = -E_INVAL_ELF;
        goto bad_elf_cleanup_pgdir;
    }

    // 3. 逐段装载 PT_LOAD 段
    ph = (struct proghdr *)(binary + elf->e_phoff);
    ph_end = ph + elf->e_phnum;
    for (; ph < ph_end; ph++)
    {
        if (ph->p_type != ELF_PT_LOAD || ph->p_memsz == 0)
        {
            continue;
        }
        if (ph->p_filesz > ph->p_memsz ||
            ph->p_offset + ph->p_filesz > size ||
            !USER_ACCESS(ph->p_va, ph->p_va + ph->p_memsz))
        {
            ret = -E_INVAL_ELF;
            goto bad_cleanup_mmap;
        }

        // 段权限由 ELF 的 p_flags 决定，同时必须带上用户可访问位
        vm_flags = 0;
        perm = PTE_U | PTE_V;
        if (ph->p_flags & ELF_PF_R)
        {
            vm_flags |= VM_READ;
            perm |= PTE_R;
        }
        if (ph->p_flags & ELF_PF_W)
        {
            vm_flags |= VM_WRITE;
            perm |= PTE_W | PTE_R;
        }
        if (ph->p_flags & ELF_PF_X)
        {
            vm_flags |= VM_EXEC;
            perm |= PTE_X;
        }

        // 先登记 vma，再按页建立映射
        if ((ret = mm_map(mm, ph->p_va, ph->p_memsz, vm_flags, NULL)) != 0)
        {
            goto bad_cleanup_mmap;
        }
        ret = -E_NO_MEM;

        uintptr_t start = ph->p_va;
        uintptr_t la = ROUNDDOWN(start, PGSIZE);
        uintptr_t end = ph->p_va + ph->p_filesz;

        // 3.1 文件中有内容的页：分配物理页并复制数据
        while (start < end)
        {
            if ((page = pgdir_alloc_page(mm->pgdir, la, perm)) == NULL)
            {
                goto bad_cleanup_mmap;
            }
            uintptr_t off = start - la;
            size_t n = PGSIZE - off;
            la += PGSIZE;
            if (end < la)
            {
                n -= la - end;
            }
            memcpy((char *)page2kva(page) + off,
                   binary + ph->p_offset + (start - ph->p_va), n);
            start += n;
        }

        // 3.2 文件中没有内容的 bss（p_memsz - p_filesz）：清零
        end = ph->p_va + ph->p_memsz;
        if (start < la)
        {
            // p_filesz == p_memsz，没有 bss 需要处理
            if (start == end)
            {
                continue;
            }
            uintptr_t off = start - (la - PGSIZE);
            size_t n = PGSIZE - off;
            if (end < la)
            {
                n -= la - end;
            }
            memset((char *)page2kva(page) + off, 0, n);
            start += n;
        }
        while (start < end)
        {
            if ((page = pgdir_alloc_page(mm->pgdir, la, perm)) == NULL)
            {
                goto bad_cleanup_mmap;
            }
            la += PGSIZE;
            size_t n = PGSIZE;
            if (end < la)
            {
                n -= la - end;
            }
            memset((char *)page2kva(page), 0, n);
            start += n;
        }
    }

    // 4. 建立用户栈：vma 覆盖 [USTACKTOP - USTACKSIZE, USTACKTOP)
    vm_flags = VM_READ | VM_WRITE | VM_STACK;
    if ((ret = mm_map(mm, USTACKTOP - USTACKSIZE, USTACKSIZE, vm_flags, NULL)) != 0)
    {
        goto bad_cleanup_mmap;
    }
    ret = -E_NO_MEM;
    for (uintptr_t la = USTACKTOP - USTACKSIZE; la < USTACKTOP; la += PGSIZE)
    {
        if ((page = pgdir_alloc_page(mm->pgdir, la, PTE_USER)) == NULL)
        {
            goto bad_cleanup_mmap;
        }
    }

    // 5. 让当前进程真正使用新地址空间。
    //    注意：mm->pgdir 是内核虚拟地址，proc->pgdir 与 satp 需要的是物理地址。
    set_mm_count(mm, 1);
    current->mm = mm;
    current->pgdir = PADDR(mm->pgdir);
    lsatp(PADDR(mm->pgdir));
    flush_tlb();

    // 6. 构造返回用户态所需的 trapframe：入口地址、用户栈顶、sret 后的特权级
    struct trapframe *tf = current->tf;
    memset(tf, 0, sizeof(struct trapframe));
    tf->epc = elf->e_entry;
    tf->gpr.sp = USTACKTOP;
    tf->status = (read_csr(sstatus) & ~SSTATUS_SPP & ~SSTATUS_SIE) | SSTATUS_SPIE;
    return 0;

bad_cleanup_mmap:
    exit_mmap(mm);
bad_elf_cleanup_pgdir:
    put_pgdir(mm);
bad_pgdir_cleanup_mm:
    mm_destroy(mm);
bad_mm:
    return ret;
}

//lab5 function2 2413551-李睿
// do_execve - 回收当前进程的旧地址空间并装载新的用户程序
int do_execve(const char *name, size_t len, unsigned char *binary, size_t size)
{
    (void)len;
    struct mm_struct *mm = current->mm;

    // 1. 先彻底回收旧地址空间：切回内核页目录 -> 解除用户页映射 -> 释放页目录 -> 销毁 mm
    if (mm != NULL)
    {
        current->pgdir = boot_pgdir_pa;
        lsatp(boot_pgdir_pa);
        flush_tlb();

        if (mm_count_dec(mm) == 0)
        {
            exit_mmap(mm);
            put_pgdir(mm);
            mm_destroy(mm);
        }
        current->mm = NULL;
    }

    // 2. 装载新程序；失败时进程已无可用映像，只能退出
    int ret;
    if ((ret = load_icode(binary, size)) != 0)
    {
        do_exit(ret);
        panic("do_execve: do_exit failed.\n");
    }

    // 3. 更新进程名
    set_proc_name(current, name);
    return 0;
}

//lab5 function2 2413551-李睿
// kernel_execve - 装载用户程序，并真正把执行流切换到用户态
static int
kernel_execve(const char *name, unsigned char *binary, size_t size)
{
    int ret;
    if ((ret = do_execve(name, strlen(name), binary, size)) != 0)
    {
        return ret;
    }

    // do_execve 只准备好了 mm 和 trapframe，执行流仍停在 S 态。
    // 这里以 current->tf 作为现场跳到通用异常返回路径：
    // __trapret 按 tf->status 中的 SPP 恢复寄存器并 sret 到 U 态。
    struct trapframe *tf = current->tf;
    asm volatile(
        "mv sp, %0\n\t"
        "j  __trapret\n\t"
        :
        : "r"(tf)
        : "memory");

    return ret;
}


static void
copy_thread(struct proc_struct *proc, uintptr_t stack, struct trapframe *tf)
{
    proc->tf = (struct trapframe *)(proc->kstack + KSTACKSIZE - sizeof(*tf));
    *proc->tf = *tf;
    proc->tf->gpr.a0 = 0;
    if (stack != 0)
    {
        proc->tf->gpr.sp = stack;
    }
    else if (tf->status & SSTATUS_SPP)
    {
        proc->tf->gpr.sp = (uintptr_t)proc->tf;
    }
    proc->context.ra = (uintptr_t)forkret;
    proc->context.sp = (uintptr_t)proc->tf;
}

//lab5 function3 2412224 do_fork
int
do_fork(uint32_t clone_flags, uintptr_t stack, struct trapframe *tf)
{
    if (nr_process >= MAX_PROCESS)
    {
        return -E_NO_FREE_PROC;
    }
    struct proc_struct *proc = alloc_proc();
    if (proc == NULL)
    {
        return -E_NO_MEM;
    }
    proc->parent = current;
    int ret = setup_kstack(proc);
    if (ret != 0)
    {
        goto free_proc;
    }
    ret = copy_mm(clone_flags, proc);
    if (ret != 0)
    {
        goto free_stack;
    }
    copy_thread(proc, stack, tf);

    bool intr_flag;
    local_intr_save(intr_flag);
    if (nr_process >= MAX_PROCESS)
    {
        local_intr_restore(intr_flag);
        ret = -E_NO_FREE_PROC;
        if (proc->mm != NULL)
        {
            release_mm(proc->mm);
        }
        goto free_stack;
    }
    ret = proc->pid = get_pid();
    hash_proc(proc);
    set_links(proc);
    wakeup_proc(proc);
    local_intr_restore(intr_flag);
    return ret;

free_stack:
    put_kstack(proc);
free_proc:
    kfree(proc);
    return ret;
}


//lab5 function4 2411259
int do_yield(void)
{
    // 请求调度，在返回用户态前处理。
    current->need_resched = 1;
    return 0;
}

int do_kill(int pid)
{
    bool intr_flag;
    int ret = -E_INVAL;
    // 关闭本 CPU 中断，保护进程状态更新。
    local_intr_save(intr_flag);
    struct proc_struct *proc = find_proc(pid);
    if (proc != NULL && proc != idleproc && proc != initproc &&
        proc->state != PROC_ZOMBIE)
    {
        if (proc->flags & PF_EXITING)
            ret = -E_KILLED;
        else
        {
            // 设置退出标记，由目标进程后续处理。
            proc->flags |= PF_EXITING;
            // 唤醒处于可中断等待中的目标进程。
            if (proc->wait_state & WT_INTERRUPTED)
                wakeup_proc(proc);
            ret = 0;
        }
    }
    // 恢复原来的中断状态。
    local_intr_restore(intr_flag);
    return ret;
}

//lab5 function4 2412224 do_exit
int
do_exit(int error_code)
{
    if (current == idleproc || current == initproc)
    {
        panic("idle or init process attempted to exit");
    }

    struct mm_struct *mm = current->mm;
    if (mm != NULL)
    {
        lsatp(boot_pgdir_pa);
        flush_tlb();
        current->pgdir = boot_pgdir_pa;
        current->mm = NULL;
        release_mm(mm);
    }

    bool intr_flag;
    local_intr_save(intr_flag);
    current->exit_code = error_code;
    current->state = PROC_ZOMBIE;
    struct proc_struct *parent = current->parent;
    if (parent->wait_state == WT_CHILD)
    {
        wakeup_proc(parent);
    }
    while (current->cptr != NULL)
    {
        struct proc_struct *child = current->cptr;
        current->cptr = child->optr;
        child->parent = initproc;
        child->yptr = NULL;
        child->optr = initproc->cptr;
        if (child->optr != NULL)
        {
            child->optr->yptr = child;
        }
        initproc->cptr = child;
        if (child->state == PROC_ZOMBIE && initproc->wait_state == WT_CHILD)
        {
            wakeup_proc(initproc);
        }
    }
    schedule();
    local_intr_restore(intr_flag);
    panic("zombie process was scheduled again");
}


#define __KERNEL_EXECVE(name, binary, size) ({           \
    cprintf("kernel_execve: pid = %d, name = \"%s\".\n", \
            current->pid, name);                         \
    kernel_execve(name, binary, (size_t)(size));         \
})

#define KERNEL_EXECVE(x) ({                                    \
    extern unsigned char _binary_obj___user_##x##_out_start[], \
        _binary_obj___user_##x##_out_size[];                   \
    __KERNEL_EXECVE(#x, _binary_obj___user_##x##_out_start,    \
                    _binary_obj___user_##x##_out_size);        \
})

#define __KERNEL_EXECVE2(x, xstart, xsize) ({   \
    extern unsigned char xstart[], xsize[];     \
    __KERNEL_EXECVE(#x, xstart, (size_t)xsize); \
})

#define KERNEL_EXECVE2(x, xstart, xsize) __KERNEL_EXECVE2(x, xstart, xsize)


//lab5 function2 2413551-李睿
// user_main - 启动阶段的内核线程，负责把自己变成第一个用户进程
static int
user_main(void *arg)
{
    (void)arg;
#ifdef TEST
    KERNEL_EXECVE2(TEST, TESTSTART, TESTSIZE);
#else
    KERNEL_EXECVE(exit);
#endif
    panic("user_main: kernel_execve failed.\n");
}

//lab5 function2 2413551-李睿
// init_main - 启动阶段的收尾控制点：创建 user_main 并等待所有用户进程退出
static int
init_main(void *arg)
{
    // Include free space retained by the small-object allocator.
    size_t free_bytes = nr_free_pages() * PGSIZE + kmalloc_free_bytes();

    cprintf("this initproc, pid = %d, name = \"%s\"\n", current->pid, get_proc_name(current));
    cprintf("To U: \"%s\".\n", (const char *)arg);
    cprintf("To U: \"en.., Bye, Bye. :)\"\n");

    int pid = kernel_thread(user_main, NULL, 0);
    if (pid <= 0)
    {
        panic("create user_main failed.\n");
    }

    // 不断回收子进程，直到已经没有用户进程可以等待
    while (do_wait(0, NULL) == 0)
        ;

    cprintf("all user-mode processes have quit.\n");
    assert(initproc->cptr == NULL && initproc->yptr == NULL && initproc->optr == NULL);
    assert(nr_process == 2);
    assert(list_next(&proc_list) == &(initproc->list_link));
    assert(list_prev(&proc_list) == &(initproc->list_link));
    assert(free_bytes == nr_free_pages() * PGSIZE + kmalloc_free_bytes());
    cprintf("init check memory pass.\n");
    for (;;)
    {
        kmonitor(NULL);
    }
}

//lab5 function2 2412224 do_wait
static bool
wait_status_writable(struct mm_struct *mm, int *code_store)
{
    uintptr_t start = (uintptr_t)code_store;
    if (!user_mem_check(mm, start, sizeof(*code_store), 1))
    {
        return 0;
    }
    if (mm != NULL)
    {
        uintptr_t end = start + sizeof(*code_store);
        const uint32_t required = PTE_V | PTE_U | PTE_W;
        // Lab 5 can reserve more stack space than it actually maps.
        for (uintptr_t addr = ROUNDDOWN(start, PGSIZE); addr < end; addr += PGSIZE)
        {
            pte_t *entry = get_pte(mm->pgdir, addr, 0);
            if (entry == NULL || (*entry & required) != required)
            {
                return 0;
            }
        }
    }
    return 1;
}

int
do_wait(int pid, int *code_store)
{
    struct mm_struct *mm = current->mm;
    if (pid < 0)
    {
        return -E_BAD_PROC;
    }
    if (code_store != NULL && !wait_status_writable(mm, code_store))
    {
        return -E_INVAL;
    }

    while (1)
    {
        bool intr_flag;
        local_intr_save(intr_flag);
        struct proc_struct *child;
        if (pid == 0)
        {
            child = current->cptr;
        }
        else
        {
            child = find_proc(pid);
            if (child != NULL && child->parent != current)
            {
                child = NULL;
            }
        }
        if (child == NULL)
        {
            local_intr_restore(intr_flag);
            return -E_BAD_PROC;
        }
        if (pid == 0)
        {
            while (child != NULL && child->state != PROC_ZOMBIE)
            {
                child = child->optr;
            }
        }
        if (child != NULL && child->state == PROC_ZOMBIE)
        {
            if (code_store != NULL &&
                (!wait_status_writable(mm, code_store) ||
                 !copy_to_user(mm, code_store, &child->exit_code, sizeof(*code_store))))
            {
                local_intr_restore(intr_flag);
                return -E_INVAL;
            }
            assert(child != idleproc && child != initproc);
            unhash_proc(child);
            remove_links(child);
            local_intr_restore(intr_flag);
            put_kstack(child);
            kfree(child);
            return 0;
        }

        current->state = PROC_SLEEPING;
        current->wait_state = WT_CHILD;
        schedule();
        local_intr_restore(intr_flag);
        if (current->flags & PF_EXITING)
        {
            do_exit(-E_KILLED);
        }
    }
}

void proc_init(void)
{
    list_init(&proc_list);
    for (size_t i = 0; i < HASH_LIST_SIZE; i++)
    {
        list_init(&hash_list[i]);
    }

    idleproc = alloc_proc();
    assert(idleproc != NULL);
    idleproc->pid = 0;
    idleproc->state = PROC_RUNNABLE;
    idleproc->kstack = (uintptr_t)bootstack;
    idleproc->need_resched = 1;
    set_proc_name(idleproc, "idle");
    current = idleproc;
    nr_process = 1;

    int pid = kernel_thread(init_main, "Hello world!!", 0);
    assert(pid > 0);
    initproc = find_proc(pid);
    assert(initproc != NULL);
    set_proc_name(initproc, "init");
}



