#include <nexuswasm/ExecutionDomain.hpp>

#include <stdexcept>
#include <string>
#include <string_view>

#include "wasmtime/WasmtimeError.hpp"
#include "wasmtime/WasmtimeState.hpp"

namespace nexus
{
    namespace
    {
        constexpr std::size_t   MaxBody = 8192;
        constexpr std::size_t   MaxSignature = 18;
        constexpr std::size_t   MaxMemories = 8;
        constexpr std::size_t   MaxEngineModules = 256;
        constexpr std::uint64_t MaxTableIndex = 0x7fffffffu;

        constexpr std::string_view ResolverModule = "nexus.inline.v1";
        constexpr std::string_view ResolverName = "resolve";
        constexpr std::string_view FunctionTable = "__indirect_function_table";

        struct Extern final
        {
            wasmtime_extern_t value{};

            bool present = false;

            ~Extern()
            {
                if (present)
                {
                    wasmtime_extern_delete(&value);
                }
            }
        };

        std::string Key(std::string_view signature, std::string_view body)
        {
            std::string key{ signature };
            key.push_back('\0');
            key.append(body);

            return key;
        }

        const char* Type(char code)
        {
            switch (code)
            {
            case 'i':
                return "i32";
            case 'I':
                return "i64";
            case 'f':
                return "f32";
            case 'F':
                return "f64";
            default:
                return nullptr;
            }
        }

        wasm_valkind_t Kind(char code)
        {
            switch (code)
            {
            case 'i':
                return WASM_I32;
            case 'I':
                return WASM_I64;
            case 'f':
                return WASM_F32;
            case 'F':
                return WASM_F64;
            default:
                throw std::runtime_error("NEXUS_WASM invalid scalar kind");
            }
        }

        bool ValidSignature(std::string_view signature)
        {
            if (
                signature.size() < 2 ||
                signature.size() > MaxSignature ||
                signature[1] != ':' ||
                (signature[0] != 'v' && !Type(signature[0]))
            )
            {
                return false;
            }

            for (std::size_t i = 2; i < signature.size(); ++i)
            {
                if (!Type(signature[i]))
                {
                    return false;
                }
            }

            return true;
        }

        std::string MakeWat(const InlineWasmDefinition& definition)
        {
            std::string wat = "(module\n";
            for (std::size_t i = 0; i < definition.memories.size(); ++i)
            {
                const auto n = std::to_string(i);
                wat += "(import \"nexus.inline.memory\" \"m" + n + "\" (memory $m" + n + " 0))\n";
            }

            wat += "(func (export \"run\")";
            for (std::size_t i = 2; i < definition.signature.size(); ++i)
            {
                wat += std::string{ " (param " } + Type(definition.signature[i]) + ")";
            }

            if (definition.signature[0] != 'v')
            {
                wat += std::string{ " (result " } + Type(definition.signature[0]) + ")";
            }

            wat += "\n" + definition.body + "\n))";

            return wat;
        }

        // The WAT parser emits a valid binary encoding. Nevertheless restrict
        // the generated module to the intended shape before compiling it.
        // In particular a body cannot insert a start, data or table section.
        bool ReadU32(
            const wasm_byte_vec_t& binary,
            std::size_t&           offset,
            std::size_t            end,
            std::uint32_t&         result
        )
        {
            result = 0;
            for (unsigned shift = 0; shift < 35; shift += 7)
            {
                if (offset >= end)
                {
                    return false;
                }

                const auto byte = static_cast<std::uint8_t>(binary.data[offset++]);
                if (shift == 28 && (byte & 0xf0u) != 0)
                {
                    return false;
                }

                result |= static_cast<std::uint32_t>(byte & 0x7fu) << shift;

                if ((byte & 0x80u) == 0)
                {
                    return true;
                }
            }

            return false;
        }

        bool ValidSections(const wasm_byte_vec_t& binary, std::size_t memories)
        {
            if (binary.size < 8)
            {
                return false;
            }

            std::size_t cursor = 8;
            while (cursor < binary.size)
            {
                const auto    id = static_cast<std::uint8_t>(binary.data[cursor++]);
                std::uint32_t size = 0;
                if (!ReadU32(binary, cursor, binary.size, size) || size > binary.size - cursor)
                {
                    return false;
                }

                const auto end = cursor + size;
                if (id != 0 && id != 1 && id != 2 && id != 3 && id != 7 && id != 10)
                {
                    return false;
                }

                if (id == 2 || id == 3 || id == 7 || id == 10)
                {
                    std::uint32_t count = 0;
                    if (
                        !ReadU32(binary, cursor, end, count) ||
                        count != (id == 2 ? memories : 1)
                    )
                    {
                        return false;
                    }
                }

                cursor = end;
            }

            return true;
        }

