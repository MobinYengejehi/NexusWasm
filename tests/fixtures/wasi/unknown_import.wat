(module
    (import "wasi_snapshot_preview1" "nexus_unknown_wasi_import" (func $open))
    (memory (export "memory") 1)
    (func (export "_start") (call $open))
)
