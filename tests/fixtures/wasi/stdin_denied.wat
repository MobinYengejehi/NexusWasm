(module
    (import "wasi_snapshot_preview1" "fd_read"
        (func $read (param i32 i32 i32 i32) (result i32)))
    (memory (export "memory") 1)

    (func $check (param $actual i32) (param $expected i32)
        (if (i32.ne (local.get $actual) (local.get $expected)) (then unreachable))
    )

    (func (export "_start")
        (i32.store (i32.const 0) (i32.const 64))
        (i32.store (i32.const 4) (i32.const 8))
        ;; Explicit child denial must map to NOTCAPABLE and never reach provider.
        (call $check (call $read
            (i32.const 0) (i32.const 0) (i32.const 1) (i32.const 32)) (i32.const 76))
    )
)
