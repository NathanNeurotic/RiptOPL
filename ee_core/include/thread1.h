/*
  Licenced under Academic Free License version 3.0
  Review Open PS2 Loader README & LICENSE files for further details.
*/

#ifndef THREAD1_H
#define THREAD1_H

#include <kernel.h>

extern void *_gp;

/*
  ExecPS2(), LoadExecPS2() and Exit() keep the calling thread, with its ID, for the program they start. The console
  starts its first program in thread 1, and some games rely on that: they wake up "thread 1" and hang when their main
  thread is another one. After one such call from another thread, every program has the wrong one until the console is
  switched off (issue #434). Found by pcm720, who fixed it in OSDMenu.

  Calls leave(arg), which must not return, in thread 1. Returns only when the caller is thread 1 already or thread 1
  cannot be had: the caller then leaves by itself. arg may be on the caller's stack, which stays as it is. The new
  stack must not be in use.
*/
static inline void leaveInThread1(void (*leave)(void *arg), void *arg, void *stack, int stackSize)
{
    ee_thread_t thread = {0};
    int id = GetThreadId();

    if (id == 1)
        return;

    ChangeThreadPriority(id, 0); // the threads of the game or menu do not run any more
    TerminateThread(1);
    DeleteThread(1);

    // The kernel hands out a freed ID only after all other free ones, so this takes those as well. They are left to
    // the exit, which deletes them in order: the next program's own threads start with 2 again.
    thread.func = (void *)leave;
    thread.stack = stack;
    thread.stack_size = stackSize;
    thread.gp_reg = &_gp;
    while ((id = CreateThread(&thread)) > 1)
        ;

    if (id == 1 && StartThread(id, arg) >= 0)
        for (;;) // a wakeup that was still pending ends the first sleep at once
            SleepThread();
}

#endif
