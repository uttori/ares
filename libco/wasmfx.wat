(module
  (import "core" "memory" (memory 0))
  (import "core" "__stack_pointer" (global $sp (mut i32)))
  (import "core" "wasmfx_enter" (func $enter))
  (rec (type $entry (func (param (ref null $fiber))))
       (type $fiber (cont $entry)))
  (tag $yield)
  (tag $exit (result (ref null $fiber)))
  ;; Slot zero identifies the host, which runs on the worker's original Wasm stack.
  (table $saved 1 (ref null $fiber))
  (global $from (mut i32) (i32.const 0))

  (func $remember (param $caller (ref null $fiber))
    (if (global.get $from)
      (then (table.set $saved (global.get $from) (local.get $caller)))))
  (func $start (type $entry) (param $caller (ref null $fiber))
    (call $remember (local.get $caller))
    (call $enter)
    unreachable)
  (elem declare func $start)

  (func (export "wasmfx_reset") (param $slot i32) (result i32)
    ;; Reset replaces a suspended stack in place. New chips reuse deleted slots.
    (if (i32.eqz (local.get $slot)) (then
      (local.set $slot (i32.const 1))
      (block $found (loop $scan
        (if (i32.eq (local.get $slot) (table.size $saved)) (then
          (if (i32.eq (table.grow $saved (ref.null $fiber) (i32.const 1)) (i32.const -1))
            (then unreachable))
          (br $found)))
        (br_if $found (ref.is_null (table.get $saved (local.get $slot))))
        (local.set $slot (i32.add (local.get $slot) (i32.const 1)))
        (br $scan)))))
    (table.set $saved (local.get $slot) (cont.new $fiber (ref.func $start)))
    (local.get $slot))
  (func (export "wasmfx_drop") (param $slot i32)
    (table.set $saved (local.get $slot) (ref.null $fiber)))

  (func (export "wasmfx_transfer") (param $prev i32) (param $next i32) (param $save i32) (param $restore i32)
    ;; No C code may run between changing the linear stack and transferring control.
    (i32.store (local.get $save) (global.get $sp))
    (global.set $sp (local.get $restore))
    (global.set $from (local.get $prev))
    (if (i32.eqz (local.get $prev)) (then
      (block $returned (result (ref $fiber))
        (resume $fiber (on $yield switch) (on $exit $returned)
          (ref.null $fiber) (table.get $saved (local.get $next)))
        unreachable)
      (call $remember)
      (return)))
    ;; Only host boundaries unwind to the prompt. Chip-to-chip transfers use direct switch.
    (if (result (ref null $fiber)) (local.get $next)
      (then (switch $fiber $yield (table.get $saved (local.get $next))))
      (else (suspend $exit)))
    (call $remember)))
