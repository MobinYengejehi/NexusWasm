#pragma once

#ifndef NEXUSWASM_WASI_MEMORY_HEADER
#define NEXUSWASM_WASI_MEMORY_HEADER

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include <nexuswasm/OutputService.hpp>

namespace nexus::detail
{
    // WASI Preview 1 errno values, independent of the host's errno.h.
    enum class WasiErrno : std::int32_t
    {
        Success = 0,
        TooBig = 1,
        BadFile = 8,
        Fault = 21,
        Invalid = 28,
        Io = 29,
        NotSupported = 58,
        Overflow = 61,
        IllegalSeek = 70,
        NotCapable = 76
    };

    inline constexpr std::uint32_t WasiMaxIovecs = 1024;
    inline constexpr std::size_t   WasiMaxWriteBytes = 1024 * 1024;

    class WasiMemory final
    {
    public:
        WasiMemory(std::uint8_t* data, const std::size_t size) noexcept:
            m_pData{ data },
            m_nSize{ size }
        {}

        [[nodiscard]]
        bool Contains(const std::uint64_t offset, const std::uint64_t length) const noexcept
        {
            return offset <= m_nSize && length <= m_nSize - offset && (length == 0 || m_pData != nullptr);
        }

        [[nodiscard]]
        bool ReadU32(const std::uint64_t offset, std::uint32_t& result) const noexcept
        {
            if (!Contains(offset, 4))
            {
                return false;
            }

            result = 0;
            for (std::size_t i = 0; i < 4; ++i)
            {
                result |= static_cast<std::uint32_t>(m_pData[static_cast<std::size_t>(offset) + i]) << (8 * i);
            }

            return true;
        }

        // The entire destination is checked before modifying any guest bytes.
        [[nodiscard]]
        bool WriteU32(const std::uint64_t offset, const std::uint32_t value) const noexcept
        {
            if (!Contains(offset, 4))
            {
                return false;
            }

            for (std::size_t i = 0; i < 4; ++i)
            {
                m_pData[static_cast<std::size_t>(offset) + i] = static_cast<std::uint8_t>(value >> (8 * i));
            }

            return true;
        }

        [[nodiscard]]
        bool WriteU64(const std::uint64_t offset, const std::uint64_t value) const noexcept
        {
            if (!Contains(offset, 8))
            {
                return false;
            }

            for (std::size_t i = 0; i < 8; ++i)
            {
                m_pData[static_cast<std::size_t>(offset) + i] = static_cast<std::uint8_t>(value >> (8 * i));
            }

            return true;
        }

        [[nodiscard]]
        bool WriteBytes(const std::uint64_t offset, const ServicePayload& bytes) const noexcept
        {
            if (!Contains(offset, bytes.size()))
            {
                return false;
            }

            if (!bytes.empty())
            {
                std::memcpy(m_pData + static_cast<std::size_t>(offset), bytes.data(), bytes.size());
            }

            return true;
        }

        [[nodiscard]]
        bool GetStringVectorSizes(
            const std::vector<std::string>& values,
            std::uint32_t&                  count,
            std::uint32_t&                  bufferBytes
        ) const noexcept
        {
            if (values.size() > WasiMaxIovecs)
            {
                return false;
            }

            std::uint64_t total = 0;
            for (const auto& value : values)
            {
                if (value.find('\0') != std::string::npos)
                {
                    return false;
                }

                if (total >= WasiMaxWriteBytes || value.size() > WasiMaxWriteBytes - total - 1)
                {
                    return false;
                }

                total += static_cast<std::uint64_t>(value.size()) + 1;
                if (total > (std::numeric_limits<std::uint32_t>::max)())
                {
                    return false;
                }
            }

            count = static_cast<std::uint32_t>(values.size());
            bufferBytes = static_cast<std::uint32_t>(total);

            return true;
        }