        wasmtime_module_t* GetCompiled(
            detail::ExecutionDomainState& domain,
            detail::InlineWasmEntry&      entry
        )
        {
            auto& engine = *domain.engine;
            auto& stats = domain.inlineWasm->statistics;

            std::lock_guard<std::mutex> lock{ engine.inlineCacheMutex };

            auto found = engine.inlineModules.find(entry.wat);
            if (found != engine.inlineModules.end())
            {
                ++stats.compiledCacheHits;
                return found->second.get();
            }

            if (engine.inlineModules.size() >= MaxEngineModules)
            {
                throw std::runtime_error("NEXUS_WASM engine cache limit reached");
            }

            wasm_byte_vec_t bytes{};
            if (auto* error = wasmtime_wat2wasm(entry.wat.data(), entry.wat.size(), &bytes))
            {
                throw std::runtime_error(detail::TakeWasmtimeError(error));
            }

            std::unique_ptr<wasm_byte_vec_t, decltype(&wasm_byte_vec_delete)> bytesOwner{
                &bytes,
                &wasm_byte_vec_delete
            };

            if (!ValidSections(bytes, entry.memories.size()))
            {
                throw std::runtime_error("NEXUS_WASM unexpected auxiliary module sections");
            }

            wasmtime_module_t* raw = nullptr;
            if (auto* error = wasmtime_module_new(
                engine.engine.get(),
                reinterpret_cast<const std::uint8_t*>(bytes.data),
                bytes.size,
                &raw
            ))
            {
                throw std::runtime_error(detail::TakeWasmtimeError(error));
            }

            detail::ModulePtr compiled{ raw };
            if (!compiled)
            {
                throw std::runtime_error("NEXUS_WASM missing compiled module");
            }

            const auto metadata = detail::InspectModule(compiled.get());
            if (
                metadata.imports.size() != entry.memories.size() ||
                metadata.exports.size() != 1 ||
                metadata.exports[0].name != "run" ||
                metadata.exports[0].kind != WASM_EXTERN_FUNC
            )
            {
                throw std::runtime_error("NEXUS_WASM unexpected module interface");
            }

            detail::FunctionSignature expected;
            if (entry.signature[0] != 'v')
            {
                expected.results.push_back(Kind(entry.signature[0]));
            }

            for (std::size_t i = 2; i < entry.signature.size(); ++i)
            {
                expected.parameters.push_back(Kind(entry.signature[i]));
            }

            if (!detail::FunctionSignatureEqual(metadata.exports[0].functionSignature, expected))
            {
                throw std::runtime_error("NEXUS_WASM auxiliary signature mismatch");
            }

            for (std::size_t i = 0; i < metadata.imports.size(); ++i)
            {
                const auto& import = metadata.imports[i];
                if (
                    import.kind != WASM_EXTERN_MEMORY ||
                    import.module != "nexus.inline.memory" ||
                    import.name != "m" + std::to_string(i) ||
                    import.memoryType.shared ||
                    import.memoryType.is64 ||
                    import.memoryType.minimum != 0 ||
                    import.memoryType.maximum ||
                    import.memoryType.pageSizeLog2 != 16
                )
                {
                    throw std::runtime_error("NEXUS_WASM unexpected memory import");
                }
            }

            auto inserted = engine.inlineModules.emplace(entry.wat, std::move(compiled));
            ++stats.compilations;

            return inserted.first->second.get();
        }

        void Instantiate(
            detail::ExecutionDomainState& domain,
            wasmtime_context_t*           context,
            detail::InlineWasmEntry&      entry
        )
        {
            auto& stats = domain.inlineWasm->statistics;

            if (!entry.failure.empty())
            {
                throw std::runtime_error(entry.failure);
            }

            if (entry.function.store_id != 0)
            {
                ++stats.instanceCacheHits;
                return;
            }

            try
            {
                auto* module = GetCompiled(domain, entry);

                wasmtime_instance_t instance{};
                wasm_trap_t*        trap = nullptr;
                if (auto* error = wasmtime_instance_new(
                    context,
                    module,
                    entry.memories.data(),
                    entry.memories.size(),
                    &instance,
                    &trap
                ))
                {
                    throw std::runtime_error(detail::TakeWasmtimeError(error));
                }
                if (trap)
                {
                    throw std::runtime_error(detail::TakeWasmtimeTrap(trap));
                }

                Extern function;
                function.present = wasmtime_instance_export_get(context, &instance, "run", 3, &function.value);
                if (!function.present || function.value.kind != WASMTIME_EXTERN_FUNC)
                {
                    throw std::runtime_error("NEXUS_WASM auxiliary function missing");
                }

                entry.function = function.value.of.func;

                ++stats.instantiations;
            }
            catch (const std::exception& error)
            {
                entry.failure = error.what();
                throw;
            }
        }

