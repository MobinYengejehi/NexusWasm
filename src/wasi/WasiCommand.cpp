#include <nexuswasm/ExecutionDomain.hpp>
#include <nexuswasm/OutputService.hpp>
#include <nexuswasm/WasiServices.hpp>

#include <cstring>
#include <exception>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "wasi/WasiMemory.hpp"
#include "wasi/WasiFileSystem.hpp"
#include "wasmtime/WasmtimeError.hpp"
#include "wasmtime/WasmtimeState.hpp"

namespace nexus::detail
{
    namespace
    {
        constexpr char WasiModule[] = "wasi_snapshot_preview1";

        struct CommandState final
        {
            ServiceScope                 services;
            std::optional<std::uint32_t> exitCode;

            std::shared_ptr<FileSystemSession> filesystem;

            bool stdinOpen = true;
            bool stdoutOpen = true;
            bool stderrOpen = true;

            [[nodiscard]]
            bool IsOpen(const std::uint32_t fd) const noexcept
            {
                return (fd == 0 && stdinOpen) || (fd == 1 && stdoutOpen) || (fd == 2 && stderrOpen);
            }

            [[nodiscard]]
            bool IsReadable(const std::uint32_t fd) const noexcept
            {
                return fd == 0 && stdinOpen;
            }

            [[nodiscard]]
            bool IsWritable(const std::uint32_t fd) const noexcept
            {
                return (fd == 1 && stdoutOpen) || (fd == 2 && stderrOpen);
            }
        };

        struct ExternGuard final
        {
            wasmtime_extern_t item{};
            bool              valid = false;

            ~ExternGuard()
            {
                if (valid)
                {
                    wasmtime_extern_delete(&item);
                }
            }
        };

        [[nodiscard]]
        std::optional<WasiMemory> GetMemory(wasmtime_caller_t* caller, ExternGuard& memory)
        {
            memory.valid = wasmtime_caller_export_get(caller, "memory", 6, &memory.item);
            if (!memory.valid || memory.item.kind != WASMTIME_EXTERN_MEMORY)
            {
                return std::nullopt;
            }

            auto*       context = wasmtime_caller_context(caller);
            const auto& handle = memory.item.of.memory;

            return WasiMemory{
                wasmtime_memory_data(context, &handle),
                wasmtime_memory_data_size(context, &handle)
            };
        }

        [[nodiscard]]
        WasiErrno MapServiceError(const ErrorCode code) noexcept
        {
            switch (code)
            {
            case ErrorCode::ServiceCapabilityDenied:
            case ErrorCode::ServicePolicyDenied:
            case ErrorCode::ServiceNotFound:
            case ErrorCode::ServiceFrontendNotFound:
            case ErrorCode::ServiceQuotaExceeded:
            case ErrorCode::ResourceLimitExceeded:
            case ErrorCode::ServiceProviderNotFound:
            case ErrorCode::ServiceContractMismatch:
                return WasiErrno::NotCapable;
            case ErrorCode::InvalidServiceRequest:
            case ErrorCode::InvalidResourceRequest:
                return WasiErrno::Invalid;
            default:
                return WasiErrno::Io;
            }
        }

        [[nodiscard]]
        WasiErrno WriteOutput(
            CommandState&       state,
            wasmtime_caller_t*  caller,
            const std::uint32_t fd,
            const std::uint32_t iovecs,
            const std::uint32_t count,
            const std::uint32_t nwritten
        )
        {
            if (!state.IsWritable(fd))
            {
                return WasiErrno::BadFile;
            }

            ExternGuard memory;
            const auto  view = GetMemory(caller, memory);
            if (!view)
            {
                return WasiErrno::Fault;
            }

            ServicePayload bytes;
            const auto     status = view->ReadIovecs(iovecs, count, nwritten, bytes);
            if (status != WasiErrno::Success)
            {
                return status;
            }

            const auto size = static_cast<std::uint32_t>(bytes.size());
            auto       result = OutputService::Write(
                state.services,
                OutputService::WasiPreview1Frontend(),
                fd == 1 ? OutputStream::Stdout : OutputStream::Stderr,
                std::move(bytes)
            );

            if (!result)
            {
                return MapServiceError(result.GetError().Code());
            }

            // No guest pointer reaches the provider. Output is copied into an
            // owned payload before the service boundary is crossed.
            return view->WriteU32(nwritten, size) ? WasiErrno::Success : WasiErrno::Fault;
        }

