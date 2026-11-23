#!/usr/bin/env python3
"""Pselect input/deadline retention across real exec ABORT/COMMIT cuts.

Run inside an already selected idle contest container. Reuses the existing
exec matrix and its private exec.c overlay; adds no product syscall or hook.
"""
import argparse
import difflib
import importlib.util
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def replace(text, old, new):
    if text.count(old)!=1:
        raise ValueError('select fixture anchor mismatch: '+old[:80])
    return text.replace(old,new)


def fixture(text):
    text=replace(text,'static struct control *active;',
        'static struct control *active;\nstatic int timeout_mode;')
    text=replace(text,'volatile word handled,done,release,result,leader_clear,worker_clear;',
        '''volatile word handled,done,release,result,leader_clear,worker_clear;
  volatile word select_bits[2],select_done,select_result;
  long select_time[2];int read_fd,write_fd;''')
    helper=r'''
static void wait_select_sleep(struct control *c,long child)
{
  char path[64],data[512];word limit=now()+5000000000UL;
  for(;;){
    yield();char id[24];decimal(id,child);word n=0;
    const char *a="/proc/";while(*a)path[n++]=*a++;
    a=id;while(*a)path[n++]=*a++;a="/stat";while(*a)path[n++]=*a++;path[n]=0;
    long fd=call(56,-100,(word)path,0,0,0,0);CHECK(fd>=0);
    long got=call(63,fd,(word)data,sizeof(data)-1,0,0,0);closefd(fd);CHECK(got>0);data[got]=0;
    char *last=0;for(char *s=data;*s;s++)if(*s==')')last=s;
    CHECK(last);if(last[2]=='S')return;
    CHECK(last[2]=='R' && now()<limit && !c->select_done);
  }
}
'''
    text=replace(text,'static void child_driver(struct control *c,int fd)',helper+'\nstatic void child_driver(struct control *c,int fd)')
    text=replace(text,'  __atomic_store_n(&c->ready,1,__ATOMIC_RELEASE);\n  while(!__atomic_load_n(&c->release,__ATOMIC_ACQUIRE))yield();',
        '''  c->select_bits[0]=1UL<<c->read_fd;c->select_bits[1]=0;
  c->select_time[0]=timeout_mode?0:3;c->select_time[1]=timeout_mode?100000000:0;
  c->select_result=0x7fffffff;
  __atomic_store_n(&c->ready,1,__ATOMIC_RELEASE);
  long selected=call(72,c->read_fd+1,(word)c->select_bits,0,0,(word)c->select_time,0);
  c->select_result=(word)selected;c->select_done=1;
  CHECK(c->scenario==ROLLBACK && selected==(timeout_mode?0:1));
  CHECK(c->select_bits[0]==(timeout_mode?0:(1UL<<c->read_fd)));
  CHECK(timeout_mode?(!c->select_time[0]&&!c->select_time[1]):
        (c->select_time[0]||c->select_time[1]));
  print("LM1-SELECT-RESUMED input/deadline PASS\\n");
  while(!__atomic_load_n(&c->release,__ATOMIC_ACQUIRE))yield();''')
    text=replace(text,'  word free_before=meminfo("MemFree:"),cache_before=meminfo("Cached:");',
        '''  int pipefd[2];CHECK(call(59,(word)pipefd,0,0,0,0,0)==0);
  c->read_fd=pipefd[0];c->write_fd=pipefd[1];
  word free_before=meminfo("MemFree:"),cache_before=meminfo("Cached:");''')
    text=replace(text,'  __atomic_store_n(&c->go,1,__ATOMIC_RELEASE);',
        '  wait_select_sleep(c,child);\n  __atomic_store_n(&c->go,1,__ATOMIC_RELEASE);')
    text=replace(text,'    if(scenario==USR1||scenario==ROLLBACK)CHECK(call(129,child,10,0,0,0,0)==0);',
        '    if(scenario==USR1)CHECK(call(129,child,10,0,0,0,0)==0);')
    text=replace(text,'    c->ack=1;', '''    // Mutate the user's input only after the real kernel PREPARE cut.
    c->select_bits[0]=1UL<<60;c->select_bits[1]=~0UL;
    c->select_time[0]=timeout_mode?10:0;c->select_time[1]=0;
    if(timeout_mode){word until=now()+300000000UL;while(now()<until)yield();}
    c->ack=1;''')
    text=replace(text,'    wait_value(c,&c->done,1,child);wait_value(c,&c->handled,1,child);',
        '''    wait_value(c,&c->done,1,child);CHECK(c->handled==0);
    if(!timeout_mode){
      CHECK(!c->select_done);char byte='x';CHECK(call(64,c->write_fd,(word)&byte,1,0,0,0)==1);
    }
    wait_value(c,&c->select_done,1,child);''')
    text=replace(text,'  }else CHECK(c->handled==1);',
        '  }else CHECK(c->handled==0);\n  if(scenario!=ROLLBACK)CHECK(!c->select_done);')
    text=replace(text,'  CHECK(call(215,address,PAGE,0,0,0,0)==0);closefd(fd);',
        '  closefd(c->read_fd);closefd(c->write_fd);\n  CHECK(call(215,address,PAGE,0,0,0,0)==0);closefd(fd);')
    text=replace(text,'same(argv[1],"rollback")?ROLLBACK:',
        '(same(argv[1],"rollback")||same(argv[1],"rollback-timeout"))?ROLLBACK:')
    return replace(text,'  CHECK(scenario);matrix(scenario);finish(0);',
        '  timeout_mode=same(argv[1],"rollback-timeout");CHECK(scenario);matrix(scenario);finish(0);')


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--source',required=True,type=Path)
    p.add_argument('--output',required=True,type=Path)
    p.add_argument('--profiles',nargs='+',default=['riscv-qemu','loongarch-qemu'])
    p.add_argument('--cpus',nargs='+',type=int,default=[1,4])
    p.add_argument('--memory',default='256M')
    p.add_argument('--jobs',type=int,default=4)
    a=p.parse_args();a.source=a.source.resolve();a.output=a.output.resolve()
    if a.output.parent.exists():
        raise ValueError('use a new matrix parent directory')
    a.output.parent.mkdir(parents=True)
    spec=importlib.util.spec_from_file_location('select_exec_base',ROOT/'scripts/boot/exec-signal-matrix.py')
    m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m)
    m.QEMU={k:'/qemu-9.2.1/bin/qemu-system-'+v for k,v in
            [('riscv-qemu','riscv64'),('loongarch-qemu','loongarch64')]}
    m.PUBLIC=[]
    m.PRIVATE=[('rollback',4),('rollback-timeout',4),('stop-cont',1)]
    original=(ROOT/'user/linux_execmat.c').read_text();test=fixture(original)
    a.test_source=a.output.parent/'select-exec-fixture.c';a.test_source.write_text(test)
    (a.output.parent/'user-fixture.patch').write_text(''.join(difflib.unified_diff(
        original.splitlines(True),test.splitlines(True),fromfile='product/user/linux_execmat.c',tofile='private/user/linux_execmat.c')))
    hook=r'''
  if(stage==1){
    extern struct proc proc[NPROC];int found=0;uint64 buffer=0,start=0,input=0;
    proc_signal_lock();
    for(struct proc *q=proc;q<proc+NPROC;q++){
      acquire(&q->lock);
      if(q!=p && q->group==p->group && q->state!=UNUSED && !q->exiting){
        if(!q->exec_parked || !q->wait_restart.active || q->wait_restart.nr!=72 ||
           !q->wait_restart.buffer)panic("select peer not actually parked");
        found++;buffer=(uint64)q->wait_restart.buffer;start=q->wait_restart.start;
        input=((uint64 *)q->wait_restart.buffer)[0];
      }
      release(&q->lock);
    }
    proc_signal_unlock();if(found!=1 || !input)panic("select saved input absent");
    printk("LM1-SELECT-PARK buffer=%lx start=%lu input=%lx\n",buffer,start,input);
  }
'''
    m.PRIVATE_KERNEL_HELPER=replace(m.PRIVATE_KERNEL_HELPER,
        '  if(!actual)panic("PR7 private phase mismatch");\n',
        '  if(!actual)panic("PR7 private phase mismatch");\n'+hook)
    rc=m.container_main(a)
    report=json.loads((a.output/'verification.json').read_text())
    if not rc:
        for case in report['cases']:
            log=next((a.output/(case['profile']+'-private-'+str(case['cpus'])+'cpu')).glob('guest.log')).read_text()
            if 'LM1-SELECT-PARK ' not in log:
                raise ValueError('actual saved select page witness absent')
        report['scope']='12 select ABORT ready/expired and COMMIT retirement cases; public tree only establishes build identity'
        report['fixture_sha256']=m.digest(a.test_source)
        m.save(a.output/'verification.json',report)
    return rc


if __name__=='__main__':
    raise SystemExit(main())
