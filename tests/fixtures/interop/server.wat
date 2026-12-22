(module
  (memory (export "memory") 1)
  (global $calls (mut i32) (i32.const 0))
  (func (export "add") (param i32 i32) (result i32)
    global.get $calls
    i32.const 1
    i32.add
    global.set $calls
    local.get 0
    local.get 1
    i32.add)
  (func (export "count") (result i32) global.get $calls)
  (func (export "mix") (param i64 f32 f64 i32) (result f64)
    local.get 0
    f64.convert_i64_s
    local.get 1
    f64.promote_f32
    f64.add
    local.get 2
    f64.add
    local.get 3
    f64.convert_i32_s
    f64.add)
  (func (export "fail") (result i32) unreachable)
)
