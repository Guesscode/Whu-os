#include "kernel/arch.h"
#include "kernel/defs.h"
#include "kernel/virtio.h"
#include "kernel/boot/boot.h"
#include "kernel/platform/virtio_transport.h"

struct common_cfg {
  uint32 feature_select,feature,driver_select,driver_feature;
  uint16 config_msix,num_queues;
  uchar status,generation;
  uint16 queue_select,queue_size,queue_msix,queue_enable,queue_notify_off;
  uint64 desc,avail,used;
};
static uint64 bar_next=0x40000000UL;
static volatile uchar *function(uint device,uint fn)
{ return (void *)(0x8000000020000000UL|((uint64)device<<15)|((uint64)fn<<12)); }
static uint32 read32(volatile uchar *p,uint off)
{ return *(volatile uint32 *)(p+off); }
static uint16 read16(volatile uchar *p,uint off)
{ return *(volatile uint16 *)(p+off); }
static void write32(volatile uchar *p,uint off,uint32 v)
{ *(volatile uint32 *)(p+off)=v; }
static void write16(volatile uchar *p,uint off,uint16 v)
{ *(volatile uint16 *)(p+off)=v; }

void vt_reset(struct virtio_transport *t)
{
  if(t->common) {
    ((volatile struct common_cfg *)t->common)->status=0;
    io_fence();
  }
}
static int
vt_negotiate(struct virtio_transport *t)
{
  volatile struct common_cfg *c=(void *)t->common;
  c->status=3;
  c->feature_select=0;uint32 low=c->feature;
  c->feature_select=1;uint32 high=c->feature;
  if(!(high&1) || (!t->readonly && (low&(1U<<VIRTIO_BLK_F_RO)))){vt_reset(t);return -30;}
  uint32 accepted=low&((1U<<VIRTIO_BLK_F_RO)|(1U<<VIRTIO_BLK_F_FLUSH));
  c->driver_select=0;c->driver_feature=accepted;
  t->flush=!!(accepted&(1U<<VIRTIO_BLK_F_FLUSH));
  c->driver_select=1;c->driver_feature=1;
  c->config_msix=0xffff;c->status=3|8;io_fence();
  if(!(c->status&8)){vt_reset(t);return -5;}
  for(int tries=0;tries<8;tries++) {
    uchar generation=c->generation;io_fence();
    uint64 sectors=read32(t->device,0)|(uint64)read32(t->device,4)<<32;
    io_fence();
    if(generation==c->generation) {
      if(!sectors || sectors>~0UL/512)break;
      t->capacity=sectors*512;return 0;
    }
  }
  vt_reset(t);return -5;
}
int vt_open(struct virtio_transport *t,uint index,int readonly)
{
  memset(t,0,sizeof(*t));
  volatile uchar *cfg=0;
  uint count=0;
  for(uint device=0;device<32 && !cfg;device++)
    for(uint fn=0;fn<8;fn++) {
      volatile uchar *p=function(device,fn);
      uint32 id=read32(p,0);
      if((id&0xffff)==0x1af4 && ((id>>16)==0x1042 || (id>>16)==0x1001))
        if(count++==index){cfg=p;break;}
      if(!fn && !(p[0xe]&0x80))break;
    }
  if(!cfg)return -19;
  uint pin=cfg[0x3d];
  if(pin<1 || pin>4)return -5;
  uint device=((uint64)cfg>>15)&31;
  t->irq=16+((device+pin-1)&3); // QEMU virt DTB interrupt-map-mask=0x1800/7.

  uint16 command=read16(cfg,4);
  write16(cfg,4,command&~7U);
  uint64 bars[6]={0},sizes[6]={0};
  for(uint bar=0;bar<6;bar++) {
    uint off=0x10+4*bar,attr=read32(cfg,off);
    if(attr&1)continue;
    int wide=(attr&6)==4;
    if(wide && bar==5)return -5;
    uint32 oldhigh=wide?read32(cfg,off+4):0;
    write32(cfg,off,~0U);if(wide)write32(cfg,off+4,~0U);
    uint64 mask=read32(cfg,off)&~15UL;
    mask|=wide?((uint64)read32(cfg,off+4)<<32):0xffffffff00000000UL;
    write32(cfg,off,attr);if(wide)write32(cfg,off+4,oldhigh);
    uint64 size=~mask+1;
    if(!size || size>0x1000000UL){if(wide)bar++;continue;}
    uint64 base=(bar_next+size-1)&~(size-1);
    if(base<bar_next || base+size>0x50000000UL)return -12;
    bar_next=base+size;bars[bar]=base;sizes[bar]=size;
    write32(cfg,off,(uint32)base|(attr&15));
    if(wide){write32(cfg,off+4,base>>32);bar++;}
  }
  write16(cfg,4,(command|6)&~(1U<<10));
  if(!(read16(cfg,6)&0x10))return -5;
  uint cap=cfg[0x34]&~3U;
  for(uint seen=0;cap && seen<48;seen++) {
    if(cap<0x40 || cap>0xfc)return -5;
    uint next=cfg[cap+1]&~3U;
    if(cfg[cap]==9) {
      uint len=cfg[cap+2],kind=cfg[cap+3],bar=cfg[cap+4];
      if(len<16 || cap+len>256)return -5;
      if(kind<1 || kind>4){cap=next;continue;}
      if(bar>=6)return -5;
      uint64 offset=read32(cfg,cap+8),length=read32(cfg,cap+12);
      if(!bars[bar] || offset>sizes[bar] || length>sizes[bar]-offset)return -5;
      volatile uchar *address=(void *)(0x8000000000000000UL|(bars[bar]+offset));
      if(kind==1 && length>=sizeof(struct common_cfg))t->common=address;
      if(kind==2 && len>=20) {
        t->notify=address;t->notify_multiplier=read32(cfg,cap+16);t->notify_length=length;
      }
      if(kind==3 && length>=1)t->isr=address;
      if(kind==4 && length>=8)t->device=address;
    }
    cap=next;
  }
  if(cap || !t->common || !t->notify || !t->isr || !t->device)return -5;
  t->readonly=readonly;
  vt_reset(t);
  return vt_negotiate(t);
}
int
vt_restart_readonly(struct virtio_transport *t)
{
  if (!t->readonly) return -22;
  volatile struct common_cfg *c=(void *)t->common;
  vt_reset(t);
  uint64 start = r_time(), timeout = 2 * clock_frequency();
  while (c->status) {
    if (r_time() - start >= timeout) return -110;
    yield();
  }
  io_fence();
  return vt_negotiate(t);
}
int vt_queue(struct virtio_transport *t,uint64 desc,uint64 avail,uint64 used,uint16 n)
{
  volatile struct common_cfg *c=(void *)t->common;
  c->queue_select=0;io_fence();
  if(c->queue_enable || c->queue_size<n)return -5;
  uint64 offset=(uint64)c->queue_notify_off*t->notify_multiplier;
  if(offset>t->notify_length || t->notify_length-offset<2)return -5;
  t->notify_offset=offset;
  c->queue_size=n;c->queue_msix=0xffff;
  c->desc=desc;c->avail=avail;c->used=used;io_fence();c->queue_enable=1;
  return 0;
}
void vt_ready(struct virtio_transport *t)
{ io_fence();((volatile struct common_cfg *)t->common)->status|=4; }
void vt_notify(struct virtio_transport *t)
{ io_fence();*(volatile uint16 *)(t->notify+t->notify_offset)=0; }
uint vt_ack(struct virtio_transport *t) { return *t->isr; }