        [[nodiscard]]
        WasiErrno ReadInput(
            CommandState&       state,
            wasmtime_caller_t*  caller,
            const std::uint32_t fd,
            const std::uint32_t iovecs,
            const std::uint32_t count,
            const std::uint32_t nread
        )
        {
            if (!state.IsReadable(fd))
            {
                return WasiErrno::BadFile;
            }

            ExternGuard memory;
            const auto  view = GetMemory(caller, memory);
            if (!view)
            {
                return WasiErrno::Fault;
            }

            std::vector<WasiIovec> destinations;
            std::uint32_t          capacity = 0;
            const auto             validation = view->GetWritableIovecs(iovecs, count, nread, destinations, capacity);
            if (validation != WasiErrno::Success)
            {
                return validation;
            }

            // A zero-capacity read succeeds without dispatching a provider.
            if (capacity == 0)
            {
                return view->WriteU32(nread, 0) ? WasiErrno::Success : WasiErrno::Fault;
            }

            auto bytes = StandardInputService::Read(
                state.services,
                StandardInputService::WasiPreview1Frontend(),
                capacity
            );
            if (!bytes)
            {
                return MapServiceError(bytes.GetError().Code());
            }

            // The service contract guarantees bytes.size() <= capacity. The
            // memory helper still revalidates all ranges before writing.
            return view->WriteIovecs(destinations, nread, bytes.Value()) ? WasiErrno::Success : WasiErrno::Fault;
        }

        [[nodiscard]]
        WasiErrno WriteCollectionSizes(
            wasmtime_caller_t*              caller,
            const std::uint32_t             countOffset,
            const std::uint32_t             bytesOffset,
            const std::vector<std::string>& values
        )
        {
            ExternGuard memory;
            const auto  view = GetMemory(caller, memory);
            if (!view || !view->Contains(countOffset, 4) || !view->Contains(bytesOffset, 4))
            {
                return WasiErrno::Fault;
            }

            std::uint32_t count = 0;
            std::uint32_t bytes = 0;
            if (!view->GetStringVectorSizes(values, count, bytes))
            {
                return WasiErrno::TooBig;
            }

            return view->WriteU32(countOffset, count) && view->WriteU32(bytesOffset, bytes) ? WasiErrno::Success : WasiErrno::Fault;
        }

        [[nodiscard]]
        WasiErrno WriteCollection(
            wasmtime_caller_t*              caller,
            const std::uint32_t             pointerOffset,
            const std::uint32_t             bufferOffset,
            const std::vector<std::string>& values
        )
        {
            ExternGuard memory;
            const auto  view = GetMemory(caller, memory);
            if (!view)
            {
                return WasiErrno::Fault;
            }

            return view->WriteStringVector(pointerOffset, bufferOffset, values) ? WasiErrno::Success : WasiErrno::Fault;
        }

        [[nodiscard]]
        std::vector<std::string> FlattenEnvironment(const WasiEnvironment& environment)
        {
            std::vector<std::string> values;
            values.reserve(environment.size());

            for (const auto& entry : environment)
            {
                std::string value;
                value.reserve(entry.first.size() + 1 + entry.second.size());
                value.append(entry.first);
                value.push_back('=');
                value.append(entry.second);

                values.push_back(std::move(value));
            }

            return values;
        }

        WasiErrno CallFileSystem(
            CommandState&         state,
            wasmtime_caller_t*    caller,
            WasiFsCall            call,
            const wasmtime_val_t* args
        )
        {
            // No memory is required for operations without pointer arguments.
            ExternGuard memory;

            if (
                call == WasiFsCall::Close || call == WasiFsCall::SetRights ||
                call == WasiFsCall::SetFlags || call == WasiFsCall::Resize ||
                call == WasiFsCall::Sync || call == WasiFsCall::Datasync ||
                call == WasiFsCall::Unsupported
            )
            {
                return InvokeFileSystem(*state.filesystem, call, WasiMemory{ nullptr, 0 }, args);
            }

            const auto view = GetMemory(caller, memory);
            if (!view)
            {
                return WasiErrno::Fault;
            }

            return InvokeFileSystem(*state.filesystem, call, *view, args);
        }

