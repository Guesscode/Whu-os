#include "kernel/arch.h"
#include "kernel/defs.h"
#include "kernel/memlayout.h"
#include "kernel/virtio.h"
#include "kernel/boot/boot.h"
#include "kernel/platform/virtio_transport.h"
#define REG(t,n) (*(volatile uint32 *)((t)->base+(n)))
void vt_reset(struct virtio_transport *t)
{ if(t->base){REG(t,VIRTIO_MMIO_STATUS)=0;io_fence();} }
int vt_open(struct virtio_transport *t,uint index,int readonly)
{
  memset(t,0,sizeof(*t));
  if(index>=2)return -19;
  t->base=platform_virtio_base[index];t->irq=index+1;
  if(REG(t,VIRTIO_MMIO_MAGIC_VALUE)!=0x74726976 ||
     REG(t,VIRTIO_MMIO_VERSION)!=2 || REG(t,VIRTIO_MMIO_DEVICE_ID)!=2)return -19;
  vt_reset(t);
  REG(t,VIRTIO_MMIO_STATUS)=3;
  REG(t,VIRTIO_MMIO_DEVICE_FEATURES_SEL)=0;
  uint32 low=REG(t,VIRTIO_MMIO_DEVICE_FEATURES);
  REG(t,VIRTIO_MMIO_DEVICE_FEATURES_SEL)=1;
  uint32 high=REG(t,VIRTIO_MMIO_DEVICE_FEATURES);
  if(!(high&1) || !!(low&(1U<<VIRTIO_BLK_F_RO))!=readonly){vt_reset(t);return -30;}
  t->readonly=readonly;
  REG(t,VIRTIO_MMIO_DRIVER_FEATURES_SEL)=0;
  REG(t,VIRTIO_MMIO_DRIVER_FEATURES)=readonly?(1U<<VIRTIO_BLK_F_RO):0;
  REG(t,VIRTIO_MMIO_DRIVER_FEATURES_SEL)=1;REG(t,VIRTIO_MMIO_DRIVER_FEATURES)=1;
  REG(t,VIRTIO_MMIO_STATUS)=3|VIRTIO_CONFIG_S_FEATURES_OK;
  if(!(REG(t,VIRTIO_MMIO_STATUS)&VIRTIO_CONFIG_S_FEATURES_OK)){vt_reset(t);return -5;}
  for(int i=0;i<8;i++) {
    uint32 before=REG(t,0xfc);io_fence();
    uint32 a=REG(t,0x100),b=REG(t,0x104);io_fence();
    if(before==REG(t,0xfc)) {
      uint64 sectors=(uint64)b<<32|a;
      if(!sectors || sectors>~0UL/512)break;
      t->capacity=sectors*512;return 0;
    }
  }
  vt_reset(t);return -5;
}
int vt_queue(struct virtio_transport *t,uint64 desc,uint64 avail,uint64 used,uint16 n)
{
  REG(t,VIRTIO_MMIO_QUEUE_SEL)=0;
  if(REG(t,VIRTIO_MMIO_QUEUE_READY) || REG(t,VIRTIO_MMIO_QUEUE_NUM_MAX)<n)return -5;
  REG(t,VIRTIO_MMIO_QUEUE_NUM)=n;
  REG(t,VIRTIO_MMIO_QUEUE_DESC_LOW)=desc;REG(t,VIRTIO_MMIO_QUEUE_DESC_HIGH)=desc>>32;
  REG(t,VIRTIO_MMIO_DRIVER_DESC_LOW)=avail;REG(t,VIRTIO_MMIO_DRIVER_DESC_HIGH)=avail>>32;
  REG(t,VIRTIO_MMIO_DEVICE_DESC_LOW)=used;REG(t,VIRTIO_MMIO_DEVICE_DESC_HIGH)=used>>32;
  io_fence();REG(t,VIRTIO_MMIO_QUEUE_READY)=1;return 0;
}
void vt_ready(struct virtio_transport *t)
{ io_fence();REG(t,VIRTIO_MMIO_STATUS)|=VIRTIO_CONFIG_S_DRIVER_OK; }
void vt_notify(struct virtio_transport *t)
{ io_fence();REG(t,VIRTIO_MMIO_QUEUE_NOTIFY)=0; }
uint vt_ack(struct virtio_transport *t)
{ uint n=REG(t,VIRTIO_MMIO_INTERRUPT_STATUS)&3;REG(t,VIRTIO_MMIO_INTERRUPT_ACK)=n;return n; }
