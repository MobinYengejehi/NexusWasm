(module
  (import "math.v1" "add" (func $add (param i32 i32) (result i32)))
  (memory (export "memory") 1)
  (func (export "run") (param i32 i32) (result i32)
    local.get 0
    local.get 1
    call $add)
)