        template<WasiFsCall call>
        wasm_trap_t* InvokeFs(
            void*                 environment,
            wasmtime_caller_t*    caller,
            const wasmtime_val_t* args,
            std::size_t           argumentCount,
            wasmtime_val_t*       results,
            std::size_t           resultCount
        ) noexcept
        {
            constexpr std::size_t expected = (
                call == WasiFsCall::Open ? 9 :
                call == WasiFsCall::Rename ? 6 :
                (
                    call == WasiFsCall::Pread || call == WasiFsCall::Pwrite ||
                    call == WasiFsCall::PathStat || call == WasiFsCall::Readdir
                ) ? 5 :
                (
                    call == WasiFsCall::Read || call == WasiFsCall::Write ||
                    call == WasiFsCall::Seek
                ) ? 4 :
                (
                    call == WasiFsCall::PrestatName || call == WasiFsCall::SetRights ||
                    call == WasiFsCall::Mkdir || call == WasiFsCall::Unlink ||
                    call == WasiFsCall::Rmdir
                ) ? 3 :
                (
                    call == WasiFsCall::Prestat || call == WasiFsCall::Fdstat ||
                    call == WasiFsCall::SetFlags || call == WasiFsCall::Tell ||
                    call == WasiFsCall::Stat || call == WasiFsCall::Resize
                ) ? 2 :
                1
            );

            if (resultCount != 1 || (call != WasiFsCall::Unsupported && argumentCount != expected))
            {
                constexpr char message[] = "Invalid WASI filesystem callback signature";
                return wasmtime_trap_new(message, sizeof(message) - 1);
            }

            WasiErrno status = WasiErrno::Io;

            try
            {
                status = CallFileSystem(*static_cast<CommandState*>(environment), caller, call, args);
            }
            catch (...)
            {
                status = WasiErrno::Io;
            }

            results[0].kind = WASMTIME_I32;
            results[0].of.i32 = static_cast<std::int32_t>(status);

            return nullptr;
        }

        enum class Operation
        {
            Write,
            Read,
            Fdstat,
            Close,
            Seek,
            ArgumentsSizes,
            ArgumentsGet,
            EnvironmentSizes,
            EnvironmentGet,
            ClockTime,
            ClockResolution,
            Random,
            Exit
        };

