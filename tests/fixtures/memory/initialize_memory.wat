(module
    (import "mem" "memory" (memory 1 5))
    (data (i32.const 68) "\2a\00\00\00")
    (func $start
        i32.const 64
        i32.const 77
        i32.store)
    (start $start))
