#ifndef XV6_VIRTIO_RO_H
#define XV6_VIRTIO_RO_H

// 独立第二盘：0 表示缺盘或未就绪，1 表示可读。
void virtio_ro_init(void);
int virtio_ro_available(void);
// Once a transport was opened, faults must not turn its namespace into an
// absent lower layer. Initialisation precedes any process-side lookups.
int virtio_ro_present(void);
unsigned long long virtio_ro_capacity(void);
// 必须在进程上下文调用；完整读取返回 0，其他情况返回 -1。
int virtio_ro_read(void *ctx, unsigned long long offset, void *data,
                   unsigned int length);

// Borrow one full immutable cache page. The caller releases its reference
// with kfree. Return 1 if the cache cannot supply a page or -1 on I/O error.
int virtio_ro_get_page(unsigned long long offset, void **page);

// Allocated read-only cache data pages; excludes the existing bounce page.
unsigned int virtio_ro_cache_pages(void);

#endif
