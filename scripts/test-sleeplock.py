#!/usr/bin/env python3
"""Test the real sleeping-lock source with a bounded private pthread/chan model.

The fixed Docker image compiles byte-identical sleeplock.c/.h. This host model
checks registration/wakeup interleavings; real kernel scheduling, signal frames,
interrupt state, and architecture ordering still require guest tests.
"""
import argparse
import datetime
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
IMAGE = 'zhouzhouyi/os-contest:20260510'
IMAGE_ID = 'sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d'

HARNESS = r'''
#define _GNU_SOURCE
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "types.h"
#include "spinlock.h"
#include "proc.h"
#define sleep model_sleep
#include "sleeplock_under_test.c"
#undef sleep
static _Atomic unsigned long checks, wake_calls, prep_calls, sleep_calls, slept_calls;
static _Atomic unsigned in_critical, high_water;
static _Thread_local struct proc *current;
static _Thread_local struct spinlock *held_guard;
static struct proc processes[9];
static struct sleeplock tested;
static unsigned protected_counter;
#define CHECK(expr) do { atomic_fetch_add(&checks,1); if(!(expr)) { \
 fprintf(stderr,"CHECK failed line%d: %s\n",__LINE__,#expr); abort(); } } while(0)
static struct timespec deadline(unsigned seconds)
{ struct timespec d;CHECK(!clock_gettime(CLOCK_REALTIME,&d));d.tv_sec+=seconds;return d; }
static void mutex_lock(pthread_mutex_t *m)
{ struct timespec d=deadline(8);CHECK(!pthread_mutex_timedlock(m,&d)); }
static void condition_wait(pthread_cond_t *condition,pthread_mutex_t *m)
{ struct timespec d=deadline(8);CHECK(!pthread_cond_timedwait(condition,m,&d)); }
static void join(pthread_t thread)
{ struct timespec d=deadline(15);CHECK(!pthread_timedjoin_np(thread,0,&d)); }
static pthread_mutex_t hook_lock=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t hook_condition=PTHREAD_COND_INITIALIZER;
static int sleep_gate_pid, sleep_gate_entered, sleep_gate_open;
static int hold_after_acquire, acquired_gate_open;
void initlock(struct spinlock *lock,char *name)
{ (void)name;CHECK(!pthread_mutex_init(&lock->mutex,0));lock->owner=0; }
void acquire(struct spinlock *lock)
{ CHECK(!held_guard);mutex_lock(&lock->mutex);CHECK(!lock->owner);lock->owner=current->pid;held_guard=lock; }
void release(struct spinlock *lock)
{
 CHECK(held_guard==lock && lock->owner==current->pid);
 /* Check the useful invariant at each guard publication: every registered
    channel has a counted waiter. Runnable, already-woken waiters may also count. */
 if(lock==&tested.lk) {
  unsigned registered=0;
  for(unsigned i=0;i<9;i++) {mutex_lock(&processes[i].mutex);registered+=processes[i].chan==&tested;CHECK(!pthread_mutex_unlock(&processes[i].mutex));}
  CHECK(registered<=tested.waiters && tested.waiters<=8);
  unsigned old=atomic_load(&high_water);if(tested.waiters>old)atomic_store(&high_water,tested.waiters);
 }
 held_guard=0;lock->owner=0;CHECK(!pthread_mutex_unlock(&lock->mutex));
}
struct proc *myproc(void) { CHECK(current);return current; }
void sleep_prepare(void *chan)
{
 CHECK(chan==&tested && held_guard==&tested.lk && tested.locked);
 mutex_lock(&current->mutex);current->chan=chan;current->prepared++;
 atomic_fetch_add(&prep_calls,1);CHECK(!pthread_cond_broadcast(&current->condition));
 CHECK(!pthread_mutex_unlock(&current->mutex));
}
int sleep_prepare_interruptible(void *chan)
{
 CHECK(chan==&tested && held_guard==&tested.lk && tested.locked);
 mutex_lock(&current->mutex);
 if(current->signal || current->killed) {current->chan=0;CHECK(!pthread_mutex_unlock(&current->mutex));return -1;}
 current->chan=chan;current->prepared++;atomic_fetch_add(&prep_calls,1);
 CHECK(!pthread_cond_broadcast(&current->condition));CHECK(!pthread_mutex_unlock(&current->mutex));return 0;
}
void model_sleep(void)
{
 CHECK(!held_guard);atomic_fetch_add(&sleep_calls,1);
 mutex_lock(&hook_lock);
 if(sleep_gate_pid==current->pid && !sleep_gate_entered) {
  sleep_gate_entered=1;CHECK(!pthread_cond_broadcast(&hook_condition));
  while(!sleep_gate_open)condition_wait(&hook_condition,&hook_lock);
 }
 CHECK(!pthread_mutex_unlock(&hook_lock));
 mutex_lock(&current->mutex);
 if(current->chan) {
  current->sleeping=1;atomic_fetch_add(&slept_calls,1);
  CHECK(!pthread_cond_broadcast(&current->condition));
  while(current->chan)condition_wait(&current->condition,&current->mutex);
  current->sleeping=0;
 }
 CHECK(!pthread_mutex_unlock(&current->mutex));
}
void wakeup(void *chan)
{
 CHECK(chan==&tested && held_guard==&tested.lk);
 CHECK(tested.waiters>0);atomic_fetch_add(&wake_calls,1);
 for(unsigned i=0;i<9;i++) {
  struct proc *p=&processes[i];mutex_lock(&p->mutex);
  if(p->chan==chan) {p->chan=0;CHECK(!pthread_cond_broadcast(&p->condition));}
  CHECK(!pthread_mutex_unlock(&p->mutex));
 }
}

void panic(const char *message)
{
 fprintf(stderr,"unexpected kernel panic: %s\n",message);
 abort();
}

static void reset(void)
{
 static int live;
 if(live)CHECK(!pthread_mutex_destroy(&tested.lk.mutex));
 memset(&tested,0,sizeof(tested));
 for(unsigned i=0;i<9;i++) {
  struct proc *p=&processes[i];mutex_lock(&p->mutex);
  CHECK(!p->chan && !p->sleeping && !p->sleep_locks);
  p->signal=p->killed=p->prepared=p->acquired=p->finished=0;
  CHECK(!pthread_mutex_unlock(&p->mutex));
 }
 sleep_gate_pid=sleep_gate_entered=sleep_gate_open=hold_after_acquire=acquired_gate_open=0;
 atomic_store(&wake_calls,0);atomic_store(&prep_calls,0);atomic_store(&sleep_calls,0);atomic_store(&slept_calls,0);
 atomic_store(&in_critical,0);protected_counter=0;current=&processes[0];
 initsleeplock(&tested,"host fixture");live=1;
 CHECK(!tested.waiters && !tested.locked && !tested.owner_cookie);
}
static unsigned waiters(void)
{ acquire(&tested.lk);unsigned n=tested.waiters;release(&tested.lk);return n; }
static void owner_enter(void)
{
 CHECK(holdingsleep(&tested));
 CHECK(tested.owner_cookie==current->task_cookie && current->sleep_locks==1);
 CHECK(atomic_fetch_add(&in_critical,1)==0);
 protected_counter++;
}
static void owner_leave(void)
{
 CHECK(atomic_fetch_sub(&in_critical,1)==1);
 releasesleep(&tested);
 CHECK(!current->sleep_locks);
}
static void test_owner_cookie(void)
{
 for(unsigned interruptible=0;interruptible<2;interruptible++) {
  reset();
  if(interruptible)CHECK(!acquiresleep_interruptible(&tested));else acquiresleep(&tested);
  owner_enter();
  struct proc *owner=current;
  int original_pid=owner->pid;
  uint64 cookie=owner->task_cookie;
  CHECK(cookie>0xffffffffUL && cookie!=processes[1].task_cookie);
  // A future de_thread may rename the visible TID while the same task owns
  // an internal lock. Identity must follow the task rather than its number.
  owner->pid=processes[1].pid;
  CHECK(holdingsleep(&tested) && tested.owner_cookie==cookie);
  // The same visible ID on another task must not grant ownership.
  current=&processes[1];
  CHECK(current->pid==owner->pid && !holdingsleep(&tested));
  current=owner;
  CHECK(holdingsleep(&tested));
  owner->pid=original_pid;
  owner_leave();
  CHECK(!holdingsleep(&tested) && !tested.owner_cookie && !waiters());
  CHECK(!atomic_load(&wake_calls) && !atomic_load(&prep_calls) && !atomic_load(&sleep_calls));
 }
}
static void set_result(struct proc *p,int result)
{ mutex_lock(&p->mutex);p->result=result;p->finished=1;CHECK(!pthread_cond_broadcast(&p->condition));CHECK(!pthread_mutex_unlock(&p->mutex)); }
struct worker_args { unsigned slot,interruptible,iterations; };
static void *worker(void *opaque)
{
 struct worker_args *arg=opaque;current=&processes[arg->slot];CHECK(!holdingsleep(&tested));
 for(unsigned i=0;i<arg->iterations;i++) {
  int rc=0;
  if(arg->interruptible)rc=acquiresleep_interruptible(&tested);else acquiresleep(&tested);
  if(rc<0) {set_result(current,rc);return 0;}
  owner_enter();mutex_lock(&current->mutex);current->acquired++;
  CHECK(!pthread_cond_broadcast(&current->condition));CHECK(!pthread_mutex_unlock(&current->mutex));
  mutex_lock(&hook_lock);
  if(hold_after_acquire) {
   CHECK(!pthread_cond_broadcast(&hook_condition));
   while(!acquired_gate_open)condition_wait(&hook_condition,&hook_lock);
  }
  CHECK(!pthread_mutex_unlock(&hook_lock));
  if(!(i%7))sched_yield();owner_leave();
 }
 set_result(current,0);return 0;
}
static pthread_t start_worker(struct worker_args *args)
{ pthread_t t;CHECK(!pthread_create(&t,0,worker,args));return t; }
static void wait_registered(unsigned slot,unsigned prepared)
{
 struct proc *p=&processes[slot];mutex_lock(&p->mutex);
 while(p->prepared<prepared || !p->sleeping)condition_wait(&p->condition,&p->mutex);
 CHECK(!pthread_mutex_unlock(&p->mutex));
}
static void wait_finished(unsigned slot)
{ struct proc *p=&processes[slot];mutex_lock(&p->mutex);while(!p->finished)condition_wait(&p->condition,&p->mutex);CHECK(!pthread_mutex_unlock(&p->mutex)); }
static void signal_waiter(unsigned slot,int killed)
{
 struct proc *p=&processes[slot];mutex_lock(&p->mutex);
 if(killed)p->killed=1;else p->signal=1;
 p->chan=0;CHECK(!pthread_cond_broadcast(&p->condition));CHECK(!pthread_mutex_unlock(&p->mutex));
}
static void test_uncontended(void)
{
 reset();
 for(unsigned i=0;i<2000;i++) {
  if(i&1)CHECK(!acquiresleep_interruptible(&tested));else acquiresleep(&tested);
  owner_enter();owner_leave();CHECK(!holdingsleep(&tested));
 }
 CHECK(protected_counter==2000 && !waiters());
 CHECK(!atomic_load(&wake_calls) && !atomic_load(&prep_calls) && !atomic_load(&sleep_calls));
}
static void test_prepare_before_sleep(void)
{
 for(unsigned interruptible=0;interruptible<2;interruptible++) {
  reset();acquiresleep(&tested);owner_enter();
  sleep_gate_pid=processes[1].pid;
  struct worker_args arg={1,interruptible,1};pthread_t t=start_worker(&arg);
  mutex_lock(&hook_lock);while(!sleep_gate_entered)condition_wait(&hook_condition,&hook_lock);CHECK(!pthread_mutex_unlock(&hook_lock));
  CHECK(waiters()==1);owner_leave();CHECK(atomic_load(&wake_calls)==1);
  /* The registered worker has not returned from its gate yet. */
  acquiresleep(&tested);releasesleep(&tested);
  CHECK(waiters()==1 && atomic_load(&wake_calls)==1);
  mutex_lock(&hook_lock);sleep_gate_open=1;CHECK(!pthread_cond_broadcast(&hook_condition));CHECK(!pthread_mutex_unlock(&hook_lock));
  join(t);CHECK(processes[1].result==0 && processes[1].acquired==1);
  CHECK(!waiters() && !atomic_load(&slept_calls) && protected_counter==2);
 }
}
static void test_multiple_and_rearm(void)
{
 reset();acquiresleep(&tested);owner_enter();hold_after_acquire=1;
 struct worker_args a={1,0,1},b={2,1,1};pthread_t ta=start_worker(&a),tb=start_worker(&b);
 wait_registered(1,1);wait_registered(2,1);CHECK(waiters()==2);
 acquire(&tested.lk);wakeup(&tested);release(&tested.lk); /* condition remains locked */
 wait_registered(1,2);wait_registered(2,2);CHECK(waiters()==2 && holdingsleep(&tested));
 owner_leave();
 mutex_lock(&hook_lock);
 for(;;) {
  unsigned total=0;
  for(unsigned i=1;i<=2;i++) {mutex_lock(&processes[i].mutex);total+=processes[i].acquired;CHECK(!pthread_mutex_unlock(&processes[i].mutex));}
  if(total==1)break;
  condition_wait(&hook_condition,&hook_lock);
 }
 CHECK(!pthread_mutex_unlock(&hook_lock));
 /* One owner is held at the gate; force the other to rearm for that owner. */
 mutex_lock(&processes[1].mutex);unsigned other=processes[1].acquired?2:1;CHECK(!pthread_mutex_unlock(&processes[1].mutex));
 wait_registered(other,3);CHECK(waiters()==1);
 mutex_lock(&hook_lock);acquired_gate_open=1;CHECK(!pthread_cond_broadcast(&hook_condition));CHECK(!pthread_mutex_unlock(&hook_lock));
 join(ta);join(tb);CHECK(processes[1].acquired==1 && processes[2].acquired==1);
 CHECK(!waiters() && protected_counter==3 && !atomic_load(&in_critical));
 CHECK(atomic_load(&wake_calls)>=3);
}
static void test_interruptions(void)
{
 for(unsigned killed=0;killed<2;killed++) {
  reset();acquiresleep(&tested);owner_enter();
  if(killed)processes[1].killed=1;else processes[1].signal=1;
  struct worker_args a={1,1,1};pthread_t t=start_worker(&a);join(t);
  CHECK(processes[1].result==-1 && !processes[1].acquired && !waiters());
  CHECK(!atomic_load(&prep_calls) && !atomic_load(&sleep_calls));
  owner_leave();CHECK(!atomic_load(&wake_calls));
  reset();acquiresleep(&tested);owner_enter();t=start_worker(&a);wait_registered(1,1);CHECK(waiters()==1);
  signal_waiter(1,killed);wait_finished(1);join(t);
  CHECK(processes[1].result==-1 && !processes[1].acquired && !waiters());
  unsigned before=atomic_load(&wake_calls);owner_leave();CHECK(atomic_load(&wake_calls)==before);
  /* Signal after registration but before sleep() checks the saved chan. */
  reset();acquiresleep(&tested);owner_enter();sleep_gate_pid=processes[1].pid;t=start_worker(&a);
  mutex_lock(&hook_lock);while(!sleep_gate_entered)condition_wait(&hook_condition,&hook_lock);CHECK(!pthread_mutex_unlock(&hook_lock));
  CHECK(waiters()==1);signal_waiter(1,killed);
  mutex_lock(&hook_lock);sleep_gate_open=1;CHECK(!pthread_cond_broadcast(&hook_condition));CHECK(!pthread_mutex_unlock(&hook_lock));
  join(t);CHECK(processes[1].result==-1 && !waiters() && !atomic_load(&slept_calls));
  owner_leave();CHECK(!atomic_load(&wake_calls));
  /* Internal, non-interruptible lock acquisition still waits through signals. */
  reset();acquiresleep(&tested);owner_enter();
  struct worker_args internal={1,0,1};t=start_worker(&internal);wait_registered(1,1);
  signal_waiter(1,killed);wait_registered(1,2);CHECK(waiters()==1 && holdingsleep(&tested));
  owner_leave();join(t);CHECK(processes[1].result==0 && processes[1].acquired==1 && !waiters());
 }
 /* Existing semantics check interruption only when waiting on a held lock. */
 reset();processes[0].signal=1;CHECK(!acquiresleep_interruptible(&tested));owner_enter();owner_leave();
}
static pthread_barrier_t stress_gate;
static void *stress_reader(void *opaque)
{
 int rc=pthread_barrier_wait(&stress_gate);CHECK(rc==0 || rc==PTHREAD_BARRIER_SERIAL_THREAD);
 return worker(opaque);
}
static void test_stress(void)
{
 reset();pthread_t threads[8];struct worker_args args[8];CHECK(!pthread_barrier_init(&stress_gate,0,8));
 for(unsigned i=0;i<8;i++) {args[i]=(struct worker_args){i+1,i&1,1000};CHECK(!pthread_create(&threads[i],0,stress_reader,&args[i]));}
 for(unsigned i=0;i<8;i++)join(threads[i]);CHECK(!pthread_barrier_destroy(&stress_gate));
 CHECK(protected_counter==8000 && !waiters() && !atomic_load(&in_critical));
 for(unsigned i=1;i<9;i++)CHECK(processes[i].result==0 && processes[i].acquired==1000);
 CHECK(atomic_load(&prep_calls)>0 && atomic_load(&wake_calls)>0);
}
int main(void)
{
 alarm(100);
 for(unsigned i=0;i<9;i++) {processes[i].pid=i+1;processes[i].task_cookie=0x1c0000000UL+i+1;CHECK(!pthread_mutex_init(&processes[i].mutex,0));CHECK(!pthread_cond_init(&processes[i].condition,0));}
 current=&processes[0];test_owner_cookie();test_uncontended();test_prepare_before_sleep();test_multiple_and_rearm();test_interruptions();test_stress();
 CHECK(!pthread_mutex_destroy(&tested.lk.mutex));
 for(unsigned i=0;i<9;i++) {CHECK(!pthread_mutex_destroy(&processes[i].mutex));CHECK(!pthread_cond_destroy(&processes[i].condition));}
 CHECK(!pthread_mutex_destroy(&hook_lock));CHECK(!pthread_cond_destroy(&hook_condition));
 printf("{\"passed\":true,\"checks\":%lu,\"stress_acquisitions\":8000,\"max_registered_waiters\":%u,\"stress_wake_calls\":%lu,\"stress_prepare_calls\":%lu}\n",
  atomic_load(&checks),atomic_load(&high_water),atomic_load(&wake_calls),atomic_load(&prep_calls));
 return 0;
}
'''

