#include "boot.h"

// 无堆、无架构 CSR 的有界 FDT 解析器，可直接在宿主机执行故障测试。
static uint32 be32(const uchar *p)
{ return (uint32)p[0] << 24 | (uint32)p[1] << 16 | (uint32)p[2] << 8 | p[3]; }
static uint64 be64(const uchar *p)
{ return (uint64)be32(p) << 32 | be32(p + 4); }
static int eq(const char *a, const char *b)
{ while (*a && *a == *b) a++, b++; return *a == *b; }
static int prefix(const char *a, const char *b)
{ while (*b) if (*a++ != *b++) return 0; return 1; }
static void zero(void *p, uint n)
{ uchar *d = p; while (n--) *d++ = 0; }
static int bounded_string(const uchar *p, uint n)
{ for (uint i = 0; i < n; i++) if (!p[i]) return (int)i; return -1; }
static int contains(const uchar *p, uint n, const char *s)
{
  while (n) {
    int k = bounded_string(p, n);
    if (k < 0) return 0;
    if (eq((const char *)p, s)) return 1;
    p += k + 1; n -= k + 1;
  }
  return 0;
}
static int cells(const uchar *p, uint n, uint64 *v)
{
  if (!n || n > 2) return -1;
  *v = be32(p);
  if (n == 2) *v = (*v << 32) | be32(p + 4);
  return 0;
}

int boot_range_add(struct boot_range *r, uint *count, uint capacity,
                   uint64 base, uint64 size)
{
  if (!size || base > ~0UL - size) return BOOT_BAD_RANGE;
  if (*count == capacity) return BOOT_CAPACITY;
  r[*count].start = base; r[*count].end = base + size; ++*count;
  return BOOT_OK;
}
int boot_ranges_normalize(struct boot_range *r, uint *n)
{
  for (uint i = 0; i < *n; i++) {
    if (r[i].end <= r[i].start) return BOOT_BAD_RANGE;
    for (uint j = i + 1; j < *n; j++)
      if (r[j].start < r[i].start) {
        struct boot_range t = r[i]; r[i] = r[j]; r[j] = t;
      }
  }
  uint out = 0;
  for (uint i = 0; i < *n; i++) {
    if (out && r[i].start <= r[out - 1].end) {
      if (r[i].end > r[out - 1].end) r[out - 1].end = r[i].end;
    } else r[out++] = r[i];
  }
  *n = out;
  return BOOT_OK;
}
int boot_page_usable(const struct boot_resources *b, uint64 pa)
{
  if ((pa & 4095) || pa > ~0UL - 4096) return 0;
  int found = 0;
  for (uint i = 0; i < b->ram_count; i++)
    if (pa >= b->ram[i].start && pa + 4096 <= b->ram[i].end) found = 1;
  if (!found) return 0;
  for (uint i = 0; i < b->reserved_count; i++)
    if (pa < b->reserved[i].end && pa + 4096 > b->reserved[i].start) return 0;
  return 1;
}

// 前置扫描仅定位 chosen/aliases；使用与主解析相同的块边界检查。
static const uchar *root_property(const uchar *data,uint so,uint end,uint st,
                                  uint strings_size,const char *node,const char *property)
{
  uint pos=so;int depth=-1,selected=0;
  while(pos<end) {
    if(end-pos<4)return 0;
    uint token=be32(data+pos);pos+=4;
    if(token==1) {
      int n=bounded_string(data+pos,end-pos);
      if(n<0)return 0;
      depth++;
      if(depth==1)selected=eq((const char *)data+pos,node);
      pos=(pos+n+4)&~3U;
    } else if(token==2)depth--;
    else if(token==3) {
      if(end-pos<8)return 0;
      uint len=be32(data+pos),off=be32(data+pos+4);pos+=8;
      if(len>end-pos || off>=strings_size || bounded_string(data+st+off,strings_size-off)<0)return 0;
      if(depth==1 && selected && eq((const char *)data+st+off,property)) {
        if(!len || bounded_string(data+pos,len)<0)return 0;
        return data+pos;
      }
      pos=(pos+len+3)&~3U;
    } else if(token==9)return 0;
    else if(token!=4)return 0;
  }
  return 0;
}

