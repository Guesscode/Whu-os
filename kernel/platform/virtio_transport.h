#ifndef WHU_VIRTIO_TRANSPORT_H
#define WHU_VIRTIO_TRANSPORT_H
// 窄传输接口；所有队列地址都是物理地址。两画像各链接一份实现。
struct virtio_transport {
  uint64 base,capacity;
  volatile uchar *common,*notify,*isr,*device;
  uint32 notify_multiplier,notify_length;
  uint32 notify_offset;
  uint32 mmio_version;
  // Driver access policy, not a requirement that the device advertises RO.
  int readonly;
  int flush;
  uint irq;
};
#ifdef PLATFORM_SUBMISSION
#define VT_NATIVE_DISK 1
#define VT_TEST_DISK 0
#else
#define VT_NATIVE_DISK 0
#define VT_TEST_DISK 1
#endif
int vt_open(struct virtio_transport *,uint,int);
int vt_restart_readonly(struct virtio_transport *);
int vt_queue(struct virtio_transport *,uint64,uint64,uint64,uint16);
void vt_ready(struct virtio_transport *);
void vt_notify(struct virtio_transport *);
uint vt_ack(struct virtio_transport *);
void vt_reset(struct virtio_transport *);
#endif