STUBS = {
    # The pthread model uses the SMP path. UP interrupt exclusion is tested in QEMU.
    'arch.h': 'static inline int arch_irq_save(void) { abort(); }\n'
              'static inline void intr_on(void) { abort(); }\n',
    'boot/boot.h': 'static const struct { int cpu_count; } boot_info = { 2 };\n'
                   'static struct { struct proc *proc; } cpus[2];\n',
    'memlayout.h': '',
    'spinlock.h': '''#ifndef HOST_SPINLOCK_H\n#define HOST_SPINLOCK_H\n#include <pthread.h>\nstruct spinlock { pthread_mutex_t mutex; int owner; };\nvoid initlock(struct spinlock *, char *);\nvoid acquire(struct spinlock *);\nvoid release(struct spinlock *);\n#endif\n''',
    'proc.h': '''#ifndef HOST_PROC_H\n#define HOST_PROC_H\n#include <pthread.h>\nstruct proc { int pid; uint64 task_cookie; pthread_mutex_t mutex; pthread_cond_t condition; void *chan; unsigned sleeping,signal,killed,prepared,acquired,finished,sleep_locks; int result; };\nstruct proc *myproc(void);\nstatic inline uint64 proc_task_cookie(const struct proc *p) { return p->task_cookie; }\n#endif\n''',
    'defs.h': '''void sleep_prepare(void *);\nint sleep_prepare_interruptible(void *);\nvoid model_sleep(void);\nvoid wakeup(void *);\nvoid panic(const char *) __attribute__((noreturn));\n''',
}


