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
struct queue queues[LEVELS * 2];

extern void forkret(void);
static void freeproc(struct proc *p);
struct spinlock schedlog_lk;
int schedlog_ctr = 0;

extern char trampoline[]; // trampoline.S

struct spinlock wait_lock;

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

  printf("\n");

  printf("did not find anything\n");
  return 0;

found:
  p->pid = allocpid();
  p->state = USED;

  // Allocate a trapframe page.
  if((p->trapframe = (struct trapframe *)kalloc()) == 0){
    printf("error with trapframe\n");
    freeproc(p);
    release(&p->lock);
    return 0;
  }

  p->pagetable = proc_pagetable(p);
  if(p->pagetable == 0){
    printf("error with pagetable\n");
    freeproc(p);
    release(&p->lock);
    return 0;
  }

  memset(&p->context, 0, sizeof(p->context));
  p->context.ra = (uint64)forkret;
  p->context.sp = p->kstack + PGSIZE;

  return p;
}

// ----- mqss -------
int act_set = 0;
struct spinlock act_set_lock;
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

void enqueue(struct proc *p, struct queue *q)
{
  if (!holding(&q->lock))
    panic("in enqueue, you must hold queue lock\n");

  if (!holding(&p->lock))
    panic("in enqueue, you must hold process lock\n");

  struct queue_node *tail = q->tail;
  struct queue_node *new = &queue_nodes[p->idx];

  new->next = 0;
  new->prev = 0;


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

void transfer_runnable(struct queue *o, struct queue *d, int reset)
{
  if (!holding(&o->lock))
    panic("transfer_runnable: should be holding origin lock");

  if (!reset){
    if (!holding(&d->lock))
      panic("transfer_runnable: should be holding destination lock");

    struct queue_node *qn = o->head;

    for (; qn != 0; qn = qn->next)
      qn->proc->quantum = MQSS_PROC_QUANTUM;

    if (d->tail && o->head){
      d->tail->next = o->head;
      o->head->prev = d->tail;
      d->tail = o->tail;
    } else if (o->head) {
      d->head = o->head;
      d->tail = o->tail;
      d->head->prev = 0;
    }

    o->head = 0;
    o->tail = 0;
  } else {
    // need to enqueue per process
    struct queue_node *qn = o->head;

    while(qn != 0){
      struct proc *p = qn->proc;
      qn->proc->quantum = MQSS_PROC_QUANTUM;
      struct queue *d = &queues[I_QUEUE(!act_set, p->start_level)];
      qn = qn->next;

      acquire(&d->lock);
      acquire(&p->lock);
      remove_queue(o, p);
      enqueue(p, d);
      release(&p->lock);
      release(&d->lock);
    }
  }
}

void transfer_running(struct queue *o, struct queue *d, int reset)
{
  if (!holding(&o->lock))
    panic("transfer_runnable: should be holding origin lock");

  if (!reset){
    if (!holding(&d->lock))
      panic("transfer_runnable: should be holding destination lock");

    struct proc *p;
    for (p = proc; p < &proc[NPROC]; p++)
    {
      acquire(&p->lock);
      if (p->state == RUNNING && p->rlevel == o->set_idx)
      {
        p->quantum = MQSS_PROC_QUANTUM;
        p->rlevel = d->set_idx;
        p->level_exp = 1;
      }
      release(&p->lock);
    }
  } else {
    struct proc *p;
    for (p = proc; p < &proc[NPROC]; p++)
    {
      acquire(&p->lock);
      if (p->state == RUNNING && p->rlevel == o->set_idx)
      {
        p->quantum = MQSS_PROC_QUANTUM;
        p->rlevel = p->start_level;
        p->level_exp = 1;
      }
      release(&p->lock);
    }
  }
}

void transfer_queue(struct queue *o, struct queue *d, int reset)
{
  if (!holding(&o->lock))
    panic("transfer_runnable: should be holding origin lock");

  if (!reset){
    if (!holding(&d->lock))
      panic("transfer_runnable: should be holding destination lock");
  }

  transfer_runnable(o, d, reset);
  transfer_running(o, d, reset);
}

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

void remove_queue(struct queue *q, struct proc *p)
{
  if (!holding(&q->lock))
    panic("remove_queue: you are not holding the queue lock\n");

  if (!holding(&p->lock))
    panic("remove_queue: you are not holding the process lock\n");

  struct queue_node *qn = &queue_nodes[p->idx];
  struct queue_node *prev = qn->prev;
  struct queue_node *next = qn->next;

  qn->prev = 0;
  qn->next = 0;

  if (prev)
    prev->next = next;
  else
    q->head = next;

  if (next)
    next->prev = prev;
  else
    q->tail = prev;
}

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

      remove_queue(o, p);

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
    struct queue *q = &queues[I_QUEUE(!act_set, p->start_level)];
    acquire(&q->lock);
    if (q->quantum > 0)
    {
      acquire(&p->lock);
      remove_queue(o, p);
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
        acquire(&schedlog_lk);
        if (schedlog_ctr > 0) {
          struct proc *p2;
          struct queue q2;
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
              schedlog_ctr--;

            }
          }
        }
        release(&schedlog_lk);

        c->proc = p;
        p->state = RUNNING;
        p->rlevel = q->set_idx;
        p->slevel = q->abs_idx;

        if (p->pid != last_run){
          p->quantum--;
          q->quantum--;
        }
        release(&q->lock);

        // printf("switching into %s [%d]\n", p->name, p->pid);
        swtch(&c->context, &p->context);
        // printf("switching out of %s [%d]\n", p->name, p->pid);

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
  printf("started forking\n");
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

  struct queue *q = &queues[I_QUEUE(act_set, MQSS_STARTING_LEVEL)];
  acquire(&q->lock);
  acquire(&np->lock);
  np->state = RUNNABLE;
  np->quantum = MQSS_PROC_QUANTUM;

  enqueue(np, q);

  release(&np->lock);
  release(&q->lock);

  release(&act_set_lock);

  // printf("finished forking\n");
  return pid;
}

