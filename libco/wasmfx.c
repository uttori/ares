#include "libco.h"
#include <emscripten.h>
#include <stdint.h>
#include <stdlib.h>

// LLVM spills C locals into linear memory. Each Wasm continuation needs a disjoint C stack too.
typedef struct Context {
  struct Context *next;
  void (*entry)(void);
  uintptr_t sp;
  unsigned slot;
} Context;

static Context host, *active = &host, *contexts;
static unsigned switches;

// wasm-merge replaces these JS stubs with direct Wasm calls. An unmerged module fails on first use.
EM_JS(unsigned, wasmfx_reset, (unsigned slot), { throw new Error("Unlinked wasmfx_reset"); });
EM_JS(void, wasmfx_drop, (unsigned slot), { throw new Error("Unlinked wasmfx_drop"); });
EM_JS(void, wasmfx_transfer, (unsigned from, unsigned to, uintptr_t *save, uintptr_t restore), {
  throw new Error("Unlinked wasmfx_transfer");
});

cothread_t co_active(void) { return active; }
int co_serializable(void) { return 0; }
EMSCRIPTEN_KEEPALIVE unsigned switch_count(void) { return switches; }

// This is the root of a newly resumed chip. libco entry points must switch away before returning.
EMSCRIPTEN_KEEPALIVE void wasmfx_enter(void) { active->entry(); abort(); }

// The handle retains this malloc-compatible buffer across resets until co_delete releases it.
cothread_t co_derive(void *memory, unsigned size, void (*entry)(void)) {
  if (!memory || size <= sizeof(Context) + 32 || memory == active) return NULL;
  Context *context = memory;
  // A caller may supply uninitialized storage. Only read its old slot if we registered it.
  Context *known = contexts;
  while (known && known != context) known = known->next;
  unsigned slot = wasmfx_reset(known ? known->slot : 0);
  if (!known) {
    context->next = contexts;
    contexts = context;
  }
  context->slot = slot;
  context->sp = ((uintptr_t)memory + size) & ~(uintptr_t)15;
  context->entry = entry;
  return context;
}

cothread_t co_create(unsigned size, void (*entry)(void)) {
  if (size <= sizeof(Context) + 32) return NULL;
  void *memory = malloc(size);
  if (!memory) abort();
  return co_derive(memory, size, entry);
}

void co_switch(cothread_t handle) {
  Context *next = handle, *previous = active;
  if (next == previous) return;
  ++switches;
  active = next;
  wasmfx_transfer(previous->slot, next->slot, &previous->sp, next->sp);
}

void co_delete(cothread_t handle) {
  Context **link = &contexts;
  while (*link && *link != handle) link = &(*link)->next;
  if (!*link) return;
  Context *context = *link;
  if (context == active) abort();
  *link = context->next;
  wasmfx_drop(context->slot);
  free(context);
}
