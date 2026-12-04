#include <emscripten/fiber.h>
#include <stdint.h>
#include <stdlib.h>

// The host and the two peers stay in this worker. Each peer owns both of its stacks.
static emscripten_fiber_t host, peers[2];
static _Alignas(16) unsigned char c_stack[2][65536], unwind[3][65536];
static unsigned count, limit;

static __attribute__((noinline)) void handoff(unsigned id) {
  unsigned before = count++;
  emscripten_fiber_swap(&peers[id], &peers[id ^ 1]);
  // Check the suspended call's local after exactly one switch in each direction.
  if (count != before + 2) abort();
}

static void play(void *arg) {
  unsigned id = (uintptr_t)arg;
  while (count < limit) handoff(id);
  emscripten_fiber_swap(&peers[id], &host);
  abort();
}

// Entry and return are outside the reported peer count in both backends.
void run(unsigned handoffs) {
  count = 0;
  limit = handoffs;
  emscripten_fiber_init_from_current_context(&host, unwind[2], sizeof(unwind[2]));
  for (uintptr_t id = 0; id < 2; ++id) {
    emscripten_fiber_init(&peers[id], play, (void *)id, c_stack[id], sizeof(c_stack[id]),
                          unwind[id], sizeof(unwind[id]));
  }
  emscripten_fiber_swap(&host, &peers[0]);
}

// The JS trampoline completes rewinding after the initial export has unwound.
unsigned completed(void) { return count; }
