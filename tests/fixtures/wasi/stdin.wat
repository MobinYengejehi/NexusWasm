(module
    (import "wasi_snapshot_preview1" "fd_read"
        (func $read (param i32 i32 i32 i32) (result i32)))
    (import "wasi_snapshot_preview1" "fd_write"
        (func $write (param i32 i32 i32 i32) (result i32)))
    (import "wasi_snapshot_preview1" "fd_fdstat_get"
        (func $stat (param i32 i32) (result i32)))
    (import "wasi_snapshot_preview1" "fd_seek"
        (func $seek (param i32 i64 i32 i32) (result i32)))
    (import "wasi_snapshot_preview1" "fd_close"
        (func $close (param i32) (result i32)))

    (memory (export "memory") 1)

    (func $check (param $actual i32) (param $expected i32)
        (if (i32.ne (local.get $actual) (local.get $expected)) (then unreachable))
    )

    (func $check64 (param $actual i64) (param $expected i64)
        (if (i64.ne (local.get $actual) (local.get $expected)) (then unreachable))
    )

    (func (export "_start") (local $status i32)
        ;; Two destination iovecs: 3 bytes at 64 and 5 bytes at 80.
        (i32.store (i32.const 0) (i32.const 64))
        (i32.store (i32.const 4) (i32.const 3))
        (i32.store (i32.const 8) (i32.const 80))
        (i32.store (i32.const 12) (i32.const 5))

        ;; The provider supplies "hello" (5 bytes), scattered across both iovecs.
        (local.set $status (call $read
            (i32.const 0) (i32.const 0) (i32.const 2) (i32.const 32)))
        (call $check (local.get $status) (i32.const 0))
        (call $check (i32.load (i32.const 32)) (i32.const 5))
        (call $check (i32.load8_u (i32.const 64)) (i32.const 104)) ;; h
        (call $check (i32.load8_u (i32.const 65)) (i32.const 101)) ;; e
        (call $check (i32.load8_u (i32.const 66)) (i32.const 108)) ;; l
        (call $check (i32.load8_u (i32.const 80)) (i32.const 108)) ;; l
        (call $check (i32.load8_u (i32.const 81)) (i32.const 111)) ;; o

        ;; The next provider response is empty and represents EOF.
        (local.set $status (call $read
            (i32.const 0) (i32.const 0) (i32.const 2) (i32.const 32)))
        (call $check (local.get $status) (i32.const 0))
        (call $check (i32.load (i32.const 32)) (i32.const 0))

        ;; stdin is readable but not writable.
        (call $check (call $write
            (i32.const 0) (i32.const 0) (i32.const 2) (i32.const 32)) (i32.const 8))

        ;; stdin is a character device with FD_READ (0x02), not FD_WRITE.
        (call $check (call $stat (i32.const 0) (i32.const 96)) (i32.const 0))
        (call $check (i32.load8_u (i32.const 96)) (i32.const 2))
        (call $check64 (i64.load (i32.const 104)) (i64.const 2))
        (call $check64 (i64.load (i32.const 112)) (i64.const 0))

        ;; A zero-capacity read succeeds without calling the provider.
        (call $check (call $read
            (i32.const 0) (i32.const -1) (i32.const 0) (i32.const 32)) (i32.const 0))
        (call $check (i32.load (i32.const 32)) (i32.const 0))

        ;; Character-device streams are not seekable.
        (call $check (call $seek
            (i32.const 0) (i64.const 0) (i32.const 0) (i32.const 120)) (i32.const 70))

        ;; Closing stdin makes subsequent reads fail with BADF.
        (call $check (call $close (i32.const 0)) (i32.const 0))
        (call $check (call $read
            (i32.const 0) (i32.const 0) (i32.const 2) (i32.const 32)) (i32.const 8))

        ;; stdout/stderr are not readable through fd_read.
        (call $check (call $read
            (i32.const 1) (i32.const 0) (i32.const 2) (i32.const 32)) (i32.const 8))
    )
)