struct node {
  const char *name;
  uint64 seen;
  uint ac, sc, parent_ac, parent_sc;
  const uchar *reg, *ranges, *interrupts;
  uint reglen, rangeslen, interruptslen;
  uint phandle, intcells, irq, irqlen;
  int enabled, memory, cpu, cpus, reserved, chosen, plic, uart, intc;
};
struct intc { uint phandle, cells; uint64 hwid; int cpu; };

static int console_matches(struct node *stack,int depth,const char *path)
{
  if(!path || *path!='/')return 0;
  path++;
  for(int i=1;i<=depth;i++) {
    const char *n=stack[i].name;
    while(*n && *path==*n){path++;n++;}
    if(*n)return 0;
    if(i==depth)return !*path || *path==':';
    if(*path++!='/')return 0;
  }
  return 0;
}

// 将 reg 沿父总线 ranges 变换到物理坐标；缺失的非根 ranges 不作隐式猜测。
static int translate(struct node *stack, int parent, uint64 *address, uint64 size)
{
  for (int depth = parent; depth > 0; depth--) {
    struct node *bus = &stack[depth];
    if (!bus->ranges) return BOOT_BAD_PROPERTY;
    if (!bus->rangeslen) continue;
    uint tuple = bus->ac + bus->parent_ac + bus->sc;
    if (!tuple || bus->rangeslen % (tuple * 4)) return BOOT_BAD_PROPERTY;
    int found = 0;
    for (uint off = 0; off < bus->rangeslen; off += tuple * 4) {
      uint64 child, host, length;
      const uchar *p = bus->ranges + off;
      if (cells(p, bus->ac, &child) ||
          cells(p + 4 * bus->ac, bus->parent_ac, &host) ||
          cells(p + 4 * (bus->ac + bus->parent_ac), bus->sc, &length))
        return BOOT_BAD_PROPERTY;
      if (*address >= child && *address - child <= length &&
          size <= length - (*address - child)) {
        uint64 delta = *address - child;
        if (host > ~0UL - delta) return BOOT_BAD_RANGE;
        *address = host + delta; found = 1; break;
      }
    }
    if (!found) return BOOT_BAD_RANGE;
  }
  return 0;
}

