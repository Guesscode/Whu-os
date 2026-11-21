// size_t-correct, freestanding runtime for the pinned C lwext4 sources.
#include "types.h"
#include "arch.h"
#include "defs.h"
typedef __SIZE_TYPE__ size_t;
void *whu_lwext4_memset(void *dst,int value,size_t n)
{ unsigned char *d=dst;while(n--)*d++=value;return dst; }
void *whu_lwext4_memmove(void *dst,const void *src,size_t n)
{
  unsigned char *d=dst;const unsigned char *s=src;
  if((size_t)d>(size_t)s && (size_t)d-(size_t)s<n)while(n){--n;d[n]=s[n];}
  else for(size_t i=0;i<n;i++)d[i]=s[i];
  return dst;
}
void *whu_lwext4_memcpy(void *dst,const void *src,size_t n)
{ return whu_lwext4_memmove(dst,src,n); }
int whu_lwext4_memcmp(const void *a,const void *b,size_t n)
{ const unsigned char *x=a,*y=b;for(size_t i=0;i<n;i++)if(x[i]!=y[i])return x[i]-y[i];return 0; }
size_t whu_lwext4_strlen(const char *s) {size_t n=0;while(s[n])n++;return n;}
int whu_lwext4_strncmp(const char *a,const char *b,size_t n)
{ while(n && *a && *a==*b){a++;b++;n--;}return n?(unsigned char)*a-(unsigned char)*b:0; }
int whu_lwext4_strcmp(const char *a,const char *b)
{ while(*a && *a==*b){a++;b++;}return (unsigned char)*a-(unsigned char)*b; }
char *whu_lwext4_strcpy(char *d,const char *s)
{ char *out=d;while((*d++=*s++)){}return out; }
char *whu_lwext4_strncpy(char *d,const char *s,size_t n)
{char *out=d;while(n && *s){*d++=*s++;n--;}while(n--)*d++=0;return out;}
static void swap(unsigned char *a,unsigned char *b,size_t n)
{while(n--){unsigned char v=*a;*a++=*b;*b++=v;}}
static void sift(unsigned char *base,size_t root,size_t n,size_t size,
                 int (*cmp)(const void *,const void *))
{
  while(root<n/2) {
    size_t child=root*2+1;
    if(child+1<n && cmp(base+child*size,base+(child+1)*size)<0)child++;
    if(cmp(base+root*size,base+child*size)>=0)break;
    swap(base+root*size,base+child*size,size);root=child;
  }
}
void whu_lwext4_qsort(void *base,size_t n,size_t size,int (*cmp)(const void *,const void *))
{
  if(n<2 || !size)return;
  if(!base || !cmp || n>(size_t)-1/size)panic("lwext4 qsort range");
  unsigned char *p=base;
  for(size_t i=n/2;i;i--)sift(p,i-1,n,size,cmp);
  for(size_t end=n-1;end;end--){swap(p,p+end*size,size);sift(p,0,end,size,cmp);}
}
_Noreturn void whu_lwext4_assert_fail(const char *expr,const char *file,unsigned line)
{ printk("lwext4 assertion: %s at %s:%u\n",expr,file,line);panic("lwext4 assertion"); }
