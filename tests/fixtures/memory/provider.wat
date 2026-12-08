(module
    (memory (export "memory") 2 4)
    (func (export "bias") (param i32) (result i32)
        local.get 0
        i32.const 1
        i32.add)
    (func (export "read") (param i32) (result i32)
        local.get 0
        i32.load)
    (func (export "write") (param i32 i32) (result i32)
        local.get 0
        local.get 1
        i32.store
        local.get 1)
    (func (export "size") (result i32)
        memory.size)
    (func (export "grow") (param i32) (result i32)
        local.get 0
        memory.grow)
)