        template<Operation operation>
        wasm_trap_t* Invoke(
            void*                 environment,
            wasmtime_caller_t*    caller,
            const wasmtime_val_t* args,
            const std::size_t     argumentCount,
            wasmtime_val_t*       results,
            const std::size_t     resultCount
        ) noexcept
        {
            // Signatures are fixed in DefineFrontend; never trust a guest
            // pointer or let an exception cross Wasmtime's C ABI.

            auto& state = *static_cast<CommandState*>(environment);

            constexpr std::size_t expectedArguments = (
                operation == Operation::Write || operation == Operation::Read || operation == Operation::Seek ? 4 :
                operation == Operation::ClockTime ? 3 :
                operation == Operation::Fdstat || operation == Operation::ArgumentsSizes ||
                operation == Operation::ArgumentsGet || operation == Operation::EnvironmentSizes ||
                operation == Operation::EnvironmentGet || operation == Operation::ClockResolution ||
                operation == Operation::Random ? 2 :
                operation == Operation::Close || operation == Operation::Exit ? 1 : 0
            );
            constexpr std::size_t expectedResults = operation == Operation::Exit ? 0 : 1;

            if (argumentCount != expectedArguments || resultCount != expectedResults)
            {
                constexpr char message[] = "Invalid WASI host callback signature";
                return wasmtime_trap_new(message, sizeof(message) - 1);
            }

            const auto arg = [args](const std::size_t index) noexcept
            {
                return static_cast<std::uint32_t>(args[index].of.i32);
            };

            if constexpr (operation == Operation::Exit)
            {
                state.exitCode = arg(0);
                constexpr char message[] = "WASI command exited";
                return wasmtime_trap_new(message, sizeof(message) - 1);
            }
            else
            {
                WasiErrno status = WasiErrno::Io;

                try
                {
                    if constexpr (operation == Operation::Write)
                    {
                        status = (
                            arg(0) >= 3 ?
                            CallFileSystem(state, caller, WasiFsCall::Write, args) :
                            WriteOutput(state, caller, arg(0), arg(1), arg(2), arg(3))
                        );
                    }
                    else if constexpr (operation == Operation::Read)
                    {
                        status = (
                            arg(0) >= 3 ?
                            CallFileSystem(state, caller, WasiFsCall::Read, args) :
                            ReadInput(state, caller, arg(0), arg(1), arg(2), arg(3))
                        );
                    }
                    else if constexpr (operation == Operation::Fdstat)
                    {
                        if (arg(0) >= 3)
                        {
                            status = CallFileSystem(state, caller, WasiFsCall::Fdstat, args);
                        }
                        else if (!state.IsOpen(arg(0)))
                        {
                            status = WasiErrno::BadFile;
                        }
                        else
                        {
                            ExternGuard memory;
                            const auto  view = GetMemory(caller, memory);
                            status = view && view->WriteFdstat(arg(1), arg(0) == 0) ? WasiErrno::Success : WasiErrno::Fault;
                        }
                    }
                    else if constexpr (operation == Operation::Close)
                    {
                        if (arg(0) >= 3)
                        {
                            status = CallFileSystem(state, caller, WasiFsCall::Close, args);
                        }
                        else if (!state.IsOpen(arg(0)))
                        {
                            status = WasiErrno::BadFile;
                        }
                        else
                        {
                            if (arg(0) == 0)
                            {
                                state.stdinOpen = false;
                            }
                            else if (arg(0) == 1)
                            {
                                state.stdoutOpen = false;
                            }
                            else
                            {
                                state.stderrOpen = false;
                            }

                            status = WasiErrno::Success;
                        }
                    }
                    else if constexpr (operation == Operation::Seek)
                    {
                        status = (
                            arg(0) >= 3 ?
                            CallFileSystem(state, caller, WasiFsCall::Seek, args) :
                            (state.IsOpen(arg(0)) ? WasiErrno::Pipe : WasiErrno::BadFile)
                        );
                    }
                    else if constexpr (operation == Operation::ArgumentsSizes)
                    {
                        auto values = ArgumentsService::Get(state.services, ArgumentsService::WasiPreview1Frontend(), "args_sizes_get");
                        status = (
                            values ?
                            WriteCollectionSizes(caller, arg(0), arg(1), values.Value()) :
                            MapServiceError(values.GetError().Code())
                        );
                    }
                    else if constexpr (operation == Operation::ArgumentsGet)
                    {
                        auto values = ArgumentsService::Get(state.services, ArgumentsService::WasiPreview1Frontend(), "args_get");
                        status = (
                            values ?
                            WriteCollection(caller, arg(0), arg(1), values.Value()) :
                            MapServiceError(values.GetError().Code())
                        );
                    }
                    else if constexpr (operation == Operation::EnvironmentSizes)
                    {
                        auto environmentValues = EnvironmentService::Get(state.services, EnvironmentService::WasiPreview1Frontend(), "environ_sizes_get");
                        if (!environmentValues)
                        {
                            status = MapServiceError(environmentValues.GetError().Code());
                        }
                        else
                        {
                            const auto values = FlattenEnvironment(environmentValues.Value());
                            status = WriteCollectionSizes(caller, arg(0), arg(1), values);
                        }
                    }
                    else if constexpr (operation == Operation::EnvironmentGet)
                    {
                        auto environmentValues = EnvironmentService::Get(state.services, EnvironmentService::WasiPreview1Frontend(), "environ_get");
                        if (!environmentValues)
                        {
                            status = MapServiceError(environmentValues.GetError().Code());
                        }
                        else
                        {
                            const auto values = FlattenEnvironment(environmentValues.Value());
                            status = WriteCollection(caller, arg(0), arg(1), values);
                        }
                    }
                    else if constexpr (operation == Operation::ClockTime)
                    {
                        ExternGuard memory;
                        const auto  view = GetMemory(caller, memory);
                        if (!view || !view->Contains(arg(2), 8))
                        {
                            status = WasiErrno::Fault;
                        }
                        else
                        {
                            const auto clock = static_cast<WasiClockId>(arg(0));
                            const auto precision = static_cast<std::uint64_t>(args[1].of.i64);

                            auto value = ClockService::GetTime(state.services, ClockService::WasiPreview1Frontend(), clock, precision);
                            status = (
                                value ?
                                (view->WriteU64(arg(2), value.Value()) ? WasiErrno::Success : WasiErrno::Fault) :
                                MapServiceError(value.GetError().Code())
                            );
                        }
                    }
                    else if constexpr (operation == Operation::ClockResolution)
                    {
                        ExternGuard memory;
                        const auto  view = GetMemory(caller, memory);
                        if (!view || !view->Contains(arg(1), 8))
                        {
                            status = WasiErrno::Fault;
                        }
                        else
                        {
                            const auto clock = static_cast<WasiClockId>(arg(0));
                            auto       value = ClockService::GetResolution(state.services, ClockService::WasiPreview1Frontend(), clock);

                            status = (
                                value ?
                                (view->WriteU64(arg(1), value.Value()) ? WasiErrno::Success : WasiErrno::Fault) :
                                MapServiceError(value.GetError().Code())
                            );
                        }
                    }
                    else if constexpr (operation == Operation::Random)
                    {
                        ExternGuard memory;
                        const auto  view = GetMemory(caller, memory);
                        const auto  count = arg(1);

                        if (count > WasiMaxWriteBytes)
                        {
                            status = WasiErrno::TooBig;
                        }
                        else if (!view || !view->Contains(arg(0), count))
                        {
                            status = WasiErrno::Fault;
                        }
                        else
                        {
                            auto bytes = RandomService::GetBytes(state.services, RandomService::WasiPreview1Frontend(), count);
                            status = (
                                bytes ?
                                (view->WriteBytes(arg(0), bytes.Value()) ? WasiErrno::Success : WasiErrno::Fault) :
                                MapServiceError(bytes.GetError().Code())
                            );
                        }
                    }
                }
                catch (...)
                {
                    status = WasiErrno::Io;
                }

                results[0].kind = WASMTIME_I32;
                results[0].of.i32 = static_cast<std::int32_t>(status);

                return nullptr;
            }
        }

