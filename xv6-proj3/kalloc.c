// Physical memory allocator, intended to allocate
// memory for user processes, kernel stacks, page table pages,
// and pipe buffers. Allocates 4096-byte pages.

#include "types.h"
#include "defs.h"
#include "param.h"
#include "memlayout.h"
#include "mmu.h"
#include "spinlock.h"

void freerange(void *vstart, void *vend);
extern char end[]; // first address after kernel loaded from ELF file
                   // defined by the kernel linker script in kernel.ld

struct run {
  struct run *next;
};

struct {
  struct spinlock lock;
  int use_lock;
  struct run *freelist;
} kmem;

struct {
  int num_free_pages;
  uint refcount[PHYSTOP >> PGSHIFT];
} pmem;

// Initialization happens in two phases.
// 1. main() calls kinit1() while still using entrypgdir to place just
// the pages mapped by entrypgdir on free list.
// 2. main() calls kinit2() with the rest of the physical pages
// after installing a full page table that maps them on all cores.
void
kinit1(void *vstart, void *vend)
{
  initlock(&kmem.lock, "kmem");
  kmem.use_lock = 0;
  freerange(vstart, vend);
}

void
kinit2(void *vstart, void *vend)
{
  freerange(vstart, vend);
  kmem.use_lock = 1;
  memset(&pmem.refcount, 0, sizeof(uint) * (PHYSTOP >> PGSHIFT));
  pmem.num_free_pages = 0;
}

void
freerange(void *vstart, void *vend)
{
  char *p;
  p = (char*)PGROUNDUP((uint)vstart);
  for(; p + PGSIZE <= (char*)vend; p += PGSIZE)
    kfree(p);
}
//PAGEBREAK: 21
// Give up one reference to the physical page at v, which
// normally came from kalloc(). The page only goes back on the
// free list once nobody is using it anymore. (While the
// allocator is starting up, pages have a count of 0 and are
// freed right away; see kinit above.)
void
kfree(char *v)
{
  struct run *r;
  uint pa = V2P(v);

  if((uint)v % PGSIZE || v < end || V2P(v) >= PHYSTOP)
    panic("kfree");

  if(kmem.use_lock)
    acquire(&kmem.lock);

  // Decrement and check under the same lock. Otherwise two
  // processes could both see 0 and free the page twice.
  if(get_refcount(pa) > 0)
    dec_refcount(pa);
  if(get_refcount(pa) > 0){
    if(kmem.use_lock)
      release(&kmem.lock);
    return;
  }

  // Fill with junk to catch dangling refs.
  memset(v, 1, PGSIZE);

  r = (struct run*)v;
  r->next = kmem.freelist;
  kmem.freelist = r;

  pmem.num_free_pages++;

  if(kmem.use_lock)
    release(&kmem.lock);
}

// Allocate one 4096-byte page of physical memory.
// Returns a pointer that the kernel can use.
// Returns 0 if the memory cannot be allocated.
char*
kalloc(void)
{
  struct run *r;

  if(kmem.use_lock)
    acquire(&kmem.lock);
  r = kmem.freelist;
  if(r){
    kmem.freelist = r->next;
    inc_refcount(V2P(r));
  }

  pmem.num_free_pages--;

  if(kmem.use_lock)
    release(&kmem.lock);
  return (char*)r;
}

int
freemem(void)
{
  return pmem.num_free_pages;
}

// How many page tables or kernel users hold the page at pa.
uint
get_refcount(uint pa)
{
  return pmem.refcount[pa >> PGSHIFT];
}

// Count one more user of the page at pa. The update is
// atomic, so this is safe to call without kmem.lock.
void
inc_refcount(uint pa)
{
  __sync_fetch_and_add(&pmem.refcount[pa >> PGSHIFT], 1);
}

// Count one less user of the page at pa. This only changes
// the counter, freeing the page is left to kfree().
void
dec_refcount(uint pa)
{
  __sync_fetch_and_sub(&pmem.refcount[pa >> PGSHIFT], 1);
}