        std::string ReadGuest(
            wasmtime_context_t*      context,
            const wasmtime_memory_t& memory,
            std::uint32_t            offset,
            std::uint32_t            size,
            std::size_t              max
        )
        {
            if (size == 0 || size > max)
            {
                throw std::runtime_error("NEXUS_WASM invalid input length");
            }

            const auto length = wasmtime_memory_data_size(context, &memory);
            if (offset > length || size > length - offset)
            {
                throw std::runtime_error("NEXUS_WASM guest memory range invalid");
            }

            const auto* data = wasmtime_memory_data(context, &memory);

            return std::string{ reinterpret_cast<const char*>(data + offset), size };
        }

        std::uint32_t Resolve(
            detail::ExecutionDomainState& domain,
            wasmtime_caller_t*            caller,
            const wasmtime_val_t*         args
        )
        {
            auto& state = *domain.inlineWasm;
            ++state.statistics.resolutions;

            auto* context = wasmtime_caller_context(caller);
            if (
                context != wasmtime_store_context(domain.store.get()) ||
                domain.executionState.IsAsyncActive()
            )
            {
                throw std::runtime_error("NEXUS_WASM requires synchronous resolution in its owning Store");
            }

            Extern memory;
            memory.present = wasmtime_caller_export_get(caller, "memory", 6, &memory.value);
            if (!memory.present || memory.value.kind != WASMTIME_EXTERN_MEMORY)
            {
                throw std::runtime_error("NEXUS_WASM requires exported wasm32 memory");
            }

            std::unique_ptr<wasm_memorytype_t, decltype(&wasm_memorytype_delete)> memoryType{
                wasmtime_memory_type(context, &memory.value.of.memory),
                &wasm_memorytype_delete
            };

            if (wasmtime_memorytype_is64(memoryType.get()) || wasmtime_memorytype_isshared(memoryType.get()))
            {
                throw std::runtime_error("NEXUS_WASM unsupported resolver memory type");
            }

            auto signature = ReadGuest(
                context,
                memory.value.of.memory,
                static_cast<std::uint32_t>(args[0].of.i32),
                static_cast<std::uint32_t>(args[1].of.i32),
                MaxSignature
            );
            auto body = ReadGuest(
                context,
                memory.value.of.memory,
                static_cast<std::uint32_t>(args[2].of.i32),
                static_cast<std::uint32_t>(args[3].of.i32),
                MaxBody
            );
            if (!ValidSignature(signature))
            {
                throw std::runtime_error("NEXUS_WASM invalid signature");
            }

            const auto found = state.definitions.find(Key(signature, body));
            if (found == state.definitions.end())
            {
                throw std::runtime_error("NEXUS_WASM definition not authorized");
            }

            auto& entry = found->second;

            Extern table;
            table.present = wasmtime_caller_export_get(caller, FunctionTable.data(), FunctionTable.size(), &table.value);
            if (
                !table.present ||
                table.value.kind != WASMTIME_EXTERN_TABLE
            )
            {
                throw std::runtime_error("NEXUS_WASM requires exported __indirect_function_table");
            }

            auto&      rawTable = table.value.of.table;
            const auto tableSize = wasmtime_table_size(context, &rawTable);

            // Slot zero is the clang wasm32 null function-pointer value.
            if (tableSize == 0 || tableSize > MaxTableIndex)
            {
                throw std::runtime_error("NEXUS_WASM incompatible function table size");
            }

            // A compiled/instantiated function is shared only inside this
            // Store. Check the caller's actual table slot before reusing it:
            // a separate instance can own a separate table at the same index.
            if (entry.function.store_id != 0)
            {
                auto* identity = wasmtime_func_to_raw(context, &entry.function);
                for (const auto& slot : entry.slots)
                {
                    const auto index = slot.index;

                    wasmtime_val_t value{};
                    if (!wasmtime_table_get(context, &rawTable, index, &value))
                    {
                        continue;
                    }

                    const bool matches = (
                        value.kind == WASMTIME_FUNCREF &&
                        value.of.funcref.store_id != 0 &&
                        wasmtime_func_to_raw(context, &value.of.funcref) == identity
                    );

                    wasmtime_val_unroot(&value);

                    if (matches)
                    {
                        ++state.statistics.tableCacheHits;
                        ++state.statistics.instanceCacheHits;

                        return index;
                    }
                }
            }

            if (state.statistics.tableInstallations >= state.limits.maxTableSlots)
            {
                throw std::runtime_error("NEXUS_WASM table slot quota exceeded");
            }

            auto reservation = domain.services.ReserveResource(InlineWasmResources::TableSlots());
            if (!reservation)
            {
                throw std::runtime_error(reservation.GetError().Message());
            }

            Instantiate(domain, context, entry);

            // Reserve metadata before growing the table so the insertion is
            // recorded even if allocation would otherwise fail afterwards.
            entry.slots.reserve(entry.slots.size() + 1);

            wasmtime_val_t value{};
            value.kind = WASMTIME_FUNCREF;
            value.of.funcref = entry.function;

            std::uint64_t index = 0;
            if (auto* error = wasmtime_table_grow(context, &rawTable, 1, &value, &index))
            {
                throw std::runtime_error(detail::TakeWasmtimeError(error));
            }

            entry.slots.push_back({
                static_cast<std::uint32_t>(index),
                std::move(reservation).Value()
            });

            ++state.statistics.tableInstallations;

            return static_cast<std::uint32_t>(index);
        }