int boot_fdt_parse(const void *blob, uint64 accessible, struct boot_resources *out)
{
  const uchar *data = blob;
  if (!data || accessible < 40 || be32(data) != 0xd00dfeed) return BOOT_BAD_HEADER;
  uint total = be32(data + 4), so = be32(data + 8), st = be32(data + 12);
  uint ro = be32(data + 16), version = be32(data + 20), last = be32(data + 24);
  uint strings_size = be32(data + 32), structure_size = be32(data + 36);
  if (total < 40 || total > accessible || total > BOOT_DTB_LIMIT ||
      version < 17 || last > 17 || (so & 3) || (ro & 7) ||
      so < 40 || so > total || structure_size > total - so ||
      st < 40 || st > total || strings_size > total - st ||
      ro < 40 || ro > total ||
      (so < st + strings_size && st < so + structure_size)) return BOOT_BAD_HEADER;
  zero(out, sizeof(*out));
  out->dtb_size = total;
  out->uart_irq = ~0U;
  uint rpos = ro;
  for (;;) {
    if (rpos > total || total - rpos < 16) return BOOT_BAD_HEADER;
    uint64 base = be64(data + rpos), size = be64(data + rpos + 8);
    rpos += 16;
    if (!base && !size) break;
    int e = boot_range_add(out->reserved, &out->reserved_count,
                           BOOT_MAX_RESERVED, base, size);
    if (e) return e;
  }
  if ((ro < so + structure_size && so < rpos) ||
      (ro < st + strings_size && st < rpos)) return BOOT_BAD_HEADER;
  const char *console=(const char *)root_property(data,so,so+structure_size,st,strings_size,"chosen","stdout-path");
  if(console && *console!='/') {
    char alias[64];uint n=0;
    while(console[n] && console[n]!=':' && n<sizeof(alias)-1){alias[n]=console[n];n++;}
    if(console[n] && console[n]!=':')return BOOT_BAD_PROPERTY;
    alias[n]=0;
    console=(const char *)root_property(data,so,so+structure_size,st,strings_size,"aliases",alias);
    if(!console || *console!='/')return BOOT_MISSING_RESOURCE;
  }
  int console_found=0;
  struct node stack[32];
  struct intc controllers[BOOT_MAX_INTC];
  uint controller_count = 0;
  const uchar *plic_ext = 0;
  uint plic_ext_len = 0;
  int depth = -1, root_seen = 0, ended = 0, hz_seen = 0;
  uint pos = so, end = so + structure_size;
  while (pos < end) {
    if (end - pos < 4) return BOOT_BAD_STRUCTURE;
    uint token = be32(data + pos); pos += 4;
    if (token == 1) {
      if (++depth == 32 || (!depth && root_seen++)) return BOOT_BAD_STRUCTURE;
      int n = bounded_string(data + pos, end - pos);
      if (n < 0 || (uint)n > 255) return BOOT_BAD_STRUCTURE;
      struct node *p = &stack[depth]; zero(p, sizeof(*p));
      p->ac = 2; p->sc = 1; p->enabled = 1;
      if (depth) {
        p->parent_ac = stack[depth - 1].ac;
        p->parent_sc = stack[depth - 1].sc;
        p->enabled = stack[depth - 1].enabled;
      }
      const char *name = (const char *)(data + pos);
      p->name=name;
      p->cpus = depth == 1 && eq(name, "cpus");
      p->reserved = depth == 1 && eq(name, "reserved-memory");
      p->chosen = depth == 1 && eq(name, "chosen");
      p->cpu = depth > 0 && stack[depth - 1].cpus && prefix(name, "cpu@");
      p->memory = depth == 1 && prefix(name, "memory@");
      pos = (pos + (uint)n + 4) & ~3U;
      if (pos > end) return BOOT_BAD_STRUCTURE;
    } else if (token == 3) {
      if (depth < 0 || end - pos < 8) return BOOT_BAD_STRUCTURE;
      uint len = be32(data + pos), nameoff = be32(data + pos + 4); pos += 8;
      if (len > end - pos || nameoff >= strings_size ||
          bounded_string(data + st + nameoff, strings_size - nameoff) < 0)
        return BOOT_BAD_PROPERTY;
      const char *name = (const char *)(data + st + nameoff);
      const uchar *value = data + pos;
      struct node *p = &stack[depth];
      static const char *const keys[]={"#address-cells","#size-cells","reg","ranges",
        "status","compatible","device_type","phandle","#interrupt-cells",
        "interrupt-controller","interrupts","interrupts-extended","timebase-frequency",
        "bootargs","stdout-path","linux,initrd-start","linux,initrd-end"};
      for(uint key=0;key<sizeof(keys)/sizeof(keys[0]);key++)if(eq(name,keys[key])) {
        if(p->seen&(1UL<<key))return BOOT_BAD_PROPERTY;
        p->seen|=1UL<<key;break;
      }
      if (eq(name, "#address-cells") || eq(name, "#size-cells")) {
        if (len != 4 || be32(value) > 4) return BOOT_BAD_PROPERTY;
        if (eq(name, "#address-cells")) p->ac = be32(value);
        else p->sc = be32(value);
      } else if (eq(name, "status")) {
        if (bounded_string(value, len) < 0) return BOOT_BAD_PROPERTY;
        p->enabled &= eq((const char *)value, "okay") || eq((const char *)value, "ok");
      } else if (eq(name, "device_type")) {
        if (bounded_string(value, len) < 0) return BOOT_BAD_PROPERTY;
        if (eq((const char *)value, "memory")) p->memory = 1;
      } else if (eq(name, "reg")) {
        if (p->reg) return BOOT_BAD_PROPERTY;
        p->reg = value; p->reglen = len;
      } else if (eq(name, "ranges")) {
        p->ranges = value; p->rangeslen = len;
      } else if (eq(name, "compatible")) {
        if (len && value[len - 1]) return BOOT_BAD_PROPERTY;
        p->plic = contains(value, len, "riscv,plic0") || contains(value, len, "sifive,plic-1.0.0");
        p->uart = contains(value, len, "ns16550a");
      } else if (eq(name, "interrupt-controller")) {
        if (len) return BOOT_BAD_PROPERTY;
        p->intc = 1;
      } else if (eq(name, "#interrupt-cells")) {
        if (len != 4 || !be32(value) || be32(value) > 4) return BOOT_BAD_PROPERTY;
        p->intcells = be32(value);
      } else if (eq(name, "phandle")) {
        if (len != 4 || !be32(value)) return BOOT_BAD_PROPERTY;
        p->phandle = be32(value);
      } else if (eq(name, "interrupts-extended")) {
        p->interrupts = value; p->interruptslen = len;
      } else if (eq(name, "interrupts")) {
        p->irqlen = len;
        if (len >= 4) p->irq = be32(value);
      } else if (p->cpus && eq(name, "timebase-frequency")) {
        if (len != 4 || !be32(value) || hz_seen++) return BOOT_BAD_PROPERTY;
        out->timebase_hz = be32(value);
      } else if (p->chosen && eq(name, "bootargs")) {
        int size = bounded_string(value, len);
        if (size < 0 || (uint)size >= BOOT_ARGS_LIMIT) return BOOT_BAD_PROPERTY;
        for (int i = 0; i <= size; i++) out->args[i] = value[i];
      } else if (p->chosen && eq(name, "rng-seed")) {
        // Retain only its location; the boot owner consumes and erases the seed.
        // One seed is allowed even if malformed input repeats the chosen node.
        if (len != BOOT_RNG_SEED_SIZE || out->rng_seed_offset) return BOOT_BAD_PROPERTY;
        out->rng_seed_offset = pos;
      } else if (p->chosen && (eq(name, "linux,initrd-start") || eq(name, "linux,initrd-end"))) {
        uint64 v;
        if ((len != 4 && len != 8) || cells(value, len / 4, &v)) return BOOT_BAD_PROPERTY;
        if (eq(name, "linux,initrd-start")) out->initrd_start = v;
        else out->initrd_end = v;
      }
      pos = (pos + len + 3) & ~3U;
      if (pos > end) return BOOT_BAD_STRUCTURE;
    } else if (token == 2) {
      if (depth < 0) return BOOT_BAD_STRUCTURE;
      struct node *p = &stack[depth];
      if (p->intc && p->phandle) {
        if (controller_count == BOOT_MAX_INTC) return BOOT_CAPACITY;
        for (uint i = 0; i < controller_count; i++)
          if (controllers[i].phandle == p->phandle) return BOOT_BAD_PROPERTY;
        struct intc *c = &controllers[controller_count++];
        c->phandle = p->phandle; c->cells = p->intcells; c->cpu = 0; c->hwid = 0;
        if (p->enabled && depth && stack[depth - 1].cpu) {
          struct node *cpu = &stack[depth - 1];
          if (!cpu->reg || cpu->reglen != cpu->parent_ac * 4 ||
              cells(cpu->reg, cpu->parent_ac, &c->hwid)) return BOOT_BAD_CPU;
          c->cpu = 1;
        }
      }
      if (p->enabled && p->cpu) {
        uint64 hwid;
        if (!p->reg || p->reglen != p->parent_ac * 4 ||
            cells(p->reg, p->parent_ac, &hwid)) return BOOT_BAD_CPU;
        if (out->cpu_count == BOOT_MAX_CPUS) return BOOT_CAPACITY;
        for (uint i = 0; i < out->cpu_count; i++)
          if (out->cpu[i].hwid == hwid) return BOOT_BAD_CPU;
        struct boot_cpu_desc *c = &out->cpu[out->cpu_count++];
        c->hwid = hwid; c->plic_context = ~0U;
      }
      int reserved = depth && stack[depth - 1].reserved;
      if (p->enabled && (p->memory || reserved || p->plic || p->uart)) {
        uint ac = p->parent_ac, sc = p->parent_sc, tuple = ac + sc;
        if (!p->reg || !ac || ac > 2 || !sc || sc > 2 || !tuple ||
            p->reglen % (tuple * 4)) return BOOT_BAD_PROPERTY;
        for (uint off = 0; off < p->reglen; off += tuple * 4) {
          uint64 base, size;
          if (cells(p->reg + off, ac, &base) ||
              cells(p->reg + off + ac * 4, sc, &size)) return BOOT_BAD_PROPERTY;
          if (!size || base > ~0UL - size) return BOOT_BAD_RANGE;
          if (!p->memory && !reserved) {
            int e = translate(stack, depth - 1, &base, size);
            if (e) return e;
          }
          int e = 0;
          if (p->memory) e = boot_range_add(out->ram, &out->ram_count, BOOT_MAX_RAM, base, size);
          if (reserved) e = boot_range_add(out->reserved, &out->reserved_count, BOOT_MAX_RESERVED, base, size);
          if (e) return e;
          if (p->plic) { out->plic = base; plic_ext = p->interrupts; plic_ext_len = p->interruptslen; }
          if (p->uart) {
            if (p->irqlen && p->irqlen != 4 && p->irqlen != 8) return BOOT_BAD_PROPERTY;
            if ((console && console_matches(stack,depth,console)) ||
                (!console && (!out->uart || base < out->uart))) {
              console_found=1;
              out->uart = base;
              if (p->irqlen) out->uart_irq = p->irq;
            }
          }
        }
      }
      --depth;
    } else if (token == 9) {
      if (depth != -1 || !root_seen) return BOOT_BAD_STRUCTURE;
      ended = 1; break;
    } else if (token != 4) return BOOT_BAD_STRUCTURE;
  }
  if (console && !console_found)return BOOT_MISSING_RESOURCE;
  if (!ended || !out->ram_count || !out->cpu_count) return BOOT_MISSING_RESOURCE;
  boot_ranges_normalize(out->ram, &out->ram_count);
  if ((out->initrd_start || out->initrd_end) &&
      out->initrd_end <= out->initrd_start) return BOOT_BAD_RANGE;
  if (out->initrd_end) {
    int contained = 0;
    for (uint i = 0; i < out->ram_count; i++)
      if (out->initrd_start >= out->ram[i].start && out->initrd_end <= out->ram[i].end) contained = 1;
    if (!contained) return BOOT_BAD_RANGE;
    int e = boot_range_add(out->reserved, &out->reserved_count, BOOT_MAX_RESERVED,
                          out->initrd_start, out->initrd_end - out->initrd_start);
    if (e) return e;
  }
  if (plic_ext) {
    uint offset = 0, context = 0;
    while (offset < plic_ext_len) {
      if (plic_ext_len - offset < 4) return BOOT_BAD_PROPERTY;
      uint phandle = be32(plic_ext + offset); offset += 4;
      struct intc *found = 0;
      for (uint i = 0; i < controller_count; i++)
        if (controllers[i].phandle == phandle) found = &controllers[i];
      if (!found || !found->cells || plic_ext_len - offset < found->cells * 4) return BOOT_BAD_PROPERTY;
      if (found->cpu && found->cells == 1 && be32(plic_ext + offset) == 9)
        for (uint i = 0; i < out->cpu_count; i++)
          if (out->cpu[i].hwid == found->hwid) {
            if (out->cpu[i].plic_context != ~0U) return BOOT_BAD_PROPERTY;
            out->cpu[i].plic_context = context;
          }
      offset += found->cells * 4; context++;
    }
  }
  boot_ranges_normalize(out->ram, &out->ram_count);
  boot_ranges_normalize(out->reserved, &out->reserved_count);
  return BOOT_OK;
}

const char *boot_error_string(int error)
{
  static const char *const messages[] = {
    "ok", "invalid FDT header", "invalid FDT structure", "invalid FDT property",
    "boot resource capacity", "invalid memory range", "invalid CPU topology", "missing boot resource"
  };
  return error >= 0 && error < (int)(sizeof(messages) / sizeof(messages[0])) ? messages[error] : "boot error";
}