static void
mqss_freeproc(struct proc *p, struct queue *q)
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
  remove_queue(q, p);
}


int
mqss_wait(uint64 addr)
{

  struct queue *q, *end;
  struct queue_node *qn;
  int havekids, pid;
  end = &queues[LEVELS*2];
  struct proc *p = myproc();

  acquire(&wait_lock);

  for (;;) {
    havekids = 0;
    for (q = &queues[0]; q < end; q++){
      acquire(&q->lock);
      for (qn = q->head; qn != 0; qn = qn->next){
        struct proc *pp = qn->proc;
        if(pp->parent == p){
          acquire(&pp->lock);

          havekids = 1;
          if(pp->state == ZOMBIE){
            pid = pp->pid;
            if(addr != 0 && copyout(p->pagetable, addr, (char *)&pp->xstate,
                                    sizeof(pp->xstate)) < 0) {
              release(&pp->lock);
              release(&q->lock);
              release(&wait_lock);
              return -1;
            }
            mqss_freeproc(pp, q);
            release(&pp->lock);
            release(&q->lock);
            release(&wait_lock);
            return pid;
          }
          release(&pp->lock);
        }
      }
      release(&q->lock);
    }

    if(!havekids || killed(p)){
      release(&wait_lock);
      return -1;
    }
    
    sleep(p, &wait_lock);  //DOC: wait-sleep
  }
}

