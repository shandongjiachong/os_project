#include <ulib.h>
#include <stdio.h>
#include <error.h>

//lab5 challenge 2411259: exercise real user stores and kernel wait copyout.
static volatile unsigned char data[6][4096] __attribute__((aligned(4096)));
static volatile int status __attribute__((aligned(4096))) = -1;
static const char readonly[4096] __attribute__((aligned(4096))) = "read only";

int main(void)
{
    for (int i = 0; i < 6; ++i)
        data[i][0] = i + 10;
    int pid = fork();
    assert(pid >= 0);
    if (pid == 0)
    {
        for (int i = 0; i < 6; ++i)
        {
            assert(data[i][0] == i + 10);
            data[i][0] = i + 100;
            yield();
            assert(data[i][0] == i + 100);
        }
        exit(42);
    }
    for (int i = 0; i < 6; ++i)
    {
        data[i][0] = i + 30;
        yield();
        assert(data[i][0] == i + 30);
    }
    assert(waitpid(pid, (int *)&status) == 0 && status == 42);
    cprintf("[COW user] parent/child multi-page isolation: PASS\n");

    status = -1;
    pid = fork();
    assert(pid >= 0);
    if (pid == 0)
    {
        int keeper = fork();
        assert(keeper >= 0);
        if (keeper == 0)
        {
            // Keep a shared mapping alive while the kernel writes parent's status.
            for (;;)
            {
                assert(status == -1);
                yield();
            }
        }
        yield();
        exit(keeper);
    }
    assert(waitpid(pid, (int *)&status) == 0 && status > 0);
    for (int i = 0; i < 8; ++i)
        yield();
    assert(kill(status) == 0);
    cprintf("[COW user] wait copyout and nested fork: PASS\n");

    pid = fork();
    assert(pid >= 0);
    if (pid == 0)
    {
        *(volatile char *)readonly = 'X';
        panic("read-only page unexpectedly writable");
    }
    assert(waitpid(pid, (int *)&status) == 0 && status == -E_KILLED);
    assert(readonly[0] == 'r');
    cprintf("[COW user] genuine read-only protection: PASS\n");
    cprintf("cow pass.\n");
    return 0;
}