        [[nodiscard]]
        bool WriteStringVector(
            const std::uint32_t             pointersOffset,
            const std::uint32_t             bufferOffset,
            const std::vector<std::string>& values
        ) const noexcept
        {
            std::uint32_t count = 0;
            std::uint32_t bufferBytes = 0;
            if (!GetStringVectorSizes(values, count, bufferBytes))
            {
                return false;
            }

            const std::uint64_t pointerBytes = static_cast<std::uint64_t>(count) * 4;
            if (!Contains(pointersOffset, pointerBytes) || !Contains(bufferOffset, bufferBytes))
            {
                return false;
            }

            const std::uint64_t pointerEnd = static_cast<std::uint64_t>(pointersOffset) + pointerBytes;
            const std::uint64_t bufferEnd = static_cast<std::uint64_t>(bufferOffset) + bufferBytes;
            if (
                pointerBytes != 0 &&
                bufferBytes != 0 &&
                static_cast<std::uint64_t>(pointersOffset) < bufferEnd &&
                static_cast<std::uint64_t>(bufferOffset) < pointerEnd
            )
            {
                return false;
            }

            std::uint64_t current = bufferOffset;
            for (std::uint32_t i = 0; i < count; ++i)
            {
                if (
                    current > (std::numeric_limits<std::uint32_t>::max)() ||
                    !WriteU32(
                        static_cast<std::uint64_t>(pointersOffset) + static_cast<std::uint64_t>(i) * 4,
                        static_cast<std::uint32_t>(current)
                    )
                )
                {
                    return false;
                }

                const auto& value = values[i];
                if (!value.empty())
                {
                    std::memcpy(m_pData + static_cast<std::size_t>(current), value.data(), value.size());
                }

                m_pData[static_cast<std::size_t>(current) + value.size()] = 0;
                current += value.size() + 1;
            }

            return true;
        }

        [[nodiscard]]
        bool WriteFdstat(const std::uint32_t offset) const noexcept
        {
            if (!Contains(offset, 24))
            {
                return false;
            }

            // __wasi_fdstat_t: filetype at 0, flags at 2, rights at 8 and 16.
            // Character device, no flags, FD_WRITE only, no inheriting rights.
            auto* data = m_pData + offset;
            for (std::size_t i = 0; i < 24; ++i)
            {
                data[i] = 0;
            }

            data[0] = 2;
            data[8] = 0x40;

            return true;
        }

        [[nodiscard]]
        WasiErrno ReadIovecs(
            const std::uint32_t iovecs,
            const std::uint32_t count,
            const std::uint32_t nwritten,
            ServicePayload&     bytes
        ) const
        {
            bytes.clear();
            if (count > WasiMaxIovecs)
            {
                return WasiErrno::TooBig;
            }

            if (!Contains(nwritten, 4) || (count != 0 && !Contains(iovecs, static_cast<std::uint64_t>(count) * 8)))
            {
                return WasiErrno::Fault;
            }

            std::size_t total = 0;
            for (std::uint32_t i = 0; i < count; ++i)
            {
                const auto entry = static_cast<std::uint64_t>(iovecs) + static_cast<std::uint64_t>(i) * 8;

                std::uint32_t offset = 0;
                std::uint32_t length = 0;
                if (!ReadU32(entry, offset) || !ReadU32(entry + 4, length) || (length != 0 && !Contains(offset, length)))
                {
                    return WasiErrno::Fault;
                }

                if (length > WasiMaxWriteBytes - total)
                {
                    return WasiErrno::TooBig;
                }

                total += length;
            }

            bytes.reserve(total);
            for (std::uint32_t i = 0; i < count; ++i)
            {
                const auto entry = static_cast<std::uint64_t>(iovecs) + static_cast<std::uint64_t>(i) * 8;

                std::uint32_t offset = 0;
                std::uint32_t length = 0;
                if (!ReadU32(entry, offset) || !ReadU32(entry + 4, length))
                {
                    return WasiErrno::Fault;
                }

                if (length != 0)
                {
                    const auto* data = m_pData + offset;
                    bytes.insert(bytes.end(), data, data + length);
                }
            }

            return WasiErrno::Success;
        }

    private:
        std::uint8_t* m_pData;
        std::size_t   m_nSize;
    };
}

#endif
