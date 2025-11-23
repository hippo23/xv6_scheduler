#include "mqss.h"
#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include <iso646.h>

struct cpu cpus[NCPU];

struct proc proc[NPROC];
struct proc *initproc;
int nextpid = 1;
struct spinlock pid_lock;

extern void forkret(void);
static void freeproc(struct proc *p);
struct spinlock schedlog_lk;
int schedlog_ctr = 100;

extern char trampoline[]; // trampoline.S

// helps ensure that wakeups of wait()ing
// parents are not lost. helps obey the
// memory model when using p->parent.
// must be acquired before any p->lock.
struct spinlock wait_lock;

// Allocate a page for each process's kernel stack.
// Map it high in memory, followed by an invalid
// guard page.

int
allocpid()
{
  int pid;
  
  acquire(&pid_lock);
  pid = nextpid;
  nextpid = nextpid + 1;
  release(&pid_lock);

  return pid;
}

// Look in the process table for an UNUSED proc.
// If found, initialize state required to run in the kernel,
// and return with p->lock held.
// If there are no free procs, or a memory allocation fails, return 0.
static struct proc*
allocproc(void)
{
  struct proc *p;

  for(p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if(p->state == UNUSED) {
      goto found;
    } else {
      release(&p->lock);
    }
  }
  return 0;

found:
  p->pid = allocpid();
  p->state = USED;

  // Allocate a trapframe page.
  if((p->trapframe = (struct trapframe *)kalloc()) == 0){
    freeproc(p);
    release(&p->lock);
    return 0;
  }

  // An empty user page table.
  p->pagetable = proc_pagetable(p);
  if(p->pagetable == 0){
    freeproc(p);
    release(&p->lock);
    return 0;
  }

  // Set up new context to start executing at forkret,
  // which returns to user space.
  memset(&p->context, 0, sizeof(p->context));
  p->context.ra = (uint64)forkret;
  p->context.sp = p->kstack + PGSIZE;

  return p;
}

// ----- mqss -------
int act_set = 0;
struct spinlock act_set_lock;
struct queue queues[LEVELS * 2];
struct queue_node queue_nodes[NPROC];

void queueinit()
{
  initlock(&act_set_lock, "act_set_lock");
  initlock(&schedlog_lk, "schedlog_lock");
  struct queue *q;

  for (int i = 0; i < LEVELS; i++)
  {
    q = &queues[i];

    initlock(&q->lock, "queue_lock");
    q->abs_idx = i;
    q->set_idx = i;
    q->quantum = MQSS_LEVEL_QUANTUM;
    q->head = 0;
    q->tail = 0;
    q->size = 0;
  }

  for (int i = 0; i < LEVELS; i++)
  {
    q = &queues[i+LEVELS];

    initlock(&q->lock, "queue_lock");
    q->abs_idx = i + LEVELS;
    q->set_idx = i;
    q->quantum = MQSS_LEVEL_QUANTUM;
    q->head = 0;
    q->tail = 0;
    q->size = 0;
  }
}

void print_queue(struct queue *q)
{
  if (!holding(&q->lock))
    panic("print_queue: should be holding queue lock\n");

  struct queue_node *qn = q->head;
  printf("QUEUE %d,", q->abs_idx);
  while (qn != 0)
  {
    printf("%s [%d], ", qn->proc->name, qn->proc->pid);
    qn = qn->next;
  }
  printf("\n");
}


// need process lock as well as queue lock
void enqueue(struct proc *p, struct queue *q)
{
  if (!holding(&q->lock))
    panic("in enqueue, you must hold queue lock\n");

  if (!holding(&p->lock))
    panic("in enqueue, you must hold process lock\n");

  struct queue_node *tail = q->tail;
  struct queue_node *new = &queue_nodes[p->idx];
  if (tail){
    tail->next = new;
    new->next = 0;
    new->prev = tail;
    q->tail = new;
  } else {
    q->tail = new;
    q->head = new;
    new->next = 0;
    new->prev = 0;
  }
}

// need to hold queue lock
struct proc *dequeue(struct queue *q)
{
  if (!holding(&q->lock))
    panic("in dequeue, you must hold queue lock\n");

  struct queue_node *qn = q->head;

