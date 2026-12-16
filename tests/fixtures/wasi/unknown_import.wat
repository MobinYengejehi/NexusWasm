(module
    (import "wasi_snapshot_preview1" "path_open" (func $open))
    (memory (export "memory") 1)
    (func (export "_start") (call $open))
)