        wasm_trap_t* ResolveCallback(
            void*                 env,
            wasmtime_caller_t*    caller,
            const wasmtime_val_t* args,
            std::size_t           nargs,
            wasmtime_val_t*       results,
            std::size_t           nresults
        )
        {
            try
            {
                if (nargs != 4 || nresults != 1)
                {
                    throw std::runtime_error("NEXUS_WASM resolver arity mismatch");
                }

                auto& domain = *static_cast<detail::ExecutionDomainState*>(env);

                results[0].kind = WASMTIME_I32;
                results[0].of.i32 = static_cast<std::int32_t>(Resolve(domain, caller, args));

                return nullptr;
            }
            catch (const std::exception& error)
            {
                const std::string_view message{ error.what() };
                return wasmtime_trap_new(message.data(), message.size());
            }
            catch (...)
            {
                constexpr std::string_view message = "NEXUS_WASM resolution failed";
                return wasmtime_trap_new(message.data(), message.size());
            }
        }

        Error Invalid(std::string message)
        {
            return Error{
                ErrorCode::InlineWasmInvalidDefinition,
                std::move(message)
            };
        }
    }

    Result<void> ExecutionDomain::EnableInlineWasm(InlineWasmLimits limits)
    {
        if (!m_pState)
        {
            return Error{
                ErrorCode::InvalidState,
                "ExecutionDomain is moved-from"
            };
        }

        auto lease = m_pState->executionState.Acquire(
            detail::StoreExecutionOperation::ExclusiveMutation,
            "enable inline Wasm"
        );
        if (!lease)
        {
            return lease.GetError();
        }

        if (m_pState->inlineWasm)
        {
            return Error{
                ErrorCode::InlineWasmAlreadyEnabled,
                "NEXUS_WASM is already enabled"
            };
        }

        if (
            limits.maxDefinitions == 0 ||
            limits.maxDefinitions > 256 ||
            limits.maxTableSlots == 0 ||
            limits.maxTableSlots > 4096
        )
        {
            return Invalid("NEXUS_WASM limits must be 1..256 definitions and 1..4096 slots");
        }

        auto state = std::make_unique<detail::InlineWasmState>();
        state->limits = limits;

        wasm_valtype_vec_t parameters;
        wasm_valtype_vec_new_uninitialized(&parameters, 4);
        for (std::size_t i = 0; i < 4; ++i)
        {
            parameters.data[i] = wasm_valtype_new_i32();
        }

        wasm_valtype_vec_t results;
        wasm_valtype_vec_new_uninitialized(&results, 1);

        results.data[0] = wasm_valtype_new_i32();

        std::unique_ptr<wasm_functype_t, decltype(&wasm_functype_delete)> type{
            wasm_functype_new(&parameters, &results),
            &wasm_functype_delete
        };
        if (auto* error = wasmtime_linker_define_func(
            m_pState->linker.get(),
            ResolverModule.data(),
            ResolverModule.size(),
            ResolverName.data(),
            ResolverName.size(),
            type.get(),
            &ResolveCallback,
            m_pState.get(),
            nullptr
        ))
        {
            return Error{
                ErrorCode::LinkerDefinitionFailed,
                detail::TakeWasmtimeError(error)
            };
        }

        m_pState->inlineWasm = std::move(state);

        return {};
    }

