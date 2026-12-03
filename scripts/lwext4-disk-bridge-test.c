#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "kernel/lwext4/backend/disk_bridge.h"

static uint64_t capacity = 4096;
static int capacity_error;
static int readonly_state;
static int readonly_error;
static uint seen_minor;
static uint64_t seen_offset;
static uint seen_length;
static unsigned flush_count, buffered_count;
static unsigned char disk_bytes[4096];

int disk_capacity(uint minor, uint64 *bytes)
{
  if (capacity_error) return capacity_error;
  seen_minor = minor;
  *bytes = capacity;
  return 0;
}

int disk_readonly(uint minor)
{
  seen_minor = minor;
  return readonly_error ? readonly_error : readonly_state;
}

int disk_read(uint minor, uint64 offset, void *data, uint length)
{
  seen_minor = minor;
  seen_offset = offset;
  seen_length = length;
  memcpy(data, disk_bytes + offset, length);
  return 0;
}

int disk_write(uint minor, uint64 offset, const void *data, uint length)
{
  seen_minor = minor;
  seen_offset = offset;
  seen_length = length;
  memcpy(disk_bytes + offset, data, length);
  return 0;
}

static int buffered_write(uint minor, uint64 offset, const void *data, uint length)
{
  ++buffered_count;
  return disk_write(minor, offset, data, length);
}

int disk_flush(uint minor)
{
  seen_minor = minor;
  flush_count++;
  return 0;
}

static int check(int condition, const char *name)
{
  if (!condition) fprintf(stderr, "FAIL %s\n", name);
  return !condition;
}

int main(void)
{
  struct whu_lwext4_disk_bridge bridge;
  unsigned char input[1024], output[1024];
  unsigned failed = 0;
  memset(input, 0x6b, sizeof(input));
  failed |= check(whu_lwext4_disk_bridge_init(&bridge, 2) == 0 &&
                  bridge.capacity_bytes == 4096 && bridge.minor == 2,
                  "initialize writable disk minor");
  failed |= check(bridge.sector_ops.write(&bridge, 1, input, 2) == 0 &&
                  seen_minor == 2 && seen_offset == 512 &&
                  seen_length == sizeof(input) &&
                  memcmp(disk_bytes + 512, input, sizeof(input)) == 0,
                  "convert sector write to exact byte range");
  failed |= check(buffered_count == 0, "default submission is synchronous");
  bridge.buffered_write = buffered_write;
  failed |= check(bridge.sector_ops.write(&bridge, 1, input, 2) == 0 &&
                  buffered_count == 1 && seen_minor == 2 &&
                  seen_offset == 512 && seen_length == sizeof(input),
                  "scoped buffered write uses the same range");
  bridge.buffered_write = 0;
  memset(output, 0, sizeof(output));
  failed |= check(bridge.sector_ops.read(&bridge, 1, output, 2) == 0 &&
                  seen_offset == 512 && seen_length == sizeof(output) &&
                  memcmp(input, output, sizeof(input)) == 0,
                  "convert sector read to exact byte range");
  failed |= check(bridge.sector_ops.read(&bridge, 7, output, 2) == -22,
                  "reject sector range beyond minor capacity");
  failed |= check(bridge.sector_ops.read(&bridge, 0, 0, 1) == -22,
                  "reject null buffer");
  failed |= check(bridge.sector_ops.flush(&bridge) == 0 &&
                  seen_minor == 2 && flush_count == 1,
                  "flush selected disk minor");
  readonly_state = 1;
  failed |= check(whu_lwext4_disk_bridge_init(&bridge, 2) == -30,
                  "reject read-only minor");
  readonly_state = 0;
  capacity = 4097;
  failed |= check(whu_lwext4_disk_bridge_init(&bridge, 2) == -22,
                  "reject capacity not aligned to sectors");
  capacity = 4096;
  capacity_error = -5;
  failed |= check(whu_lwext4_disk_bridge_init(&bridge, 2) == -5,
                  "propagate disk capacity error");
  capacity_error = 0;
  readonly_error = -5;
  failed |= check(whu_lwext4_disk_bridge_init(&bridge, 2) == -5,
                  "propagate disk readonly query error");
  if (failed) return 1;
  puts("PASS lwext4 bridge to kernel byte-oriented disk API");
  return 0;
}