  while (qn != 0){
    struct proc *p = qn->proc;
    acquire(&p->lock);
    if (p->state == RUNNABLE){
      return p;
    } 
    release(&p->lock);
    qn = qn->next;
  }

  return 0;
}

void transfer_runnable(struct queue *o, struct queue *d)
{
  if (!holding(&o->lock))
    panic("transfer_runnable: should be holding origin lock");

  if (!holding(&d->lock))
    panic("transfer_runnable: should be holding destination lock");

  if (d->tail && o->head){
    d->tail->next = o->head;
    o->head->prev = d->tail;
    d->tail = o->tail;

    o->head = 0;
    o->tail = 0;
  } else if (o->head) {
    d->head = o->head;
    d->tail = o->tail;

    o->head = 0;
    o->tail = 0;
  }
}

void transfer_running(struct queue *o, struct queue *d)
{
  if (!holding(&o->lock))
    panic("transfer_runnable: should be holding origin lock");

  if (!holding(&d->lock))
    panic("transfer_runnable: should be holding destination lock");

  struct proc *p;
  for (p = proc; p < &proc[NPROC]; p++)
  {
    acquire(&p->lock);
    if (p->state == RUNNING && p->rlevel == o->set_idx)
    {
      p->quantum = MQSS_PROC_QUANTUM;
      // we no longer change rlevel, the expiring process
      // needs to know its origin so that if the level is currently expiring
      // we wait for the expiration to finish before trying anything
      p->level_exp = 1;
      enqueue(p, d);
    }
    release(&p->lock);
  }
}

void transfer_queue(struct queue *o, struct queue *d)
{
  if (!holding(&o->lock))
    panic("transfer_runnable: should be holding origin lock");

  if (!holding(&d->lock))
    panic("transfer_runnable: should be holding destination lock");

  transfer_runnable(o, d);
  transfer_running(o, d);
}

// no locks needed, will be acquired here (except the active set lock)
void change_set()
{
  if (!holding(&act_set_lock))
    panic("change_set: should be holding act_set_lock");

  struct queue *d, *o;

  d = &queues[I_QUEUE(!act_set, MQSS_STARTING_LEVEL)];
  
  for (int i = 0; i < LEVELS; i++)
  {
    o = &queues[I_QUEUE(act_set, i)];
    acquire(&o->lock);
    acquire(&d->lock);
    transfer_queue(o, d);
    release(&d->lock);
    release(&o->lock);
  }

  acquire(&d->lock);
  d->quantum = MQSS_LEVEL_QUANTUM;
  release(&d->lock);

  act_set = !act_set;
}

// assuming you hold the origin lock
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
      transfer_runnable(o, d);
      transfer_running(o, d);
      release(&d->lock);
      found = 1;
      break;
    }
  }

  if (!found){
    struct queue *d = &queues[I_QUEUE(act_set, MQSS_STARTING_LEVEL)];
    acquire(&d->lock);
    transfer_runnable(o, d);
    transfer_running(o, d);
    release(&d->lock);
  }

  o->quantum = MQSS_LEVEL_QUANTUM;
}

void remove_queue(struct queue *q, struct proc *p)
{
  if (!holding(&q->lock))
    panic("remove_queue: you are not holding the queue lock\n");

  if (!holding(&p->lock))
    panic("remove_queue: you are not holding the process lock\n");

  struct queue_node *qn = &queue_nodes[p->idx];
  struct queue_node *prev = qn->prev;
  struct queue_node *next = qn->next;

  if (prev)
    prev->next = next;
  else
    q->head = next;

  if (next)
    next->prev = prev;
  else
    q->tail = prev;
}

// assuming you hold the queue lock containing the process
void proc_q_exp(struct queue *o, struct proc *p)
{
  if (!holding(&act_set_lock))
    panic("proc_q_exp: should be holding act_set_lock\n");

  if (!holding(&o->lock))
    panic("proc_q_exp: should be holding queue lock\n");

  if (p->quantum > 0)
    panic("this process does not have an empty quantum");
  
  int found = 0;
  for (int i = p->rlevel + 1; i < LEVELS; i++)
  {
    struct queue *q = &queues[I_QUEUE(act_set, i)];
    acquire(&q->lock);
    if (q->quantum > 0)
    {
      acquire(&p->lock);

      remove_queue(q, p);

      enqueue(p, q);
      release(&p->lock);
      found = 1;
    }
    release(&q->lock);

    if (found)
      break;
  }

  if (!found) {
    // enqueue in starting of next 
    struct queue *q = &queues[I_QUEUE(!act_set, MQSS_STARTING_LEVEL)];
    acquire(&q->lock);
    if (q->quantum > 0)
    {
      acquire(&p->lock);
      enqueue(p, q);
      release(&p->lock);
    }
    release(&q->lock);
  }

  p->quantum = MQSS_PROC_QUANTUM;
}

