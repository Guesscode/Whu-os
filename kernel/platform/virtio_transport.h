#ifndef WHU_VIRTIO_TRANSPORT_H
#define WHU_VIRTIO_TRANSPORT_H
// 窄传输接口；所有队列地址都是物理地址。两画像各链接一份实现。
struct virtio_transport {
  uint64 base,capacity;
  volatile uchar *common,*notify,*isr,*device;
  uint32 notify_multiplier,notify_length;
  uint32 notify_offset;
  int readonly;
  uint irq;
};
int vt_open(struct virtio_transport *,uint,int);
int vt_queue(struct virtio_transport *,uint64,uint64,uint64,uint16);
void vt_ready(struct virtio_transport *);
void vt_notify(struct virtio_transport *);
uint vt_ack(struct virtio_transport *);
void vt_reset(struct virtio_transport *);
#endif
