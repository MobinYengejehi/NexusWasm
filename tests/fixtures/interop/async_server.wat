(module
  (import "host" "delayed_add" (func $add (param i32 i32) (result i32)))
  (func (export "add") (param i32 i32) (result i32)
    local.get 0
    local.get 1
    call $add)
)
