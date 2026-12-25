#!/usr/bin/env python3
"""Observe real socket waits at exec PREPARE/ABORT/COMMIT in private snapshots.

Uses the existing exec control ABI and failure injection. Production has no
extra syscall or hook. Run in the selected idle QEMU9 contest container.
"""
import argparse
import importlib.util
from pathlib import Path
import difflib
import json

ROOT = Path(__file__).resolve().parents[2]
MODES = [('udp-ready', 4), ('udp-expired', 4), ('udp-commit', 1),
         ('accept-ready', 4), ('accept-expired', 4), ('accept-commit', 1),
         ('send-prefix', 4), ('send-commit', 1), ('recv-prefix', 4), ('recv-commit', 1)]


def replace(s, a, b):
    if s.count(a) != 1:
        raise ValueError('network fixture anchor mismatch: '+a[:70])
    return s.replace(a, b)


def fixture(s):
    s = replace(s, 'static struct control *active;',
                'static struct control *active;\nstatic int operation, expired;\nstatic char net_data[8192];')
    s = replace(s, 'volatile word handled,done,release,result,leader_clear,worker_clear;',
                '''volatile word handled,done,release,result,leader_clear,worker_clear;
  int read_fd,write_fd;unsigned char addr[16];long timeout[2];
  volatile word net_done;long net_result;''')
    helper = r'''
static void wait_net_sleep(struct control *c,long child)
{
  char path[64],data[512];word limit=now()+5000000000UL;
  for(;;){
    yield();char id[24];decimal(id,child);word n=0;
    const char *a="/proc/";while(*a)path[n++]=*a++;
    a=id;while(*a)path[n++]=*a++;a="/stat";while(*a)path[n++]=*a++;path[n]=0;
    long fd=call(56,-100,(word)path,0,0,0,0);CHECK(fd>=0);
    long got=call(63,fd,(word)data,sizeof(data)-1,0,0,0);closefd(fd);CHECK(got>0);data[got]=0;
    char *last=0;for(char *p=data;*p;p++)if(*p==')')last=p;
    CHECK(last);if(last[2]=='S')return;
    CHECK(last[2]=='R' && now()<limit && !c->net_done);
  }
}
static void prepare_socket(struct control *c)
{
  int type=operation==0?2:1;
  c->read_fd=call(198,2,type,0,0,0,0);CHECK(c->read_fd>=0);
  c->write_fd=call(198,2,type,0,0,0,0);CHECK(c->write_fd>=0);
  c->addr[0]=2;CHECK(call(200,c->read_fd,(word)c->addr,16,0,0,0)==0);
  int length=16;CHECK(call(204,c->read_fd,(word)c->addr,(word)&length,0,0,0)==0);
  c->addr[4]=127;c->addr[7]=1;
  if(type==1)CHECK(call(201,c->read_fd,1,0,0,0,0)==0);
  if(operation>=2){
    CHECK(call(203,c->write_fd,(word)c->addr,16,0,0,0)==0);
    int peer=call(202,c->read_fd,0,0,0,0,0);CHECK(peer>=0);
    closefd(c->read_fd);c->read_fd=c->write_fd;c->write_fd=peer;
    if(operation==3)CHECK(call(64,c->write_fd,(word)"p",1,0,0,0)==1);
  }
  c->timeout[0]=expired?0:3;c->timeout[1]=expired?100000:0;
  CHECK(call(208,c->read_fd,1,operation==2?21:20,(word)c->timeout,16,0)==0);
}
'''
    s = replace(s, 'static void child_driver(struct control *c,int fd)',
                helper+'\nstatic void child_driver(struct control *c,int fd)')
    s = replace(s, '''  __atomic_store_n(&c->ready,1,__ATOMIC_RELEASE);
  while(!__atomic_load_n(&c->release,__ATOMIC_ACQUIRE))yield();''', r'''  __atomic_store_n(&c->ready,1,__ATOMIC_RELEASE);
  long result=operation==0?call(207,c->read_fd,(word)net_data,1,0,0,0):
    operation==1?call(202,c->read_fd,0,0,0,0,0):
    operation==2?call(64,c->read_fd,(word)net_data,sizeof(net_data),0,0,0):
                 call(207,c->read_fd,(word)net_data,2,0x100,0,0);
  c->net_result=result;c->net_done=1;
  CHECK(c->scenario==ROLLBACK);
  if(expired)CHECK(result==-11);
  else if(operation==1){CHECK(result>=0);closefd(result);}
  else CHECK(result==(operation==2?4096:1));
  if(operation==3)CHECK(net_data[0]=='p');
  print("NET-WAIT-RESUMED prefix/deadline PASS\n");
  while(!__atomic_load_n(&c->release,__ATOMIC_ACQUIRE))yield();''')
    s = replace(s, '  word free_before=meminfo("MemFree:"),cache_before=meminfo("Cached:");',
                '  word free_before=meminfo("MemFree:"),cache_before=meminfo("Cached:");\n  prepare_socket(c);')
    s = replace(s, '  __atomic_store_n(&c->go,1,__ATOMIC_RELEASE);',
                '  wait_net_sleep(c,child);\n  __atomic_store_n(&c->go,1,__ATOMIC_RELEASE);')
    s = replace(s, '    if(scenario==USR1||scenario==ROLLBACK)CHECK(call(129,child,10,0,0,0,0)==0);', '')
    s = replace(s, '    c->ack=1;', r'''    // Mutate the OFD option after the peer reached a real internal pause.
    c->timeout[0]=10;c->timeout[1]=0;
    CHECK(call(208,c->read_fd,1,operation==2?21:20,(word)c->timeout,16,0)==0);
    if(expired){word until=now()+300000000UL;while(now()<until)yield();}
    c->ack=1;''')
    s = replace(s, '    wait_value(c,&c->done,1,child);wait_value(c,&c->handled,1,child);', r'''    wait_value(c,&c->done,1,child);CHECK(c->handled==0);
    if(!expired && operation==0)CHECK(call(206,c->write_fd,(word)"x",1,0,(word)c->addr,16)==1);
    if(!expired && operation==1)CHECK(call(203,c->write_fd,(word)c->addr,16,0,0,0)==0);
    wait_value(c,&c->net_done,1,child);''')
    s = replace(s, '  }else CHECK(c->handled==1);', r'''  }else CHECK(c->handled==0);
  if(scenario!=ROLLBACK)CHECK(!c->net_done);
  if(operation==2){
    CHECK(call(207,c->write_fd,(word)net_data,sizeof(net_data),0x40,0,0)==4096);
    CHECK(call(207,c->write_fd,(word)net_data,1,0x40,0,0)==-11);
  }
  if(operation==3)CHECK(call(207,c->read_fd,(word)net_data,1,0x40,0,0)==-11);''')
    s = replace(s, '  CHECK(call(215,address,PAGE,0,0,0,0)==0);closefd(fd);',
                '  CHECK(call(215,address,PAGE,0,0,0,0)==0);closefd(fd);')
    # Include all endpoint-owned queues in the before/after resource check.
    s = replace(s, '  CHECK(meminfo("MemFree:")==free_before&&meminfo("Cached:")==cache_before);',
                '  closefd(c->read_fd);closefd(c->write_fd);\n  CHECK(meminfo("MemFree:")==free_before&&meminfo("Cached:")==cache_before);')
    start = s.index('  int scenario=same(argv[1],"stop-cont")')
    end = s.index('  CHECK(scenario);matrix(scenario);finish(0);', start)
    mapping = '\n'.join('    '+('if' if i == 0 else 'else if')+
                         '(same(argv[1],"'+name+'")){scenario='+str(number)+';}'
                         for i,(name,number) in enumerate(MODES))
    s = s[:start]+'''  int scenario=0;
'''+mapping+'''
  operation=argv[1][0]=='u'?0:argv[1][0]=='a'?1:argv[1][0]=='s'?2:3;
  expired=same(argv[1],"udp-expired")||same(argv[1],"accept-expired");
'''+s[end:]
    return s


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--source', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--profiles', nargs='+', default=['riscv-qemu','loongarch-qemu'])
    p.add_argument('--cpus', nargs='+', type=int, default=[1,4])
    p.add_argument('--memory', default='256M')
    p.add_argument('--jobs', type=int, default=4)
    a = p.parse_args();a.source=a.source.resolve();a.output=a.output.resolve()
    if a.output.parent.exists():
        raise ValueError('use a new matrix parent')
    a.output.parent.mkdir(parents=True)
    spec=importlib.util.spec_from_file_location('net_exec_base',ROOT/'scripts/boot/exec-signal-matrix.py')
    m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m)
    m.QEMU={k:'/qemu-9.2.1/bin/qemu-system-'+v for k,v in
            [('riscv-qemu','riscv64'),('loongarch-qemu','loongarch64')]}
    m.PUBLIC=[];m.PRIVATE=MODES
    original=(ROOT/'user/linux_execmat.c').read_text();test=fixture(original)
    a.test_source=a.output.parent/'network-fixture.c';a.test_source.write_text(test)
    (a.output.parent/'user-fixture.patch').write_text(''.join(difflib.unified_diff(
        original.splitlines(True),test.splitlines(True),fromfile='product/user/linux_execmat.c',tofile='private/user/linux_execmat.c')))
    hook=r'''
  if(stage==1){
    extern struct proc proc[NPROC];int found=0;
    proc_signal_lock();
    for(struct proc *q=proc;q<proc+NPROC;q++){
      acquire(&q->lock);
      if(q!=p && q->group==p->group && q->state!=UNUSED && !q->exiting){
        if(!q->exec_parked)panic("socket peer not actually parked");
        // A committed prefix completes the syscall before parking. Empty
        // UDP/accept waits must instead retain the original timed state.
        if(q->wait_restart.active){
          if((q->wait_restart.nr!=207 && q->wait_restart.nr!=202) || !q->wait_restart.timed)
            panic("socket saved wait mismatch");
          printk("NET-WAIT-PARK nr=%d start=%lu\n",q->wait_restart.nr,q->wait_restart.start);
        }else printk("NET-PREFIX-PARK result=%lu\n",q->trapframe->a0);
        found++;
      }
      release(&q->lock);
    }
    proc_signal_unlock();if(found!=1)panic("socket peer absent");
  }
'''
    m.PRIVATE_KERNEL_HELPER=replace(m.PRIVATE_KERNEL_HELPER,
        '  if(!actual)panic("PR7 private phase mismatch");\n',
        '  if(!actual)panic("PR7 private phase mismatch");\n'+hook)
    return m.container_main(a)


if __name__=='__main__':
    raise SystemExit(main())