        struct FunctionTypeDeleter final
        {
            void operator()(wasm_functype_t* type) const noexcept
            {
                if (type != nullptr)
                {
                    wasm_functype_delete(type);
                }
            }
        };

        [[nodiscard]]
        Result<void> DefineFunction(
            wasmtime_linker_t*                          linker,
            CommandState&                               state,
            const char*                                 name,
            const std::initializer_list<wasm_valkind_t> parameters,
            const bool                                  returnsErrno,
            const wasmtime_func_callback_t              callback
        )
        {
            wasm_valtype_vec_t args{};
            wasm_valtype_vec_t results{};
            wasm_valtype_vec_new_uninitialized(&args, parameters.size());
            wasm_valtype_vec_new_uninitialized(&results, returnsErrno ? 1 : 0);

            std::size_t index = 0;
            for (const auto kind : parameters)
            {
                args.data[index++] = wasm_valtype_new(kind);
            }
            if (returnsErrno)
            {
                results.data[0] = wasm_valtype_new(WASM_I32);
            }

            std::unique_ptr<wasm_functype_t, FunctionTypeDeleter> type{ wasm_functype_new(&args, &results) };
            if (!type)
            {
                return Error{
                    ErrorCode::LinkerDefinitionFailed,
                    "Failed to create WASI function type."
                };
            }

            auto* error = wasmtime_linker_define_func(
                linker,
                WasiModule,
                sizeof(WasiModule) - 1,
                name,
                std::strlen(name),
                type.get(),
                callback,
                &state,
                nullptr
            );
            if (error != nullptr)
            {
                return Error{
                    ErrorCode::LinkerDefinitionFailed,
                    TakeWasmtimeError(error)
                };
            }

            return {};
        }