    Result<void> ExecutionDomain::DefineInlineWasm(InlineWasmDefinition definition)
    {
        if (!m_pState)
        {
            return Error{
                ErrorCode::InvalidState,
                "ExecutionDomain is moved-from"
            };
        }

        auto lease = m_pState->executionState.Acquire(
            detail::StoreExecutionOperation::ExclusiveMutation,
            "define inline Wasm"
        );
        if (!lease)
        {
            return lease.GetError();
        }

        if (!m_pState->inlineWasm)
        {
            return Error{
                ErrorCode::InlineWasmNotEnabled,
                "NEXUS_WASM is not enabled"
            };
        }

        if (
            !ValidSignature(definition.signature) ||
            definition.body.empty() ||
            definition.body.size() > MaxBody ||
            definition.memories.size() > MaxMemories
        )
        {
            return Invalid("NEXUS_WASM invalid signature, body size or memory count");
        }

        auto& state = *m_pState->inlineWasm;
        auto  key = Key(definition.signature, definition.body);
        if (state.definitions.find(key) != state.definitions.end())
        {
            return Error{
                ErrorCode::InlineWasmDuplicateDefinition,
                "NEXUS_WASM definition already exists"
            };
        }

        if (state.definitions.size() >= state.limits.maxDefinitions)
        {
            return Error{
                ErrorCode::ResourceLimitExceeded,
                "NEXUS_WASM definition quota exceeded"
            };
        }

        detail::InlineWasmEntry entry;
        entry.wat = MakeWat(definition);
        entry.signature = definition.signature;

        auto* context = wasmtime_store_context(m_pState->store.get());
        for (const auto& memory : definition.memories)
        {
            if (
                !memory.instance ||
                !memory.instance->m_pState ||
                memory.instance->m_pState->domain.lock().get() != m_pState.get()
            )
            {
                return Invalid("NEXUS_WASM memory must come from a live Instance in the owning Store");
            }

            Extern item;
            item.present = wasmtime_instance_export_get(
                context,
                &memory.instance->m_pState->instance,
                memory.exportName.data(),
                memory.exportName.size(),
                &item.value
            );
            if (!item.present || item.value.kind != WASMTIME_EXTERN_MEMORY)
            {
                return Invalid("NEXUS_WASM expected an ordinary memory export");
            }

            std::unique_ptr<wasm_memorytype_t, decltype(&wasm_memorytype_delete)> type{
                wasmtime_memory_type(context, &item.value.of.memory),
                &wasm_memorytype_delete
            };

            if (
                wasmtime_memorytype_is64(type.get()) ||
                wasmtime_memorytype_isshared(type.get()) ||
                wasmtime_memorytype_page_size(type.get()) != 65536
            )
            {
                return Invalid("NEXUS_WASM supports non-shared wasm32 memories with 64KiB pages");
            }

            entry.memories.push_back(item.value);
        }

        auto reservation = m_pState->services.ReserveResource(InlineWasmResources::Definitions());
        if (!reservation)
        {
            return reservation.GetError();
        }

        entry.reservation = std::move(reservation).Value();
        state.definitions.emplace(std::move(key), std::move(entry));

        return {};
    }

    Result<InlineWasmStatistics> ExecutionDomain::GetInlineWasmStatistics() const
    {
        if (!m_pState)
        {
            return Error{
                ErrorCode::InvalidState,
                "ExecutionDomain is moved-from"
            };
        }

        auto lease = m_pState->executionState.Acquire(
            detail::StoreExecutionOperation::ExclusiveMutation,
            "inspect inline Wasm statistics"
        );
        if (!lease)
        {
            return lease.GetError();
        }

        if (!m_pState->inlineWasm)
        {
            return Error{
                ErrorCode::InlineWasmNotEnabled,
                "NEXUS_WASM is not enabled"
            };
        }

        return m_pState->inlineWasm->statistics;
    }
}
