#include <libco/libco.h>
#include <stdlib.h>

static cothread_t host, first, second;
static unsigned visits;

// Force a live linear-memory spill as well as a nested Wasm activation across the yield.
static __attribute__((noinline)) void yield(cothread_t self, cothread_t target, unsigned marker) {
  volatile unsigned saved[8];
  saved[marker & 7] = marker;
  if (co_active() != self) abort();
  co_switch(target);
  if (co_active() != self || saved[marker & 7] != marker) abort();
}

static void first_entry(void) {
  ++visits;
  yield(first, second, 17);
  ++visits;
  yield(first, host, 33);
  abort();
}

static void second_entry(void) {
  ++visits;
  yield(second, first, 65);
  ++visits;
  yield(second, host, 81);
  abort();
}

// Run repeatedly in one instance to exercise slot reuse after deletion.
unsigned run(void) {
  visits = 0;
  host = co_active();
  void *buffer = malloc(65536);
  first = co_derive(buffer, 65536, first_entry);
  second = co_create(65536, second_entry);
  if (!first || first != buffer || !second) abort();
  co_switch(first);
  if (co_active() != host || visits != 3) abort();
  co_switch(second);
  if (co_active() != host || visits != 4) abort();
  // Both peers are suspended in yield(). Replacing their stacks must restart both entries.
  if (co_derive(first, 65536, first_entry) != buffer) abort();
  if (co_derive(second, 65536, second_entry) != second) abort();
  co_switch(first);
  if (co_active() != host || visits != 7) abort();
  co_delete(second);
  co_delete(first);
  return visits;
}
