#include <unistd.h>
#include <proc.h>
#include <syscall.h>
#include <trap.h>
#include <stdio.h>
#include <pmm.h>
#include <assert.h>
#include <error.h>
#include <vmm.h>


//lab5 function1 2411259
static int sys_exit(uint64_t arg[]) { return do_exit((int)arg[0]); }
static int sys_fork(uint64_t arg[])
{
    return do_fork(0, current->tf->gpr.sp, current->tf);
}
static int sys_wait(uint64_t arg[])
{
    int *store = (int *)(uintptr_t)arg[1];
    // 非空的退出码接收地址必须允许写入。
    if (store != NULL && !user_mem_check(current->mm, (uintptr_t)store, sizeof(*store), 1))
        return -E_INVAL;
    return do_wait((int)arg[0], store);
}
static int sys_exec(uint64_t arg[])
{
    const char *name = (const char *)(uintptr_t)arg[0];
    unsigned char *binary = (unsigned char *)(uintptr_t)arg[2];
    // 检查程序名称和镜像所在范围是否允许读取。
    if (!user_mem_check(current->mm, (uintptr_t)name, arg[1], 0) ||
        !user_mem_check(current->mm, (uintptr_t)binary, arg[3], 0))
        return -E_INVAL;
    return do_execve(name, arg[1], binary, arg[3]);
}
static int sys_yield(uint64_t arg[]) { return do_yield(); }
static int sys_kill(uint64_t arg[]) { return do_kill((int)arg[0]); }
static int sys_getpid(uint64_t arg[]) { return current->pid; }
static int sys_putc(uint64_t arg[]) { cputchar((int)arg[0]); return 0; }
static int sys_pgdir(uint64_t arg[]) { print_pgdir(); return 0; }

static int (*syscalls[])(uint64_t arg[]) = {
    [SYS_exit]              sys_exit,
    [SYS_fork]              sys_fork,
    [SYS_wait]              sys_wait,
    [SYS_exec]              sys_exec,
    [SYS_yield]             sys_yield,
    [SYS_kill]              sys_kill,
    [SYS_getpid]            sys_getpid,
    [SYS_putc]              sys_putc,
    [SYS_pgdir]             sys_pgdir,
};

#define NUM_SYSCALLS        ((sizeof(syscalls)) / (sizeof(syscalls[0])))

//lab5 function1 2411259
// 按 a0 中的调用号分发系统调用，a1～a5 为参数。
void syscall(void)
{
    struct trapframe *tf = current->tf;
    uintptr_t number = tf->gpr.a0;
    // 检查调用号范围和表项是否有效。
    if (number >= NUM_SYSCALLS || syscalls[number] == NULL)
    {
        tf->gpr.a0 = (uintptr_t)(intptr_t)-E_INVAL;
        return;
    }
    uint64_t args[] = {tf->gpr.a1, tf->gpr.a2, tf->gpr.a3, tf->gpr.a4, tf->gpr.a5};
    // 将返回值写回现场，恢复后由用户程序读取。
    tf->gpr.a0 = (uintptr_t)(intptr_t)syscalls[number](args);
}