void scheduler_mqss(){
  struct proc *p;
  struct queue *q, *end;
  struct cpu *c = mycpu();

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

      // for (int i = q->qr; i < q->qw; i++)
      // {
      //    struct proc *p = q->queue[i];
      //    printf("| %s |", p->name); 
      // }

      //  printf("\n");

      if ((p = dequeue(q)) != 0)
      {
        struct proc *p2;
        struct queue q2;
        printf("------------ current state of queue --------------\n");
        for (int ac = 0; ac < 2; ac++)
        {
          for (int lvl = 0; lvl < LEVELS; lvl++)
          {
            q2=queues[I_QUEUE(ac, lvl)];
            char *str_act_set = "active";
            if (ac)
            {
              str_act_set = "expired";
            }
            printf("%d|%s|%d(%d)", ticks, str_act_set, lvl, queues[I_QUEUE(ac, lvl)].quantum);
            for (struct queue_node *pi = q2.head; pi != 0; pi = pi->next)
            {
              p2=pi->proc;
              if (p2->pid == 0 && pi > 0) {
                break;
              }
              printf(",[%d]%s:%d(%d)", p2->pid, p2->name, p2->state, p2->quantum);
            }
            printf("\n");

          }
        }
        release(&q->lock);

        c->proc = p;
        p->state = RUNNING;
        p->rlevel = q->set_idx;
        p->slevel = q->abs_idx;

        
  // struct proc *p;
  // acquire(&tickslock);
  // ticks++;
  // wakeup(&ticks);

  // // disable all other expiring operations / change set operations
  // acquire(&act_set_lock);
  // acquire(&schedlog_lk);
  // if ((p = myproc()) != 0){
  //   printf("CPU %d: ", cpuid());
  //   printf("%d | %d | %d (%d), [%d] %s : %d (%d)\n", ticks, act_set, p->rlevel, queues[I_QUEUE(act_set, p->rlevel)].quantum, p->pid, p->name, p->state, p->quantum);
  //   schedlog_ctr--;
  // }
  // release(&schedlog_lk);
  // release(&act_set_lock);

  // release(&tickslock);

        printf("--------- process activity -------------\n");
        swtch(&c->context, &p->context);
        // printf("switching out of process: %s, CPU %d\n", p->name, cpuid());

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

void
mqss_wakeup(void *chan)
{
  struct proc *p;

  for(p = proc; p < &proc[NPROC]; p++) {
    if(p != myproc()){
      acquire(&p->lock);
      if(p->state == SLEEPING && p->chan == chan) {
        p->state = RUNNABLE;
      }
      release(&p->lock);
    }
  }
}

int
mqss_kill(int pid)
{
  struct proc *p;

  for(p = proc; p < &proc[NPROC]; p++){
    acquire(&p->lock);
    if(p->pid == pid){
      p->killed = 1;
      if(p->state == SLEEPING){
        p->state = RUNNABLE;
      }
      release(&p->lock);
      return 0;
    }
    release(&p->lock);
  }
  return -1;
}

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

int
mqss_fork(void)
{
  int i, pid;
  struct proc *np;
  struct proc *p = myproc();

  // Allocate process.
  if((np = allocproc()) == 0){
    return -1;
  }


  // Copy user memory from parent to child.
  if(uvmcopy(p->pagetable, np->pagetable, p->sz) < 0){
    freeproc(np);
    release(&np->lock);
    return -1;
  }
  np->sz = p->sz;

  // copy saved user registers.
  *(np->trapframe) = *(p->trapframe);

  // Cause fork to return 0 in the child.
  np->trapframe->a0 = 0;

  // increment reference counts on open file descriptors.
  for(i = 0; i < NOFILE; i++)
    if(p->ofile[i])
      np->ofile[i] = filedup(p->ofile[i]);
  np->cwd = idup(p->cwd);

  // printf("%s, %s\n", np->name, p->name);
  safestrcpy(np->name, p->name, sizeof(p->name));

  pid = np->pid;

  release(&np->lock);
  acquire(&wait_lock);
  np->parent = p;
  release(&wait_lock);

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
// ------- mqss ----------


void
proc_mapstacks(pagetable_t kpgtbl)
{
  struct proc *p;
  
  for(p = proc; p < &proc[NPROC]; p++) {
    char *pa = kalloc();
    if(pa == 0)
      panic("kalloc");
    uint64 va = KSTACK((int) (p - proc));
    kvmmap(kpgtbl, va, (uint64)pa, PGSIZE, PTE_R | PTE_W);
  }
}

// initialize the proc table.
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

      // initialize the nodes
      qn = &queue_nodes[i];
      initlock(&qn->lock, "nodelock");
      qn->next = 0;
      qn->proc = p;
      qn->prev = 0;
  }
}

// Must be called with interrupts disabled,
// to prevent race with process being moved
// to a different CPU.
int
cpuid()
{
  int id = r_tp();
  return id;
}

// Return this CPU's cpu struct.
// Interrupts must be disabled.
struct cpu*
mycpu(void)
{
  int id = cpuid();
  struct cpu *c = &cpus[id];
  return c;
}

// Return the current struct proc *, or zero if none.
struct proc*
myproc(void)
{
  push_off();
  struct cpu *c = mycpu();
  struct proc *p = c->proc;
  pop_off();
  return p;
}

// free a proc structure and the data hanging from it,
// including user pages.
// p->lock must be held.
static void
freeproc(struct proc *p)
{
  if(p->trapframe)
    kfree((void*)p->trapframe);
  p->trapframe = 0;
  if(p->pagetable)
    proc_freepagetable(p->pagetable, p->sz);
  p->pagetable = 0;
  p->sz = 0;
  p->pid = 0;
  p->parent = 0;
  p->name[0] = 0;
  p->chan = 0;
  p->killed = 0;
  p->xstate = 0;
  p->state = UNUSED;
}

// Create a user page table for a given process, with no user memory,
// but with trampoline and trapframe pages.
pagetable_t
proc_pagetable(struct proc *p)
{
  pagetable_t pagetable;

  // An empty page table.
  pagetable = uvmcreate();
  if(pagetable == 0)
    return 0;

  // map the trampoline code (for system call return)
  // at the highest user virtual address.
  // only the supervisor uses it, on the way
  // to/from user space, so not PTE_U.
  if(mappages(pagetable, TRAMPOLINE, PGSIZE,
              (uint64)trampoline, PTE_R | PTE_X) < 0){
    uvmfree(pagetable, 0);
    return 0;
  }

  // map the trapframe page just below the trampoline page, for
  // trampoline.S.
  if(mappages(pagetable, TRAPFRAME, PGSIZE,
              (uint64)(p->trapframe), PTE_R | PTE_W) < 0){
    uvmunmap(pagetable, TRAMPOLINE, 1, 0);
    uvmfree(pagetable, 0);
    return 0;
  }

  return pagetable;
}

// Free a process's page table, and free the
// physical memory it refers to.
void
proc_freepagetable(pagetable_t pagetable, uint64 sz)
{
  uvmunmap(pagetable, TRAMPOLINE, 1, 0);
  uvmunmap(pagetable, TRAPFRAME, 1, 0);
  uvmfree(pagetable, sz);
}

// Set up first user process.
void
userinit(void)
{
  mqss_userinit();
}

// Shrink user memory by n bytes.
// Return 0 on success, -1 on failure.
int
shrinkproc(int n)
{
  uint64 sz;
  struct proc *p = myproc();

  if(n > p->sz)
    return -1;

  sz = p->sz;
  sz = uvmdealloc(p->pagetable, sz, sz - n);
  p->sz = sz;
  return 0;
}

// Create a new process, copying the parent.
// Sets up child kernel stack to return as if from fork() system call.
int
fork(void)
{
  return mqss_fork();
}

// Pass p's abandoned children to init.
// Caller must hold wait_lock.
void
reparent(struct proc *p)
{
  struct proc *pp;

  for(pp = proc; pp < &proc[NPROC]; pp++){
    if(pp->parent == p){
      pp->parent = initproc;
      wakeup(initproc);
    }
  }
}

// Exit the current process.  Does not return.
// An exited process remains in the zombie state
// until its parent calls wait().
void
exit(int status)
{
  struct proc *p = myproc();

  if(p == initproc)
    panic("init exiting");

  // Close all open files.
  for(int fd = 0; fd < NOFILE; fd++){
    if(p->ofile[fd]){
      struct file *f = p->ofile[fd];
      fileclose(f);
      p->ofile[fd] = 0;
    }
  }

  begin_op();
  iput(p->cwd);
  end_op();
  p->cwd = 0;

  acquire(&wait_lock);

  // Give any children to init.
  reparent(p);

  // Parent might be sleeping in wait().
  wakeup(p->parent);
  
  acquire(&p->lock);

  p->xstate = status;
  p->state = ZOMBIE;

  release(&wait_lock);

  // Jump into the scheduler, never to return.
  sched();
  panic("zombie exit");
}

// Wait for a child process to exit and return its pid.
// Return -1 if this process has no children.
int
wait(uint64 addr)
{
  struct proc *pp;
  int havekids, pid;
  struct proc *p = myproc();

  acquire(&wait_lock);

  for(;;){
    // Scan through table looking for exited children.
    havekids = 0;
    for(pp = proc; pp < &proc[NPROC]; pp++){
      if(pp->parent == p){
        // make sure the child isn't still in exit() or swtch().
        acquire(&pp->lock);

        havekids = 1;
        if(pp->state == ZOMBIE){
          // Found one.
          pid = pp->pid;
          if(addr != 0 && copyout(p->pagetable, addr, (char *)&pp->xstate,
                                  sizeof(pp->xstate)) < 0) {
            release(&pp->lock);
            release(&wait_lock);
            return -1;
          }
          freeproc(pp);
          release(&pp->lock);
          release(&wait_lock);
          return pid;
        }
        release(&pp->lock);
      }
    }

    // No point waiting if we don't have any children.
    if(!havekids || killed(p)){
      release(&wait_lock);
      return -1;
    }
    
    // Wait for a child to exit.
    sleep(p, &wait_lock);  //DOC: wait-sleep
  }
}

// Per-CPU process scheduler.
// Each CPU calls scheduler() after setting itself up.
// Scheduler never returns.  It loops, doing:
//  - choose a process to run.
//  - swtch to start running that process.
//  - eventually that process transfers control
//    via swtch back to the scheduler.
void
scheduler(void)
{
  if (strncmp(SCHEDULING_POLICY, "MQSS", 4) == 0)
  {
    printf("Using Policy: %s\n", SCHEDULING_POLICY);
    scheduler_mqss();
  }
  struct proc *p;
  struct cpu *c = mycpu();

  c->proc = 0;
  for(;;){
    // The most recent process to run may have had interrupts
    // turned off; enable them to avoid a deadlock if all
    // processes are waiting. Then turn them back off
    // to avoid a possible race between an interrupt
    // and wfi.
    intr_on();
    intr_off();

    int found = 0;
    for(p = proc; p < &proc[NPROC]; p++) {
      acquire(&p->lock);
      if(p->state == RUNNABLE) {
        // Switch to chosen process.  It is the process's job
        // to release its lock and then reacquire it
        // before jumping back to us.
        p->state = RUNNING;
        c->proc = p;
        swtch(&c->context, &p->context);

        // Process is done running for now.
        // It should have changed its p->state before coming back.
        c->proc = 0;
        found = 1;
      }
      release(&p->lock);
    }
    if(found == 0) {
      // nothing to run; stop running on this core until an interrupt.
      asm volatile("wfi");
    }
  }
}

// Switch to scheduler.  Must hold only p->lock
// and have changed proc->state. Saves and restores
// intena because intena is a property of this
// kernel thread, not this CPU. It should
// be proc->intena and proc->noff, but that would
// break in the few places where a lock is held but
// there's no process.
void
sched(void)
{
  int intena;
  struct proc *p = myproc();

  if(!holding(&p->lock))
    panic("sched p->lock");
  if(mycpu()->noff != 1)
    panic("sched locks");
  if(p->state == RUNNING)
    panic("sched RUNNING");
  if(intr_get())
    panic("sched interruptible");

  intena = mycpu()->intena;
  swtch(&p->context, &mycpu()->context);
  mycpu()->intena = intena;
}

// Give up the CPU for one scheduling round.
void
yield(void)
{
  struct proc *p = myproc();
  acquire(&p->lock);
  p->state = RUNNABLE;
  sched();
  release(&p->lock);
}

// A fork child's very first scheduling by scheduler()
// will swtch to forkret.
void
forkret(void)
{
  extern char userret[];
  static int first = 1;
  struct proc *p = myproc();

  // Still holding p->lock from scheduler.
  release(&p->lock);

  if (first) {
    // File system initialization must be run in the context of a
    // regular process (e.g., because it calls sleep), and thus cannot
    // be run from main().
    fsinit(ROOTDEV);

    first = 0;
    // ensure other cores see first=0.
    __sync_synchronize();

    // We can invoke exec() now that file system is initialized.
    // Put the return value (argc) of exec into a0.
    p->trapframe->a0 = exec("/init", (char *[]){ "/init", 0 });
    if (p->trapframe->a0 == -1) {
      panic("exec");
    }
  }

  // return to user space, mimicing usertrap()'s return.
  prepare_return();
  uint64 satp = MAKE_SATP(p->pagetable);
  uint64 trampoline_userret = TRAMPOLINE + (userret - trampoline);
  ((void (*)(uint64))trampoline_userret)(satp);
}

// Sleep on wait channel chan, releasing condition lock lk.
// Re-acquires lk when awakened.
void
sleep(void *chan, struct spinlock *lk)
{
  struct proc *p = myproc();
  
  // Must acquire p->lock in order to
  // change p->state and then call sched.
  // Once we hold p->lock, we can be
  // guaranteed that we won't miss any wakeup
  // (wakeup locks p->lock),
  // so it's okay to release lk.

  acquire(&p->lock);  //DOC: sleeplock1
  release(lk);

  // Go to sleep.
  p->chan = chan;
  p->state = SLEEPING;

  sched();

  // Tidy up.
  p->chan = 0;

  // Reacquire original lock.
  release(&p->lock);
  acquire(lk);
}

// Wake up all processes sleeping on wait channel chan.
// Caller should hold the condition lock.
void
wakeup(void *chan)
{
  mqss_wakeup(chan);
}

// Kill the process with the given pid.
// The victim won't exit until it tries to return
// to user space (see usertrap() in trap.c).
int
kill(int pid)
{
  return mqss_kill(pid);
}

void
setkilled(struct proc *p)
{
  acquire(&p->lock);
  p->killed = 1;
  release(&p->lock);
}

int
killed(struct proc *p)
{
  int k;
  
  acquire(&p->lock);
  k = p->killed;
  release(&p->lock);
  return k;
}

// Copy to either a user address, or kernel address,
// depending on usr_dst.
// Returns 0 on success, -1 on error.
int
either_copyout(int user_dst, uint64 dst, void *src, uint64 len)
{
  struct proc *p = myproc();
  if(user_dst){
    return copyout(p->pagetable, dst, src, len);
  } else {
    memmove((char *)dst, src, len);
    return 0;
  }
}

// Copy from either a user address, or kernel address,
// depending on usr_src.
// Returns 0 on success, -1 on error.
int
either_copyin(void *dst, int user_src, uint64 src, uint64 len)
{
  struct proc *p = myproc();
  if(user_src){
    return copyin(p->pagetable, dst, src, len);
  } else {
    memmove(dst, (char*)src, len);
    return 0;
  }
}

// Print a process listing to console.  For debugging.
// Runs when user types ^P on console.
// No lock to avoid wedging a stuck machine further.
void
procdump(void)
{
  static char *states[] = {
  [UNUSED]    "unused",
  [USED]      "used",
  [SLEEPING]  "sleep ",
  [RUNNABLE]  "runble",
  [RUNNING]   "run   ",
  [ZOMBIE]    "zombie"
  };
  struct proc *p;
  char *state;

  printf("\n");
  for(p = proc; p < &proc[NPROC]; p++){
    if(p->state == UNUSED)
      continue;
    if(p->state >= 0 && p->state < NELEM(states) && states[p->state])
      state = states[p->state];
    else
      state = "???";
    printf("%d %s %s", p->pid, state, p->name);
    printf("\n");
  }
}
