#ifndef XV6_VIRTIO_RO_H
#define XV6_VIRTIO_RO_H

// 独立第二盘：0 表示缺盘或未就绪，1 表示可读。
void virtio_ro_init(void);
int virtio_ro_available(void);
unsigned long long virtio_ro_capacity(void);
// 必须在进程上下文调用；完整读取返回 0，其他情况返回 -1。
int virtio_ro_read(void *ctx, unsigned long long offset, void *data,
                   unsigned int length);

#endif