int
priofork(int priority)
{
  printf("starting priofork\n");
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

  printf("finished priofork\n");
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

int
cpuid()
{
  int id = r_tp();
  return id;
}

struct cpu*
mycpu(void)
{
  int id = cpuid();
  struct cpu *c = &cpus[id];
  return c;
}

struct proc*
myproc(void)
{
  push_off();
  struct cpu *c = mycpu();
  struct proc *p = c->proc;
  pop_off();
  return p;
}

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

pagetable_t
proc_pagetable(struct proc *p)
{
  pagetable_t pagetable;

  // An empty page table.
  pagetable = uvmcreate();
  if(pagetable == 0)
    return 0;

  if(mappages(pagetable, TRAMPOLINE, PGSIZE,
              (uint64)trampoline, PTE_R | PTE_X) < 0){
    uvmfree(pagetable, 0);
    return 0;
  }

  if(mappages(pagetable, TRAPFRAME, PGSIZE,
              (uint64)(p->trapframe), PTE_R | PTE_W) < 0){
    uvmunmap(pagetable, TRAMPOLINE, 1, 0);
    uvmfree(pagetable, 0);
    return 0;
  }

  return pagetable;
}

void
proc_freepagetable(pagetable_t pagetable, uint64 sz)
{
  uvmunmap(pagetable, TRAMPOLINE, 1, 0);
  uvmunmap(pagetable, TRAPFRAME, 1, 0);
  uvmfree(pagetable, sz);
}

void
vanilla_userinit(void)
{
  struct proc *p;

  p = allocproc();
  initproc = p;
  
  p->cwd = namei("/");

  p->state = RUNNABLE;

  release(&p->lock);
}

void
userinit(void)
{
  if (strncmp(SCHEDULING_POLICY, "MQSS", 4) == 0){
    mqss_userinit();
  } else {
    vanilla_userinit(); 
  }
}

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

int
vanilla_fork(void)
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

int
fork(void)
{
  if (strncmp(SCHEDULING_POLICY, "MQSS", 4) == 0){
    return mqss_fork();
  } else {
    return vanilla_fork();
  }
}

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

void
exit(int status)
{
  struct proc *p = myproc();
  printf("%s [%d] is exiting\n", p->name, p->pid);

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

  reparent(p);

  wakeup(p->parent);
  
  acquire(&act_set_lock);
  struct queue *q = &queues[I_QUEUE(act_set, p->rlevel)];
  acquire(&q->lock);
  acquire(&p->lock);
  remove_queue(q, p);
  release(&q->lock);
  release(&act_set_lock);


  p->xstate = status;
  p->state = ZOMBIE;

  release(&wait_lock);

  sched();
  panic("zombie exit");
}

int vanilla_wait(uint64 addr)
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

int
wait(uint64 addr)
{
  if (strncmp(SCHEDULING_POLICY, "MQSS", 4) == 0){
    return vanilla_wait(addr);
  } else {
    return vanilla_wait(addr);
  }
}

void
scheduler(void)
{
  if (strncmp(SCHEDULING_POLICY, "MQSS", 4) == 0)
  {
    //printf("Using Policy: %s\n", SCHEDULING_POLICY);
    scheduler_mqss();
  }
  struct proc *p;
  struct cpu *c = mycpu();

  c->proc = 0;
  for(;;){
    intr_on();
    intr_off();

    int found = 0;
    for(p = proc; p < &proc[NPROC]; p++) {
      acquire(&p->lock);
      if(p->state == RUNNABLE) {
        p->state = RUNNING;
        c->proc = p;

        acquire(&schedlog_lk);
        if (schedlog_ctr > 0) {
          acquire(&schedlog_lk);
          printf("%d|active|0(0)", ticks);
          for (struct proc *p2 = proc; p2 < &proc[NPROC]; p2++)
          {
            if (p2->state == UNUSED)
              continue;
            printf(",[%d]%s:%d(%d)", p2->pid, p2->name, p2->state, p2->quantum);
          }
          printf("\n");
          schedlog_ctr--;
          release(&schedlog_lk);
        }
        release(&schedlog_lk);


        swtch(&c->context, &p->context);

        c->proc = 0;
        found = 1;
      }
      release(&p->lock);
    }
    if(found == 0) {
      asm volatile("wfi");
    }
  }
}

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

void
forkret(void)
{
  extern char userret[];
  static int first = 1;
  struct proc *p = myproc();
  p->cwd = namei("/");

  release(&p->lock);

  if (first) {
    fsinit(ROOTDEV);

    first = 0;
    __sync_synchronize();

    p->trapframe->a0 = exec("/init", (char *[]){ "/init", 0 });
    if (p->trapframe->a0 == -1) {
      panic("exec");
    }
  }

  prepare_return();
  uint64 satp = MAKE_SATP(p->pagetable);
  uint64 trampoline_userret = TRAMPOLINE + (userret - trampoline);
  ((void (*)(uint64))trampoline_userret)(satp);
}

void
sleep(void *chan, struct spinlock *lk)
{
  struct proc *p = myproc();

  if (strncmp(SCHEDULING_POLICY, "MQSS", 4) == 0){
    acquire(&act_set_lock);
    struct queue *q;

    q = &queues[I_QUEUE(act_set, p->rlevel)];
    // as was explained, if the level expires, it will set level_exp
    // to tell us that we just have to yield the process

    // if the level is still currently expiring, it must hold the 
    // level queue lock (which is never changed even when level expires
    // it is only set when a process is about to run). Such that either
    // this currently running process expires the level first or something
    // else will
    acquire(&q->lock);
    if (!p->level_exp){
      if (q->quantum < 0)
      {
        level_q_exp(q);
      } else {
        // don't do anything
      }

      if (p->quantum < 0)
      {
        // printf("process quantum expired\n");
        proc_q_exp(q, p);
        release(&q->lock);
        release(&act_set_lock);
      } else if (p->level_exp) {
        release(&q->lock);
        p->level_exp = 0;
        struct queue *q2 = &queues[I_QUEUE(act_set, p->rlevel)];
        acquire(&q2->lock);
        acquire(&p->lock);

        remove_queue(q2, p);
        enqueue(p, q2);

        release(&p->lock);
        release(&q2->lock);
        release(&act_set_lock);
      } else {
        // don't do anything
        release(&q->lock);
        release(&act_set_lock);
      }
    // if it did, we just yield immediately
    } else {
      // level expired, remove from new queue and put it in the back
      release(&q->lock);
      struct queue *q2 = &queues[I_QUEUE(act_set, p->rlevel)];
      p->level_exp = 0;
      acquire(&q2->lock);
      acquire(&p->lock);

      remove_queue(q2, p);
      enqueue(p, q2);

      release(&p->lock);
      release(&q2->lock);
      release(&act_set_lock);
    }
  }

  acquire(&p->lock);  //DOC: sleeplock1
  release(lk);

  p->chan = chan;
  p->state = SLEEPING;

  sched();

  p->chan = 0;

  release(&p->lock);
  acquire(lk);
}

void
vanilla_wakeup(void *chan)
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

void
wakeup(void *chan)
{
  if (strncmp(SCHEDULING_POLICY, "MQSS", 4) == 0){
    mqss_wakeup(chan);
  } else {
    vanilla_wakeup(chan);
  }
}

int
vanilla_kill(int pid)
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

int
kill(int pid)
{
  if (strncmp(SCHEDULING_POLICY, "MQSS", 4) == 0){
    return mqss_kill(pid);
  } else {
    return vanilla_kill(pid);
  }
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
