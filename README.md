## PHASE 5 DOCUMENTATION

#### [kernel/main.c]

- `+` added a call to `queueinit` for the initializing process. `queueinit` description mentioned in `proc.c` section.

#### [kernel/mqss.h]

- `+` added the following according to the specifications given.

    ```c
    #ifndef MQSS_H
    #define MQSS_H

    #define LEVELS 6
    #define MQSS_PROC_QUANTUM 10
    #define MQSS_LEVEL_QUANTUM 500
    #define MQSS_STARTING_LEVEL 0
    #define I_QUEUE(act, idx) act == 0 ? idx : idx + LEVELS

    #endif
    ```

#### [kernel/param.h]

- `+` added the following macros according to the specifications given.

    ```c
    #include "mqss.h"
    ...
    #ifndef SCHEDULING_POLICY
      #define SCHEDULING_POLICY "MQSS"
    #endif
    ```

#### [kernel/proc.c]

- `+` added the `queues` array.
  - This is all the queues of the `MQSS` scheduler, there being `LEVELS*2` of them for the `active` and `expired` set.
- `+` added the `queue_nodes` array.
- This is for each process to be able to be enqueued into the linked list structure in each `queue`.
- `+` added the `schedlog_lk` spinlock in line.
- `+` added the `act_set` binary integer in line
  - Used to signify what the active set currently is, `0` means `0` to `LEVELS-1`, and `1` means `LEVELS` to `LEVELS*2 - 1`.
- `+` added the `act_set_lock` spinlock.
  - Used when we want to keep the active set static throughout the critical section.
- `+` added the `queueinit` function
  - Used to initialize the queue with some default values in its fields i.e. `MQSS_LEVEL_QUANTUM` for quantum.
- `+` added the `enqueue` function.
  - Used to add a single process into a queue. Needs to hold the `queue` lock.