def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, default=ROOT / 'kernel',
                        help='Directory containing real sleeplock.c and sleeplock.h, or the .c path')
    parser.add_argument('--output', type=Path)
    parser.add_argument('--docker-bin', default=os.environ.get('DOCKER_BIN', 'docker'))
    args = parser.parse_args()
    source = args.source.resolve()
    if source.is_file():
        source = source.parent
    if args.output:
        out = args.output.resolve()
        out.mkdir(parents=True, exist_ok=False)
    else:
        (ROOT / 'logs/run').mkdir(parents=True, exist_ok=True)
        out = Path(tempfile.mkdtemp(prefix='sleeplock-host-', dir=ROOT / 'logs/run'))
    bound = {}
    for name in ['sleeplock.c', 'sleeplock.h']:
        original = source / name
        bound[str(original)] = sha(original)
        shutil.copyfile(original, out / ('sleeplock_under_test.c' if name.endswith('.c') else name))
    for name in ['types.h', 'param.h']:
        original = ROOT / 'kernel' / name
        bound[str(original)] = sha(original)
        shutil.copyfile(original, out / name)
    (out / "boot").mkdir()
    for name, text in STUBS.items():
        (out / name).write_text(text)
    (out / 'test.c').write_text(HARNESS)
    actual_image = subprocess.check_output([args.docker_bin, 'image', 'inspect', IMAGE,
                                            '--format', '{{.Id}}'], text=True).strip()
    if actual_image != IMAGE_ID:
        raise RuntimeError(f'Docker image differs from the fixed environment: {actual_image}')
    command = [args.docker_bin, 'run', '--rm', '--network', 'none',
               '--name', 'whu-' + out.name[-45:], '--mount', f'type=bind,src={out},dst=/work',
               '-w', '/work', IMAGE, 'bash', '-eu', '-c',
               'cc -std=gnu11 -O2 -g -Wall -Wextra -Werror -Wno-misleading-indentation '
               '-pthread -I. test.c -o test; ./test > optimized.json; '
               'cc -std=gnu11 -O1 -g -Wall -Wextra -Werror -Wno-misleading-indentation '
               '-fsanitize=address,undefined -fno-omit-frame-pointer -pthread -I. test.c -o sanitized; '
               'ASAN_OPTIONS=detect_leaks=1 ./sanitized > sanitized.json']
    started = datetime.datetime.now(datetime.timezone.utc)
    result = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=240)
    (out / 'docker.stdout').write_bytes(result.stdout)
    (out / 'docker.stderr').write_bytes(result.stderr)
    report = dict(created_utc=started.isoformat(), source=str(source),
                  bound_input_sha256=bound, docker_image=IMAGE, docker_image_id=actual_image,
                  command=command, exit=result.returncode,
                  source_and_headers_unchanged=all(sha(path) == value for path, value in bound.items()),
                  scope='Byte-identical sleeping-lock source/header; private pthread spinlock and process/chan model',
                  limits=['Not real kernel scheduling, signal handling, interrupts or architecture memory-order proof.',
                          'sleep symbol maps to model_sleep only to avoid libc symbol collision.',
                          'Private proc state and global resets are fixture construction, not production mechanisms.'])
    if result.returncode == 0:
        report['results'] = {name: json.loads((out / (name + '.json')).read_text())
                             for name in ['optimized', 'sanitized']}
    report['passed'] = result.returncode == 0 and report['source_and_headers_unchanged']
    (out / 'verification.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(dict(passed=report['passed'], evidence=str(out), exit=result.returncode)))
    if not report['passed']:
        print(result.stderr.decode(errors='replace'))
        return 1
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