        [[nodiscard]]
        Result<void> DefineFrontend(wasmtime_linker_t* linker, CommandState& state)
        {
            struct Binding final
            {
                const char*                           name;
                std::initializer_list<wasm_valkind_t> parameters;
                bool                                  returnsErrno;
                wasmtime_func_callback_t              callback;
            };

            const Binding bindings[] = {
                { "fd_write", { WASM_I32, WASM_I32, WASM_I32, WASM_I32 }, true, &Invoke<Operation::Write> },
                { "fd_fdstat_get", { WASM_I32, WASM_I32 }, true, &Invoke<Operation::Fdstat> },
                { "fd_close", { WASM_I32 }, true, &Invoke<Operation::Close> },
                { "fd_seek", { WASM_I32, WASM_I64, WASM_I32, WASM_I32 }, true, &Invoke<Operation::Seek> },
                { "args_sizes_get", { WASM_I32, WASM_I32 }, true, &Invoke<Operation::ArgumentsSizes> },
                { "args_get", { WASM_I32, WASM_I32 }, true, &Invoke<Operation::ArgumentsGet> },
                { "environ_sizes_get", { WASM_I32, WASM_I32 }, true, &Invoke<Operation::EnvironmentSizes> },
                { "environ_get", { WASM_I32, WASM_I32 }, true, &Invoke<Operation::EnvironmentGet> },
                { "clock_time_get", { WASM_I32, WASM_I64, WASM_I32 }, true, &Invoke<Operation::ClockTime> },
                { "clock_res_get", { WASM_I32, WASM_I32 }, true, &Invoke<Operation::ClockResolution> },
                { "random_get", { WASM_I32, WASM_I32 }, true, &Invoke<Operation::Random> },
                { "fd_read", { WASM_I32, WASM_I32, WASM_I32, WASM_I32 }, true, &Invoke<Operation::Read> },
                { "fd_prestat_get", { WASM_I32, WASM_I32 }, true, &InvokeFs<WasiFsCall::Prestat> },
                { "fd_prestat_dir_name", { WASM_I32, WASM_I32, WASM_I32 }, true, &InvokeFs<WasiFsCall::PrestatName> },
                { "fd_fdstat_set_flags", { WASM_I32, WASM_I32 }, true, &InvokeFs<WasiFsCall::SetFlags> },
                { "fd_filestat_get", { WASM_I32, WASM_I32 }, true, &InvokeFs<WasiFsCall::Stat> },
                { "path_open", { WASM_I32, WASM_I32, WASM_I32, WASM_I32, WASM_I32, WASM_I64, WASM_I64, WASM_I32, WASM_I32 }, true, &InvokeFs<WasiFsCall::Open> },
                { "fd_fdstat_set_rights", { WASM_I32, WASM_I64, WASM_I64 }, true, &InvokeFs<WasiFsCall::SetRights> },
                { "fd_pread", { WASM_I32, WASM_I32, WASM_I32, WASM_I64, WASM_I32 }, true, &InvokeFs<WasiFsCall::Pread> },
                { "fd_pwrite", { WASM_I32, WASM_I32, WASM_I32, WASM_I64, WASM_I32 }, true, &InvokeFs<WasiFsCall::Pwrite> },
                { "fd_tell", { WASM_I32, WASM_I32 }, true, &InvokeFs<WasiFsCall::Tell> },
                { "path_filestat_get", { WASM_I32, WASM_I32, WASM_I32, WASM_I32, WASM_I32 }, true, &InvokeFs<WasiFsCall::PathStat> },
                { "fd_filestat_set_size", { WASM_I32, WASM_I64 }, true, &InvokeFs<WasiFsCall::Resize> },
                { "fd_sync", { WASM_I32 }, true, &InvokeFs<WasiFsCall::Sync> },
                { "fd_datasync", { WASM_I32 }, true, &InvokeFs<WasiFsCall::Datasync> },
                { "fd_readdir", { WASM_I32, WASM_I32, WASM_I32, WASM_I64, WASM_I32 }, true, &InvokeFs<WasiFsCall::Readdir> },
                { "path_create_directory", { WASM_I32, WASM_I32, WASM_I32 }, true, &InvokeFs<WasiFsCall::Mkdir> },
                { "path_unlink_file", { WASM_I32, WASM_I32, WASM_I32 }, true, &InvokeFs<WasiFsCall::Unlink> },
                { "path_remove_directory", { WASM_I32, WASM_I32, WASM_I32 }, true, &InvokeFs<WasiFsCall::Rmdir> },
                { "path_rename", { WASM_I32, WASM_I32, WASM_I32, WASM_I32, WASM_I32, WASM_I32 }, true, &InvokeFs<WasiFsCall::Rename> },
                { "fd_advise", { WASM_I32, WASM_I64, WASM_I64, WASM_I32 }, true, &InvokeFs<WasiFsCall::Unsupported> },
                { "fd_allocate", { WASM_I32, WASM_I64, WASM_I64 }, true, &InvokeFs<WasiFsCall::Unsupported> },
                { "fd_filestat_set_times", { WASM_I32, WASM_I64, WASM_I64, WASM_I32 }, true, &InvokeFs<WasiFsCall::Unsupported> },
                { "path_filestat_set_times", { WASM_I32, WASM_I32, WASM_I32, WASM_I32, WASM_I64, WASM_I64, WASM_I32 }, true, &InvokeFs<WasiFsCall::Unsupported> },
                { "path_link", { WASM_I32, WASM_I32, WASM_I32, WASM_I32, WASM_I32, WASM_I32, WASM_I32 }, true, &InvokeFs<WasiFsCall::Unsupported> },
                { "path_symlink", { WASM_I32, WASM_I32, WASM_I32, WASM_I32, WASM_I32 }, true, &InvokeFs<WasiFsCall::Unsupported> },
                { "path_readlink", { WASM_I32, WASM_I32, WASM_I32, WASM_I32, WASM_I32, WASM_I32 }, true, &InvokeFs<WasiFsCall::Unsupported> },
                { "fd_renumber", { WASM_I32, WASM_I32 }, true, &InvokeFs<WasiFsCall::Unsupported> },
                { "proc_exit", { WASM_I32 }, false, &Invoke<Operation::Exit> }
            };

            for (const auto& binding : bindings)
            {
                auto result = DefineFunction(linker, state, binding.name, binding.parameters, binding.returnsErrno, binding.callback);
                if (!result)
                {
                    return result.GetError();
                }
            }

            return {};
        }

