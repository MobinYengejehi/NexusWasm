#pragma once

#include "filesystem/FileSystemSession.hpp"
#include "wasi/WasiMemory.hpp"

#include <wasmtime.h>

namespace nexus::detail
{
    // One ABI callback can produce several semantic requests (prestat size
    // and name share a single operation). The session never handles pointers.
    enum class WasiFsCall
    {
        Prestat, PrestatName, Open, Close, Fdstat, SetRights, SetFlags,
        Read, Write, Pread, Pwrite, Seek, Tell, Stat, PathStat,
        Resize, Sync, Datasync, Readdir, Mkdir, Unlink, Rmdir, Rename,
        Unsupported
    };

    WasiErrno InvokeFileSystem(
        FileSystemSession&    session,
        WasiFsCall            call,
        const WasiMemory&     memory,
        const wasmtime_val_t* args
    );
}
