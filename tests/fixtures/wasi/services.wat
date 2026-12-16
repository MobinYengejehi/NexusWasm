(module
    (import "wasi_snapshot_preview1" "args_sizes_get"
        (func $args_sizes_get (param i32 i32) (result i32)))
    (import "wasi_snapshot_preview1" "args_get"
        (func $args_get (param i32 i32) (result i32)))
    (import "wasi_snapshot_preview1" "environ_sizes_get"
        (func $environ_sizes_get (param i32 i32) (result i32)))
    (import "wasi_snapshot_preview1" "environ_get"
        (func $environ_get (param i32 i32) (result i32)))
    (import "wasi_snapshot_preview1" "clock_time_get"
        (func $clock_time_get (param i32 i64 i32) (result i32)))
    (import "wasi_snapshot_preview1" "clock_res_get"
        (func $clock_res_get (param i32 i32) (result i32)))
    (import "wasi_snapshot_preview1" "random_get"
        (func $random_get (param i32 i32) (result i32)))

    (memory (export "memory") 1)

    (func (export "_start")
        ;; Arguments: alpha, beta; total NUL-terminated bytes = 11.
        i32.const 0
        i32.const 4
        call $args_sizes_get
        if unreachable end
        i32.const 0 i32.load i32.const 2 i32.ne if unreachable end
        i32.const 4 i32.load i32.const 11 i32.ne if unreachable end

        i32.const 8
        i32.const 32
        call $args_get
        if unreachable end
        i32.const 8 i32.load i32.const 32 i32.ne if unreachable end
        i32.const 12 i32.load i32.const 38 i32.ne if unreachable end
        i32.const 32 i32.load8_u i32.const 97 i32.ne if unreachable end
        i32.const 36 i32.load8_u i32.const 97 i32.ne if unreachable end
        i32.const 37 i32.load8_u i32.const 0 i32.ne if unreachable end
        i32.const 38 i32.load8_u i32.const 98 i32.ne if unreachable end
        i32.const 41 i32.load8_u i32.const 97 i32.ne if unreachable end
        i32.const 42 i32.load8_u i32.const 0 i32.ne if unreachable end

        ;; Environment: MODE=test; total NUL-terminated bytes = 10.
        i32.const 16
        i32.const 20
        call $environ_sizes_get
        if unreachable end
        i32.const 16 i32.load i32.const 1 i32.ne if unreachable end
        i32.const 20 i32.load i32.const 10 i32.ne if unreachable end
        i32.const 24
        i32.const 64
        call $environ_get
        if unreachable end
        i32.const 24 i32.load i32.const 64 i32.ne if unreachable end
        i32.const 64 i32.load8_u i32.const 77 i32.ne if unreachable end
        i32.const 68 i32.load8_u i32.const 61 i32.ne if unreachable end
        i32.const 72 i32.load8_u i32.const 116 i32.ne if unreachable end
        i32.const 73 i32.load8_u i32.const 0 i32.ne if unreachable end

        ;; Host clock values are returned in nanoseconds.
        i32.const 0
        i64.const 1
        i32.const 128
        call $clock_time_get
        if unreachable end
        i32.const 128 i64.load i64.const 123456 i64.ne if unreachable end

        i32.const 1
        i32.const 136
        call $clock_res_get
        if unreachable end
        i32.const 136 i64.load i64.const 10 i64.ne if unreachable end

        ;; Host-supplied deterministic test bytes.
        i32.const 144
        i32.const 4
        call $random_get
        if unreachable end
        i32.const 144 i32.load8_u i32.const 1 i32.ne if unreachable end
        i32.const 145 i32.load8_u i32.const 2 i32.ne if unreachable end
        i32.const 146 i32.load8_u i32.const 3 i32.ne if unreachable end
        i32.const 147 i32.load8_u i32.const 4 i32.ne if unreachable end
    )
)
