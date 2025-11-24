## PHASE 4 DOCUMENTATION

#### [kernel/proc.c]

- `+` added the `queues` array in line <--show line here-->
- `+` added the `queue_nodes` array in line <--show line here-->
- `+` added the `schedlog_lk` spinlock in line <--show line here-->
- `+` added the `act_set` binary integer in line <--show line here-->
- `+` added the `act_set_lock` spinlock in line <--show line here-->
- `+` added the `queueinit` function from lines <--show line here-->
- `+` added the `enqueue` function from lines <--show line here-->
- `+` added the `dequeue` function from lines <--show line here-->
- `+` added the `transfer_runnable` function from lines <--show line here-->
- `+` added the `transfer_running` function from lines <--show line here-->
- `+` added the `transfer_queue` function from lines <--show line here-->
- `+` added the `change_set` function from lines <--show line here-->
- `+` added the `level_q_exp` function from lines <--show line here-->
- `+` added the `remove_queue` function from lines <--show line here-->
- `+` added the `proc_q_exp` function from lines <--show line here-->
- `+` added the `scheduler_mqss` function from lines <--show line here-->
- `+` added the `mqss_wakeup` function from lines <--show line here-->
- `+` added the `mqss_kill` function from lines <--show line here-->
- `+` added the `mqss_userinit` function from lines <--show line here-->
- `+` added the `mqss_fork` function from lines <--show line here-->
- `+` added the `mqss_wait` function from lines <--show line here-->
- `+` added the `mqss_freeproc` function from lines <--show line here-->
- `~` modified the `procinit` function
- `~` modified the `userinit` function
- `~` modified the `fork` function
- `~` modified the `wakeup` function

#### [kernel/proc.h]

- `+` added a `struct queue` definition
- `+` added a `struct queue_node` definition
- `~` modified the `struct proc` definition

#### [kernel/trap.c]

- `~` modified the handling for clock interrupts in lines <--line here--> and <--line here-->
- `+` added `extern struct queue queues[]` in line <--line here-->
- `+` added `extern struct spinlock schedlog_lk` in line <--line here-->
- `+` added `extern int schedlog_ctr` in line <--line here-->
- `+` added `extern int act_set` in line <--line here-->
- `+` added `extern int act_set_lock` in line <--line here-->

#### [kernel/defs.h]

- `+` added `struct queue` in line <--line here-->
- `+` added `void scheduler_mqss(void) __attribute__((noreturn))` in line <--line here-->
- `+` added `void level_q_exp(struct queue *)` in line <--line here-->
- `+` added `void proc_q_exp(struct queue *, struct proc *)` in line <--line here-->
- `+` added `void queueinit(void)` in line <--line here-->
- `+` added `void remove_queue(struct queue *, struct proc *)` in line <--line here-->
- `~` modified handling for clock interrupts in lines 
