(module
  ;; A symmetric switch passes the suspended caller to its peer.
  (rec (type $entry (func (param (ref null $fiber))))
       (type $fiber (cont $entry)))
  (tag $yield)
  (global $count (mut i32) (i32.const 0))
  (global $limit (mut i32) (i32.const 0))

  (func $handoff (param $peer (ref null $fiber)) (result (ref null $fiber))
    (local $before i32)
    (local.set $before (global.get $count))
    (global.set $count (i32.add (local.get $before) (i32.const 1)))
    (switch $fiber $yield (local.get $peer))
    ;; This call can return only after the peer has switched back once.
    (if (i32.ne (global.get $count) (i32.add (local.get $before) (i32.const 2)))
      (then unreachable)))

  (func $play (type $entry) (param $peer (ref null $fiber))
    (loop $again
      (if (i32.lt_u (global.get $count) (global.get $limit))
        (then
          (local.set $peer (call $handoff (local.get $peer)))
          (br $again)))))
  (elem declare func $play)

  ;; One cold pair per call. The last fiber returns to the worker through resume.
  (func (export "run") (param $limit i32) (result i32)
    (global.set $count (i32.const 0))
    (global.set $limit (local.get $limit))
    (resume $fiber (on $yield switch)
      (cont.new $fiber (ref.func $play))
      (cont.new $fiber (ref.func $play)))
    (global.get $count)))
