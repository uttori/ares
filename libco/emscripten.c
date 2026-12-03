#include <emscripten/fiber.h>
#include "libco.h"
#include <stdlib.h>

// Each suspended emulated chip owns both a C stack and an Asyncify unwind stack.
typedef struct {
  emscripten_fiber_t fiber;
  void (*entry)(void);
  _Alignas(16) unsigned char stacks[];
} Context;

static emscripten_fiber_t host;
static unsigned char host_unwind[65536];
static emscripten_fiber_t* active;

cothread_t co_active(void) {
  if (!active) {
    emscripten_fiber_init_from_current_context(&host, host_unwind, sizeof(host_unwind));
    active = &host;
  }
  return active;
}

static void enter(void* data) {
  ((Context*)data)->entry();
  abort(); // ares chip entry points yield in a loop.
}

cothread_t co_derive(void* memory, unsigned size, void (*entry)(void)) {
  // A chip can reinitialize a caller-owned buffer. Both stacks must fit in the supplied size.
  if (!memory || size <= sizeof(Context) + 32) return NULL;
  unsigned stack_size = ((size - sizeof(Context)) / 2) & ~15u;
  Context* context = memory;
  context->entry = entry;
  emscripten_fiber_init(&context->fiber, enter, context, context->stacks, stack_size,
                        context->stacks + stack_size, stack_size);
  return context;
}

cothread_t co_create(unsigned size, void (*entry)(void)) {
  if (size <= sizeof(Context) + 32) return NULL;
  Context* context = malloc(size);
  if (!context) abort();
  return co_derive(context, size, entry);
}

// The browser worker measures switches per frame by subtracting two unsigned totals.
static unsigned switches;
EMSCRIPTEN_KEEPALIVE unsigned switch_count(void) { return switches; }

void co_switch(cothread_t next) {
  ++switches;
  emscripten_fiber_t* previous = co_active();
  active = next;
  emscripten_fiber_swap(previous, next);
}

void co_delete(cothread_t context) { free(context); }

// Raw-stack saves cannot restore the JS continuation. Use synchronized saves.
int co_serializable(void) { return 0; }