        [[nodiscard]]
        Result<void> ValidateCommand(const ModuleMetadata& metadata)
        {
            bool hasStart = false;
            bool hasMemory = false;

            for (const auto& exported : metadata.exports)
            {
                if (exported.name == "_start")
                {
                    if (
                        exported.kind != WASM_EXTERN_FUNC ||
                        !exported.functionSignature.parameters.empty() ||
                        !exported.functionSignature.results.empty()
                    )
                    {
                        return Error{
                            ErrorCode::SignatureMismatch,
                            "WASI command _start must have signature () -> ()."
                        };
                    }

                    hasStart = true;
                }
                else if (exported.name == "memory")
                {
                    const auto& type = exported.memoryType;
                    if (exported.kind != WASM_EXTERN_MEMORY || type.is64 || type.shared || type.pageSizeLog2 != 16)
                    {
                        return Error{
                            ErrorCode::UnsupportedMemoryType,
                            "WASI Preview 1 requires exported non-shared memory32."
                        };
                    }

                    hasMemory = true;
                }
            }

            if (!hasStart || !hasMemory)
            {
                return Error{
                    ErrorCode::ExportNotFound,
                    "WASI command must export _start and memory."
                };
            }

            for (const auto& imported : metadata.imports)
            {
                if (imported.module != WasiModule || imported.kind != WASM_EXTERN_FUNC)
                {
                    return Error{
                        ErrorCode::UnresolvedImport,
                        "WASI command imports must be Preview 1 functions."
                    };
                }
            }

            return {};
        }

