PHASE 2 DOCUMENTATION

The following formatting will be used for documenting changes made in the phase1 branch:
[folder/file_name]
    + added 
    - removed
    ~ modified

[.gitignore]
    + added a line to ignore `.vscode/`. This is so that configs can be personalized without interfering with each other.

[Makefile]
    + added the following lines for the test programs:
    ```
    $U/_test_cpu\
	$U/_test_io\
	$U/_test_fork_cpu\
	$U/_test_fork_io\
	$U/_test_bg\
    ```
    + added handling for specifying `SCHEDULING_POLICY` in the CLI
        + (i.e. `SCHEDULING_POLICY=MQSS` or `SCHEDULING_POLICY=RR`).
        + this is defaulted to RR in `kernel/param.h`
[kernel/defs.h]
    + added lines for `mqss_enqueue`, `mqss_dequeue`, and `schedlog_ticks`
        + the first two are functions used in `kernel/proc.c` and need to be defined so they can be used throughout that file
        + `schedlog_ticks` is a global variable to be modified by `sys_schedlog`

[kernel/main.c]
    + added printout for current scheduling policy (set by `SCHEDULING_POLICY={POLICY}` in the CLI)

[kernel/mqss.h]
    + added initial constants according to section 3.1
        + since there is only 1 level, the MQSS_LEVEL_QUANTUM definition does not matter

[kernel/param.h]
    + added `#include mqss.h`
    + added `SCHEDULING_POLICY` fallback value
        defaults to "RR" if no flags were passed to `Makefile`

[kernel/proc.c]
    + added global references to the queue (`run_q_head`, `run_q_tail`)
    + added locks for the mqss linked list and `schedlog_ticks` (`mqss_lock`, `schedlog_lock`)
    + defined `schedlog_ticks` (global var)
    ```c
    struct proc *run_q_head = 0;    
    struct proc *run_q_tail = 0;

    struct proc *exp_q_head = 0;    
    struct proc *exp_q_tail = 0;

    struct spinlock mqss_lock;    // lock protecting the run queue itself
    struct spinlock mqss_exp_lock;    // lock protecting the expired queue itself
    struct spinlock schedlog_lock;    // lock protecting the schedlog_ticks

    int schedlog_ticks = 0;
    ```

    + added lines in the `procinit` function for initializing the new locks
    ```c
    initlock(&mqss_lock, "mqss_runqueue");
    initlock(&schedlog_lock, "schedlog");
    ```

    + added lines for setting default values of new `struct proc` fields in the `allocproc` function
    ```c
    p->mqss_quantum_left = MQSS_PROC_QUANTUM;
    p->mqss_level = MQSS_STARTING_LEVEL;
    p->run_q_next = 0;
    ```

    + added a call to `mqss_enqueue` in the `fork` function if the scheduling policy is mqss
    + added the `mqss_scheduler` function which handles MQSS scheduling
        + an infinite loop that does the following:
        1. scans the queue for RUNNABLE processes
        2. prints a formatted schedlog for the `schedlog` syscall (only if there are `schedlog_ticks` left)
        3. switches into the RUNNABLE process
        4. dequeues the process after it returns to the scheduler (as per section 2.4 of the docs)
        6. replenishes the process' quantum (if it is <= 0) if it is RUNNABLE or SLEEPING
        5. re-enqueues the process if it is RUNNABLE or SLEEPING

    ~ modified the `scheduler` function to include a call to `mqss_scheduler` if the policy was set to MQSS
        ~ proceeds to the default RR scheduler otherwise
    ~ modified the `scheduler` function to include a schedlog print of `schedlog_ticks > 0` (right before `swtch`)

    + added the `mqss_enqueue` function which handles enqueuing to the tail of the mqss linked list
    + added the `mqss_dequeue` function which handles dequeuing from the linked list
        + technically not dequeuing since it takes it from anywhere in the linked list not just the front
        + it does scan from the front so it's still FIFO
    
    ~ updated the `mqss_scheduler` to support swapping using the `exp_q_head` and `exp_q_tail` pointers
    ```c
    acquire(&mqss_lock);
    if (!p && exp_q_head) {
      // swap sets using linked list pointers
      struct proc *temp_head = exp_q_head;
      struct proc *temp_tail = exp_q_tail;
      exp_q_head = run_q_head;
      exp_q_tail = run_q_tail;
      run_q_head = temp_head;
      run_q_tail = temp_tail;

      struct proc *p2;
      while (exp_q_head) {
        // dequeue from old active
        p2 = mqss_exp_dequeue(exp_q_head, exp_q_head); // dequeue from front (head)

        // enqueue into new active
        release(&mqss_lock);
        mqss_enqueue(p2);
        acquire(&mqss_lock);
      }
    }
    release(&mqss_lock);
    ```
    + added two new functions `mqss_exp_enqueue` and `mqss_exp_dequeue` that do exactly what `mqss_enqueue` and `mqss_dequeue` do but with the new expired linked list

[kernel/proc.h]
    + added `mqss_quantum_left`, `run_q_next`, and `mqss_level` fields
    ```c
    int mqss_quantum_left;        // per-process time left
    struct proc* run_q_next;      // fifo implemented as linked list
    int mqss_level;               // for use in later phases
    ```

[user/user.h]
    + added `schedlog` definition

[user/usys.pl]
    + added `schedlog` definition

[kernel/syscall.c]
    + added `schedlog` to list of possible syscalls

[kernel/syscall.h]
    + added `SYS_schedlog` as syscall 24

[kernel/sysproc.c]
    + added the `sys_schedlog` function which just updates the global `schedlog_ticks` variable


[user/test_bg.c]
    + test for background process (cpu to i/o and back)
[user/test_cpu_.c]
    + test for cpu-dependent process
[user/test_fork_cpu.c]
    + test for forking on a cpu-dependent process
[user/test_fork_io.c]
    + test for forking on an io-dependent process
[user/test_io.c]
    + test for an io-dependent process