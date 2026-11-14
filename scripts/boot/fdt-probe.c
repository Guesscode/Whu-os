#include <stdio.h>
#include <stdlib.h>
#include "kernel/boot/boot.h"
int main(int argc, char **argv)
{
  if (argc < 2) return 2;
  FILE *f = fopen(argv[1], "rb");
  if (!f) return 2;
  unsigned char *blob = malloc(BOOT_DTB_LIMIT + 1);
  size_t size = fread(blob, 1, BOOT_DTB_LIMIT + 1, f);
  fclose(f);
  struct boot_resources resources;
  int result = boot_fdt_parse(blob, size, &resources);
  printf("result=%d reason=%s\n", result, boot_error_string(result));
  if (!result) {
    printf("cpus=%u hz=%lu uart=%lx irq=%u plic=%lx bytes=%lu\n",
      resources.cpu_count, resources.timebase_hz, resources.uart,
      resources.uart_irq, resources.plic, resources.dtb_size);
    for (uint i = 0; i < resources.cpu_count; i++)
      printf("cpu=%lu context=%u\n", resources.cpu[i].hwid, resources.cpu[i].plic_context);
    for(int i=2;i<argc;i++) {
      uint64 pa=strtoull(argv[i],0,0);
      printf("usable=%lx:%d\n",pa,boot_page_usable(&resources,pa));
    }
    printf("reserved=%u\n",resources.reserved_count);
    printf("rng-seed-offset=%lu\n",resources.rng_seed_offset);
    for (uint i = 0; i < resources.ram_count; i++)
      printf("ram=%lx..%lx\n", resources.ram[i].start, resources.ram[i].end);
  }
  free(blob);
  return result ? 1 : 0;
}