- `+` added the `dequeue` function .
  - Used to find (not remove) a single `RUNNABLE` process in a queue (or `0` if there aren't any).
- `+` added the `transfer_runnable` function
  - Used to transfer all processes that could be `RUNNABLE` again (includes `SLEEPING`) from one queue to another. You should hold the locks of both queues.
    - It does this by transferring / combining the linked-list of the origin queue with the linked-list of the destination queue.
  - There is the `reset` parameter that, when set to `1`, ignores the destination queue and re-enqueues all the processes into their respective starting levels (in phase 4 this would be `MQSS_STARTING_LEVEL` in the expired set).
- `+` added the `transfer_running` function
  - Used to mark a `RUNNING` process as running in a new queue. We need to set `level_exp` to `1` (explained in the edits for `trap.c`) and the `rlevel` to the `set_idx` of the destination queue.
  - We also reset the quantum of each process in accordance with the specifications.
  - There is also the `reset` parameter that, when set to `1`, sets the `rlevel` of the process to be equal to `MQSS_STARTING_LEVEL` instead of whatever value is in the destination queue.
- `+` added the `transfer_queue` function
  - Combines the transferring of both the potentially `RUNNABLE` and `RUNNING` processes into one function for ease of use.
- `+` added the `change_set` function.

    ```c
    void change_set()
    {
      if (!holding(&act_set_lock))
        panic("change_set: should be holding act_set_lock");

      struct queue *o;

      for (int i = 0; i < LEVELS; i++)
      {
        o = &queues[I_QUEUE(act_set, i)];
        acquire(&o->lock);
        o->quantum = MQSS_LEVEL_QUANTUM;
        transfer_queue(o, 0, 1);
        release(&o->lock);
      }

      act_set = !act_set;
    }
    ```

  - Called whenever we want to swap processes from the `active` set to the `expired` set.
  - We loop through all the queues of the `active` set starting from the highest priority and continue adding them to the starting queue in the expired set according to `MQSS_STARTING_LEVEL`
  - We call `transfer_queue` for each queue with `reset` set to `1` to mark that we want to ignore the destination queue and transfer them to their starting levels in the expired set.

- `+` added the `level_q_exp` function

    ```c
    void level_q_exp(struct queue *o)
    {
      if (!holding(&o->lock))
        panic("level_q_exp: should be holding origin lock\n");

      if (o->quantum > 0)
        panic("queue quantum is greater than zero\n");

      int found = 0;

      for (int i = o->set_idx + 1; i < LEVELS; i++)
      {
        struct queue *d = &queues[I_QUEUE(act_set, i)];
        if (d->quantum > 0)
        {
          acquire(&d->lock);
          transfer_queue(o, d, 0);
          release(&d->lock);
          found = 1;
          break;
        }
      }

      if (!found){
        struct queue *d = &queues[I_QUEUE(!act_set, MQSS_STARTING_LEVEL)];
        acquire(&d->lock);
        transfer_runnable(o, 0, 1);
        transfer_running(o, 0, 1);
        release(&d->lock);
      }


      o->quantum = MQSS_LEVEL_QUANTUM;
    }
    ```

  - Used whenever the local-level quanta expires.
  - It uses the `set_idx` of the expired queue to check all queues lower than it for any that have a quantum greater than zero.
  - If it cannot find any available queue in the `active` set, it transfers the contents of the expired queue to the `expired` set using `transfer_runnable` and `transfer_running` with `reset` set to `1`.
  - Once all the contents have been transferred, the quantum of the expired queue is replenished.

- `+` added the `remove_queue` function
  - Used to remove a process from a specific queue, both of which have to be passed in.
  - It is up to the user to pass in the correct queue that the process belongs to. This is to giving locking-order control to the user.
  - The implementation involves the regular process of removing a node from a doubly-linked list whilst setting the `head` and `tail` of the list appropriately.
- `+` added the `proc_q_exp` function
  - Called when a process quantum expires.
  - It uses `rlevel` to find any lower priority queue that has available quantum. If it finds one, it removes itself from the current queue it is in and enqueues itself into the new one.
  - If we cannot find any, then we remove it still and enqueue the process into its starting level in the expired set.
  - Throughout all this, you are expected to hold the lock of the queue that the process belongs to (this is to enforce the idea that if you want to do queue operations with a process, you need to hold the queue it belongs to first to avoid deadlock).
- `+` added the `scheduler_mqss` function

    ```c
    void scheduler_mqss(){
      struct proc *p;
      struct queue *q, *end;
      struct cpu *c = mycpu();
      int last_run = 0;

      c->proc = 0;
      for(;;)
      {
        intr_on();
        intr_off();

        acquire(&act_set_lock);
        int act_before = act_set;
        q = &queues[I_QUEUE(act_set, 0)];
        end = &queues[I_QUEUE(act_set, LEVELS)];
        release(&act_set_lock);

        int found = 0;
        for (q = &queues[I_QUEUE(act_set, 0)]; q < end; q++)
        {
          acquire(&q->lock);

          if ((p = dequeue(q)) != 0)
          {
            c->proc = p;
            p->state = RUNNING;
            p->rlevel = q->set_idx;
            p->slevel = q->abs_idx;

            if (p->pid != last_run){
              p->quantum--;
              q->quantum--;
            }
            release(&q->lock);

            swtch(&c->context, &p->context);

            last_run = p->pid;
            c->proc = 0;
            found = 1;
            release(&p->lock);
          } else {
            release(&q->lock);
          }

          if (found) {
            break;
          };
        }

        acquire(&act_set_lock);

        if (!found && act_before == act_set)
        {
          change_set();
        }
        release(&act_set_lock);

      }
    }
    ```

  - The scheduler is similar in nature to the vanilla `xv6` version. Its logic is as follows:
        1. Before we go through each queue, get the starting and ending values according to the current `active` set (make sure to lock `act_set_lock`).
        2. Once we have our start and end points, iterate through all the queues.
        3. We lock onto each queue we find and look for any `RUNNABLE` processes.
            1. If there are any `RUNNABLE` processes, we can release the `queue` lock, edit the state of the process appropriately (make sure that, if its newly enqueued and not previously running, it uses up one quantum tick) and `swtch` into its current context and continue with step iv of the parent list.
            2. Otherwise, we keep looping.
        4. When the process returns to the scheduler, we mark it as the process that was last-to-run and also say to the scheduler that we have found a process.
        5. We `break` if we have found a process in the previous steps, otherwise, we keep searching.
        6. If, at the end of the loop, we were able to find a process, there is no need to change the active set.
        7. If we did not find any process AND some other scheduler did not change the `active` set while we were going through the queues, run `change_set`.

- `+` added the `mqss_exit` function
  - Same as the regular exit function but also removes the running process from the queue by calling `remove_queue`.
- `+` added the `mqss_userinit` function

    ```c
    void
    mqss_userinit(void)
    {
      struct queue *q = &queues[I_QUEUE(act_set, MQSS_STARTING_LEVEL)];

      acquire(&act_set_lock);
      acquire(&q->lock);
      struct proc *p;

      p = allocproc();
      initproc = p;

      p->cwd = namei("/");

      enqueue(p, q);
      p->state = RUNNABLE;

      release(&p->lock);
      release(&q->lock);
      release(&act_set_lock);
    }
    ```

  - Same as the vanilla `userinit` function, except that we have to enqueue the process ,into the starting level as well.

- `+` added the `mqss_fork` function

    ```c
    int
    mqss_fork(void)
    {
      ...
      acquire(&act_set_lock);

      struct queue *q = &queues[I_QUEUE(act_set, MQSS_STARTING_LEVEL)];
      acquire(&q->lock);
      acquire(&np->lock);
      np->state = RUNNABLE;
      np->quantum = MQSS_PROC_QUANTUM;

      enqueue(np, q);

      release(&np->lock);
      release(&q->lock);

      release(&act_set_lock);

      return pid;
    }
    ```

  - Basically the vanilla `xv6` fork but enqueueing the new process into the starting level of the `active` set.

- `+` added the `priofork` function

    ```c
    int
    priofork(int priority)
    {
      if (priority >= LEVELS)
        panic("priofork: priority is not a valid value\n");

      int i, pid;
      struct proc *np;
      struct proc *p = myproc();

      if((np = allocproc()) == 0){
        printf("error with allocation\n");
        return -1;
      }


      if(uvmcopy(p->pagetable, np->pagetable, p->sz) < 0){
        printf("error with memory\n");
        freeproc(np);
        release(&np->lock);
        return -1;
      }
      np->sz = p->sz;

      *(np->trapframe) = *(p->trapframe);

      np->trapframe->a0 = 0;

      for(i = 0; i < NOFILE; i++)
        if(p->ofile[i])
          np->ofile[i] = filedup(p->ofile[i]);
      np->cwd = idup(p->cwd);

      safestrcpy(np->name, p->name, sizeof(p->name));

      pid = np->pid;

      release(&np->lock);
      acquire(&wait_lock);
      np->parent = p;
      release(&wait_lock);

      acquire(&act_set_lock);

      struct queue *q = &queues[I_QUEUE(act_set, priority)];
      acquire(&q->lock);
      acquire(&np->lock);
      np->state = RUNNABLE;
      np->quantum = MQSS_PROC_QUANTUM;
      np->start_level = priority;

      enqueue(np, q);

      release(&np->lock);
      release(&q->lock);

      release(&act_set_lock);

      return pid;
    }
    ```
  - takes in an integer `priority` to be used as starting level of a newly forked (child) process. Similar to the `fork` function but with custom code to assign a priorty level to a new process rather than place the process in the `MQSS_STARTING_LEVEL` default. 

- `~` modified the `procinit` function

    ```c
    void
    procinit(void)
    {
      struct proc *p;
      struct queue_node *qn;

      initlock(&pid_lock, "nextpid");
      initlock(&wait_lock, "wait_lock");
      for(int i = 0; i < NPROC; i++) {
          p = &proc[i];
          initlock(&p->lock, "proc");
          p->state = UNUSED;
          p->kstack = KSTACK((int) (p - proc));
          p->level_exp = 0;
          p->idx = i;
          p->start_level = MQSS_STARTING_LEVEL;

          // initialize the nodes
          qn = &queue_nodes[i];
          initlock(&qn->lock, "nodelock");
          qn->proc = p;
          qn->next = 0;
          qn->prev = 0;
      }
    }
    ```

  - We need to set the default values for the new attributes of `struct proc` including its index in the array, its starting level (`MQSS_STARTING_LEVEL` for phase four), `level_exp` to zero.
  - Since there are an equal amount of `queue_node` entities in the `queue_nodes` array, we can set the default values here too. (`prev` and `next` pointers to `NULL` and storing the right process). Note that the process it contains should never be changed.

- `~` modified the `userinit` function (default behaviour is renamed to `vanilla_userinit`)
  - To make sure we use the appropriate `userinit` function depending on the scheduling policy.
- `~` modified the `fork` function (default behaviour is renamed to `vanilla_fork`)
  - To make sure we use the appropriate `fork` function depending on the scheduling policy.
- `~` modified the `exit` function (default behaviour is renamed to `vanilla_exit`)
  - To make sure we use the appropriate `exit` function depending on the scheduling policy.

#### [kernel/defs.h]

- All the following are just for access in other files besides the file they are defined in.
  - `+` added `struct queue`
  - `+` added `void level_q_exp(struct queue *)`
  - `+` added `void proc_q_exp(struct proc *)`
  - `+` added `void queueinit(void)`
  - `+` added `void remove_queue(struct queue *, struct proc *)`
  - `+` added `void enqueue(struct proc *, struct queue *q)`
  - `+` added `int priofork(int)`
  - `+` added `extern int schedlog_ctr`
  - `+` added `void scheduler_mqss(void) __attribute__((noreturn))`

#### [kernel/trap.c]

- `~` modified the handling for clock interrupts in `usertrap()` and `kerneltrap()`
  - The changes first check the scheduling policy. If we are doing a round robin, we simply yield during a clock interrupt.
  - If the current policy is `MQSS`, we have to carry out the following steps:
    - Acquire the `act_set_lock` to ensure that the active set does not change throughout.
    - Find the queue the process was running in using `queues` and `p->rlevel` (which is set every time a process is chosen to run / the set is changed).
    - Acquire the lock of the queue that the process was running in.
    - Check whether or not some other process has already made the queue the process was run out of quantum.
      - If the quantum expiring was already handled by some other process, then we end the process from running and re-enqueue it in its new level at the very end, while setting `level_exp` back to `0` (`end of sequence`).
      - If the queue did not expire because of some other process, then we continue with the following steps.
    - Check if the queue quantum is negative, if so, run `level_q_exp` (behaviour is explained in the `proc.c` section).
    - Otherwise, decrement the quantum of the queue.
    - Check if the quantum of the process is below zero. If so, run `proc_q_exp` (behaviour is explained in the `proc.c` section).
    - If not, check if the queue of the process just expired. If so, stop running the process and re-enqueue it and the very end of its new level.
    - Otherwise, we simply decrement the quantum of the process.
    - At the very end, (regardless of what branch we took), we call `yield()` to make sure that if some higher-priority process is now in the queue during this time step, we end up running that instead.
- `+` added `extern struct queue queues[]` for usage in clock interrupt.
- `+` added `extern struct spinlock schedlog_lk`.
- `+` added `extern int schedlog_ctr`.
- `+` added `extern int act_set` for usage in clock interrupt.
- `+` added `extern int act_set_lock` for usage in clock interrupt.

#### [kernel/proc.h]

- `+` added `struct queue`

    ```c
    struct queue {
      struct spinlock lock;
      int set_idx;
      int abs_idx;
      int quantum;
      struct queue_node *head;
      struct queue_node *tail;
    };
    ```

  - The `spinlock` is to make sure that we can control the dequeueing and enqueueing of processes into the queue.
  - The `head` is the earliest process enqueued into the queue that is `RUNNABLE`, `RUNNING`, or `SLEEPING`.
  - The `tail` is the latest process enqueued into the queue that is `RUNNABLE`, `SLEEPING`, or `RUNNING`.
  - `set_idx` is the index of the queue in its specific set (`active` or `expired`). It can range from `0` to `LEVELS-1`.
  - `abs_idx` is the index of the queue in the entire `queues` array and can range from `0` to `LEVELS*2-1`.
  - `quantum` is used for `MQSS` local-level quanta.

- `+` added `struct queue_node`

    ```c
    struct queue_node {
      struct proc *proc;
      struct queue_node *next;
      struct queue_node *prev;
    };
    ```

  - Just a basic doubly linked-list node. Each process will have a single node corresponding to it so that we can enqueue and dequeue it from a `struct queue` (also avoids the possibility of duplicate copies since one process can only have one node).

- `~` modified `struct proc`

    ```c
    struct proc {
      ...
      int slevel;
      int rlevel;
      int quantum;
      int level_exp;
      int idx;
      int start_level;
      int just_ran;
    };
    ```

  - `slevel` is set whenever a process runs (since that is also the queue it should go to sleep in). If and when the process wakes up, it is enqueued to the queue with the corresponding ABSOLUTE (not relative to active set) index equal to `slevel`. Can range from `0` to `LEVELS*2 - 1`.
  - `rlevel` is the current queue the process is running in. It is set whenever we switch into the process. It is the index of the queue in its set (`active` or `expired`) and can range from `0` to `LEVELS-1`. Used for any routine that needs to know what queue the process came from.

#### [kernel/syscall.h]

- `+` added to access new system calls given in the specifications.

    ```c
    #define SYS_schedlog 24
    #define SYS_priofork 25
    ```

#### [kernel/syscall.c]

- `+` added to access new system calls given in the specifications.

    ```c
    ...
    extern uint64 sys_schedlog(void);
    extern uint64 sys_priofork(void);

    // An array mapping syscall numbers from syscall.h
    // to the function that handles the system call.
    static uint64 (*syscalls[])(void) = {
    ...
    [SYS_schedlog]   sys_schedlog,
    [SYS_priofork]   sys_priofork,
    };
    ```

#### [kernel/sysproc.c]

- `+` added the function `sys_schedlog`. We set the `schedlog_ticks` to how long we want to be logging and return `0`.

    ```c
    uint64
    sys_schedlog(void)
    {
    int schedlog_ticks;
    argint(0, &schedlog_ticks);
    schedlog_ctr = schedlog_ticks;
    return 0;
    }
    ```
    
- `+` added the function `sys_priofork`. We take in an integer argument (`priority`) using the `argint` function and return `priofork(priority)`;

    ```c
    uint64
    sys_priofork(void)
    {
      int priority;
      argint(0, &priority);
      return priofork(priority);
    }

    ```
    
#### [user/user.h]
- `+` added entries for schedlog and priofork

#### [user/usys.pl]
- `+` added entries for schedlog and priofork
    

#### [sanity_test.sh]
- `+` This is the sanity test program that performs unit tests to verify our implementation. It remakes xv6 using the different scheduling policies, runs the test_fork program, and outputs the test file logs to the sanity_check_logs directory. From there, it verifies that xv6 indeed ran with the correct scheduler, and that the schedlog format was correct. It then runs the sanity_test.py program for further verification (see below)

#### [sanity_test.py]
- `+` This is the secondary sanity test program. It parses the sanity check logs from the previous program, then verifies its correctness. It checks quantum replenishment and movement between the active and expired sets and displays any erroneous behaviors if found. 

#### [user/test_cpu.c]
- `+` This is the CPU-bound program that increments a dummy value 60000000*120 times. It satisfies the specifications as it does it computations without any sleep() or pause() calls. It runs for around 180 ticks which is the same as the other test programs.

#### [user/test_io.c]
- `+` This is the IO-bound program that increments that sleeps for 180 ticks. It satisfies the specifications as it does has only sleep() call, simulating  time-consuming IO operation. It runs for around 180 ticks which is the same as the other test programs.

#### [user/test_fork_cpu.c]
- `+` This is the program that forks to create 6 CPU-bound processes. Those programs do nothing but increment a dummy variable to simulate CPU work. It runs for around 180 ticks which is the same as the other test programs.

#### [user/test_fork_io.c]
- `+` This is the program that forks to create 6 IO-bound processes. Those processes do nothing but sleep(). It runs for around 180 ticks which is the same as the other test programs.

#### [user/test_background.c]
- `+` This is the program that alternates between a sleep() call and a busy loop that increments a dummy variable. It runs for around 180 ticks which is the same as the other test programs.
