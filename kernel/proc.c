#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"

struct cpu cpus[NCPU];

struct proc proc[NPROC*2];

struct proc *initproc;

int nextpid = 1;
struct spinlock pid_lock;

extern void forkret(void);
static void freeproc(struct proc *p);

// globals to reference later
struct proc *run_q_head = 0;    
struct proc *run_q_tail = 0;

struct proc *exp_q_head = 0;    
struct proc *exp_q_tail = 0;

int exp_q_len = 0;
int run_q_len = 0;

struct spinlock mqss_lock;    // lock protecting the run queue itself
struct spinlock mqss_exp_lock;    // lock protecting the expired queue itself

int schedlog_ticks = 0;

extern char trampoline[]; // trampoline.S

// helps ensure that wakeups of wait()ing
// parents are not lost. helps obey the
// memory model when using p->parent.
// must be acquired before any p->lock.
struct spinlock wait_lock;

// Allocate a page for each process's kernel stack.
// Map it high in memory, followed by an invalid
// guard page.
void
proc_mapstacks(pagetable_t kpgtbl)
{
  struct proc *p;
  
  for(p = proc; p < &proc[NPROC*2]; p++) {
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
  
  initlock(&pid_lock, "nextpid");
  initlock(&wait_lock, "wait_lock");
  initlock(&mqss_lock, "mqss_runqueue");
  for(p = proc; p < &proc[NPROC*2]; p++) {
      initlock(&p->lock, "proc");
      p->state = UNUSED;
      p->kstack = KSTACK((int) (p - proc));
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
  if (!strncmp(SCHEDULING_POLICY, "MQSS", 4)) 
  {
    if (run_q_len >= NPROC) {
      if (exp_q_len >= NPROC){
        printf("\nfailed cuz of no space\n");
        return 0;}
        
      for(p = &proc[NPROC]; p < &proc[NPROC*2]; p++) {
        acquire(&p->lock);
        if(p->state == UNUSED) {
          goto found;
        } else {
          release(&p->lock);
        }
      }
      printf("\nno unused found in expired set\n");
    }
    for(p = proc; p < &proc[NPROC]; p++) {
      acquire(&p->lock);
      if(p->state == UNUSED) {
        goto found;
      } else {
        release(&p->lock);
      }
    }
    printf("\nno unused found in active set\n");

    
  } else
  {
    for(p = proc; p < &proc[NPROC]; p++) {
      acquire(&p->lock);
      if(p->state == UNUSED) {
        goto found;
      } else {
        release(&p->lock);
      }
    }
  }
  printf("\nfailed naturally\n");
  return 0;

found:
  p->pid = allocpid();
  p->state = USED;

  p->mqss_quantum_left = MQSS_PROC_QUANTUM;
  p->mqss_level = MQSS_STARTING_LEVEL;
  p->run_q_next = 0;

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

  if (strncmp(SCHEDULING_POLICY, "MQSS", 4) == 0) {
    if (run_q_len < NPROC) {
      mqss_enqueue(p);
    } else {
      mqss_exp_enqueue(p);
    }
  } 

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
  struct proc *p;

  p = allocproc();
  initproc = p;
  
  p->cwd = namei("/");

  p->state = RUNNABLE;

  release(&p->lock);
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

  safestrcpy(np->name, p->name, sizeof(p->name));

  pid = np->pid;

  release(&np->lock);

  acquire(&wait_lock);
  np->parent = p;
  release(&wait_lock);

  acquire(&np->lock);
  np->state = RUNNABLE;
  release(&np->lock);

  return pid;
}

// Pass p's abandoned children to init.
// Caller must hold wait_lock.
void
reparent(struct proc *p)
{
  struct proc *pp;

  for(pp = proc; pp < &proc[NPROC*2]; pp++){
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
    for(pp = proc; pp < &proc[NPROC*2]; pp++){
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
  struct proc *p;
  struct cpu *c = mycpu();
  c->proc = 0;

  // MQSS branch
  if(strncmp(SCHEDULING_POLICY, "MQSS", 4) == 0) {
    mqss_enqueue(proc); // enqueue sh on startup

    for(;;){
      intr_on();
      intr_off();   // idk i just copied rr for this one
      
      struct proc *p=0;

      // dequeue because if it returns to the scheduler it will be dequeued anyway
      struct proc* current = run_q_head; //  used to step thru queue
      while (current) {
        if (current->state == RUNNABLE) {
          p = current;
          break;
        }
        current = current->run_q_next;
      }

      if(!p)
      {
        // check if expired set has items and swap sets them to active set if they exist
        if (exp_q_len > 0) {
          struct proc *temp_head = exp_q_head;
          struct proc *temp_tail = exp_q_tail;

          // swapping heads and tails
          exp_q_head = run_q_head;
          exp_q_tail = run_q_tail;
          run_q_head = temp_head;
          run_q_tail = temp_tail;

          // swapping lengths
          int temp_len = exp_q_len;
          exp_q_len = run_q_len;
          run_q_len = temp_len;

          // swapping proc table pointers
          struct proc temp_proc[NPROC];
          for (int i = 0; i < NPROC; i++) {
            temp_proc[i] = proc[i];
          }
          
          for (int i = 0; i < NPROC; i++) {
            proc[i] = proc[i + NPROC];
          }

          for (int i = 0; i < NPROC; i++) {
            proc[i + NPROC] = temp_proc[i];
          }


          struct proc *prev = proc;
          for (struct proc *p2 = &proc[NPROC]; p2 < &proc[NPROC*2]; p2++) {
            if (run_q_len >= NPROC)
              break;
            if (p2->state == UNUSED)
              continue;
            mqss_exp_dequeue(prev, p2);
            mqss_enqueue(p2);
            prev=p2;
          }
        }
        

        // continue if active set now has runnable items
        if (run_q_len) {
          continue;
        }

        asm volatile("wfi");
        continue;// nothing runnable rn, i just took this from rr
      }

      acquire(&p->lock);
      
      p->state = RUNNING;
      c->proc = p;

      if (schedlog_ticks > 0) // if there are ticks remaining
      {
        struct proc *p2;
        printf("%d|active|0(0)", ticks);
        p2=run_q_head;

        while (p2)
        {
          printf(",[%d]%s:%d(%d)", p2->pid, p2->name, p2->state, p2->mqss_quantum_left);
          p2=p2->run_q_next;
        }

        printf("\n");

        printf("%d|expired|0(0)", ticks);
        p2=exp_q_head;
        while (p2)
        {
          printf(",[%d]%s:%d(%d)", p2->pid, p2->name, p2->state, p2->mqss_quantum_left);
          p2=p2->run_q_next;
        }
        printf("\n");

        schedlog_ticks--;
      }
  
      swtch(&c->context, &p->context);

      p->mqss_quantum_left--; // reduce quantum per tick (counter interrupt)
      
      c->proc = 0;

      
      // dequeue since control is back to scheduler
      acquire(&mqss_lock);
      current = run_q_head; //  used to step thru queue
      struct proc* prev = run_q_head;//  used to step thru queue
      while (current) {
        if (current->pid == p->pid) {
          p = mqss_dequeue(prev, current);
          break;
        }
        prev = current;
        current = current->run_q_next;
      }
      release(&mqss_lock);

      // replenish and requeue if exhausted
      if(p->state == RUNNABLE || p->state == SLEEPING){
        // this only works for phase 1&2!!!
        // for other phases, if proc quantum <= 0, enqueue in diff level
        // i.e. we only re-enqueue if there is quantum left
        if(p->mqss_quantum_left <= 0){ 
          p->mqss_quantum_left = MQSS_PROC_QUANTUM;
        }
        // should i handle sending to expired set here?
        mqss_enqueue(p); // p should be the same dequeued process so put it back
      }
      release(&p->lock);
    }
  }else {
    // RR branch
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

          if (schedlog_ticks > 0) // if there are ticks remaining
          {
            printf("%d|active|0(0)", ticks);
            for (struct proc *p2=proc; p<&proc[NPROC];p2++)
            {
              if (p2->state == UNUSED)
                continue;
              printf(",[%d]%s:%d(%d)", p2->pid, p2->name, p2->state, p2->mqss_quantum_left);
            }

            printf("\n");
            schedlog_ticks--;
          }
          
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
  struct proc *p;

  for(p = proc; p < &proc[NPROC*2]; p++) {
    if(p != myproc()){
      acquire(&p->lock);
      if(p->state == SLEEPING && p->chan == chan) {
        p->state = RUNNABLE;
      }
      release(&p->lock);
    }
  }
}

// Kill the process with the given pid.
// The victim won't exit until it tries to return
// to user space (see usertrap() in trap.c).
int
kill(int pid)
{
  struct proc *p;

  for(p = proc; p < &proc[NPROC]; p++){
    acquire(&p->lock);
    if(p->pid == pid){
      p->killed = 1;
      if(p->state == SLEEPING){
        // Wake process from sleep().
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


// enqueues in a fifo manner
void mqss_enqueue(struct proc* p) {
  acquire(&mqss_lock);

  // don't enqueue it if it's already in the queue (avoid circular linked list)
  struct proc *current = run_q_head;
  while(current) {
    if (current->pid == p->pid) {
      release(&mqss_lock);
      return;
    }
    current = current->run_q_next;
  }


  p->run_q_next = 0;

  // if there is a tail process, point its next to the incoming process
  // else, set the global head to incoming process
  if(run_q_tail) {
    run_q_tail->run_q_next = p;
  }else {
    run_q_head = p; 
  }

  run_q_tail = p;     // always true since fifo
  run_q_len++;

  release(&mqss_lock);
}

// enqueues in a fifo manner
void mqss_exp_enqueue(struct proc* p) {
  acquire(&mqss_lock);

  // don't enqueue it if it's already in the queue (avoid circular linked list)
  struct proc *current = exp_q_head;
  while(current) {
    if (current->pid == p->pid) {
      release(&mqss_lock);
      return;
    }
    current = current->run_q_next;
  }


  p->run_q_next = 0;

  // if there is a tail process, point its next to the incoming process
  // else, set the global head to incoming process
  if(exp_q_tail) {
    exp_q_tail->run_q_next = p;
  }else {
    exp_q_head = p; 
  }

  exp_q_tail = p;     // always true since fifo
  exp_q_len++;

  release(&mqss_lock);
}


// assume that parent has acquired mqss_lock!
struct proc* mqss_dequeue(struct proc* prev, struct proc* p) {
  if (!holding(&mqss_lock))
    panic("attempt to dequeue without holding mqss_lock");

  // this only happens if p is run_q_head
  if (prev == p) {
    run_q_head = p->run_q_next;   // cycle to next proc in queue, possibly void

    // if there was no next proc, set the tail to 0 as well
    if(!run_q_head) {
      run_q_tail = 0;
    }
  } else {
    prev->run_q_next = p->run_q_next; // set next pointer of prev to after p (can be void if p is tail)

    // if p is tail, set tail to prev
    if (!(p->run_q_next)) {
      run_q_tail = prev;
    }
  }

  p->run_q_next = 0;    // free pointer

  run_q_len--;

  return p;
}

// assume that parent has acquired mqss_lock!
struct proc* mqss_exp_dequeue(struct proc* prev, struct proc* p) {
  if (!holding(&mqss_lock))
    panic("attempt to dequeue without holding mqss_lock");

  // this only happens if p is run_q_head
  if (prev == p) {
    exp_q_head = p->run_q_next;   // cycle to next proc in queue, possibly void

    // if there was no next proc, set the tail to 0 as well
    if(!exp_q_head) {
      exp_q_tail = 0;
    }
  } else {
    prev->run_q_next = p->run_q_next; // set next pointer of prev to after p (can be void if p is tail)

    // if p is tail, set tail to prev
    if (!(p->run_q_next)) {
      exp_q_tail = prev;
    }
  }

  p->run_q_next = 0;    // free pointer

  exp_q_len--;

  return p;
}