        [[nodiscard]]
        Result<std::uint32_t> RunCommand(
            const std::shared_ptr<EngineState>& engine,
            const std::shared_ptr<ModuleState>& module,
            ServiceScope                        services,
            const WasiCommandOptions&           options
        )
        {
            auto validation = ValidateCommand(module->metadata);
            if (!validation)
            {
                return validation.GetError();
            }

            // State must outlive the private Store and Linker callbacks.
            auto filesystem = FileSystemSession::Create(services, options);
            if (!filesystem)
            {
                return filesystem.GetError();
            }

            CommandState state{ std::move(services), std::nullopt, std::move(filesystem).Value(), true, true, true };
            StorePtr     store{ wasmtime_store_new(engine->engine.get(), nullptr, nullptr) };
            LinkerPtr    linker{ wasmtime_linker_new(engine->engine.get()) };
            if (!store || !linker)
            {
                return Error{
                    ErrorCode::ExecutionDomainCreationFailed,
                    "Failed to create WASI command Store or Linker."
                };
            }

            auto defined = DefineFrontend(linker.get(), state);
            if (!defined)
            {
                return defined.GetError();
            }

            auto*               context = wasmtime_store_context(store.get());
            wasmtime_instance_t instance{};
            wasm_trap_t*        trap = nullptr;
            auto*               error = wasmtime_linker_instantiate(linker.get(), context, module->module.get(), &instance, &trap);
            if (state.exitCode)
            {
                if (error != nullptr)
                {
                    wasmtime_error_delete(error);
                }
                if (trap != nullptr)
                {
                    wasm_trap_delete(trap);
                }
                return *state.exitCode;
            }
            if (error != nullptr)
            {
                return Error{
                    ErrorCode::InstantiationFailed,
                    TakeWasmtimeError(error)
                };
            }
            if (trap != nullptr)
            {
                return Error{
                    ErrorCode::Trap,
                    TakeWasmtimeTrap(trap)
                };
            }

            ExternGuard start;
            start.valid = wasmtime_instance_export_get(context, &instance, "_start", 6, &start.item);
            if (!start.valid || start.item.kind != WASMTIME_EXTERN_FUNC)
            {
                return Error{
                    ErrorCode::ExportNotFound,
                    "WASI command entrypoint is unavailable."
                };
            }

            error = wasmtime_func_call(context, &start.item.of.func, nullptr, 0, nullptr, 0, &trap);
            if (state.exitCode)
            {
                if (error != nullptr)
                {
                    wasmtime_error_delete(error);
                }
                if (trap != nullptr)
                {
                    wasm_trap_delete(trap);
                }

                // proc_exit is represented by a trap at the Wasmtime C API
                // boundary. Once consumed, do not inspect or consume it again.
                return *state.exitCode;
            }
            if (error != nullptr)
            {
                return Error{
                    ErrorCode::CallFailed,
                    TakeWasmtimeError(error)
                };
            }
            if (trap != nullptr)
            {
                return Error{
                    ErrorCode::Trap,
                    TakeWasmtimeTrap(trap)
                };
            }

            return std::uint32_t{ 0 };
        }
    }
}

namespace nexus
{
    Result<std::uint32_t> ExecutionDomain::RunWasiCommand(const Module& module)
    {
        return RunWasiCommand(module, {});
    }

    Result<std::uint32_t> ExecutionDomain::RunWasiCommand(const Module& module, const WasiCommandOptions& options)
    {
        const auto domain = m_pState;
        const auto compiled = module.m_pState;
        if (!domain || !compiled)
        {
            return Error{
                ErrorCode::InvalidState,
                "ExecutionDomain or Module is in a moved-from state."
            };
        }

        if (compiled->engine.get() != domain->engine.get())
        {
            return Error{
                ErrorCode::RuntimeMismatch,
                "Module belongs to another Runtime."
            };
        }

        auto leaseResult = domain->executionState.Acquire(
            detail::StoreExecutionOperation::SynchronousExecution,
            "WASI command execution"
        );
        if (!leaseResult)
        {
            return leaseResult.GetError();
        }

        [[maybe_unused]] auto executionLease = std::move(leaseResult).Value();
        auto services = domain->services.CreateChild();
        if (!services)
        {
            return services.GetError();
        }

        try
        {
            return detail::RunCommand(domain->engine, compiled, std::move(services).Value(), options);
        }
        catch (const std::exception& exception)
        {
            return Error{
                ErrorCode::ServiceProviderFailed,
                exception.what()
            };
        }
        catch (...)
        {
            return Error{
                ErrorCode::ServiceProviderFailed,
                "WASI command setup failed."
            };
        }
    }
}
