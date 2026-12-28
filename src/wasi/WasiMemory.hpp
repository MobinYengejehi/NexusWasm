#pragma once

#ifndef NEXUSWASM_WASI_MEMORY_HEADER
#define NEXUSWASM_WASI_MEMORY_HEADER

#include <algorithm>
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
        Exists = 20,
        Fault = 21,
        FileTooBig = 22,
        Invalid = 28,
        Io = 29,
        IsDirectory = 31,
        TooManyFiles = 33,
        NotFound = 44,
        NoSpace = 51,
        NotDirectory = 54,
        NotEmpty = 55,
        NotSupported = 58,
        Overflow = 61,
        Pipe = 70,
        CrossDevice = 75,
        NotCapable = 76
    };

    inline constexpr std::uint32_t WasiMaxIovecs = 1024;
    inline constexpr std::size_t   WasiMaxTransferBytes = 1024 * 1024;
    inline constexpr std::size_t   WasiMaxWriteBytes = WasiMaxTransferBytes;

    struct WasiIovec final
    {
        std::uint32_t offset = 0;
        std::uint32_t length = 0;
    };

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
        bool ReadString(
            const std::uint32_t offset,
            const std::uint32_t length,
            std::string&        value
        ) const
        {
            if (!Contains(offset, length))
            {
                return false;
            }

            value.clear();

            if (length != 0)
            {
                value.assign(reinterpret_cast<const char*>(m_pData + offset), length);
            }

            return true;
        }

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
        bool WriteFdstat(const std::uint32_t offset, const bool readable = false) const noexcept
        {
            if (!Contains(offset, 24))
            {
                return false;
            }

            // __wasi_fdstat_t: filetype at 0, flags at 2, rights at 8 and 16.
            // Character device, no flags, one direction-specific right, no inheriting rights.
            auto* data = m_pData + offset;
            for (std::size_t i = 0; i < 24; ++i)
            {
                data[i] = 0;
            }

            data[0] = 2;
            data[8] = readable ? 0x02 : 0x40; // FD_READ or FD_WRITE

            return true;
        }

        // Snapshot and validate every destination iovec before dispatching to a
        // host provider. This prevents invalid guest memory from consuming a
        // service call and prevents provider data from reaching unchecked memory.
        [[nodiscard]]
        WasiErrno GetWritableIovecs(
            const std::uint32_t     iovecs,
            const std::uint32_t     count,
            const std::uint32_t     nread,
            std::vector<WasiIovec>& entries,
            std::uint32_t&          capacity
        ) const
        {
            entries.clear();
            capacity = 0;

            if (count > WasiMaxIovecs)
            {
                return WasiErrno::TooBig;
            }

            if (!Contains(nread, 4) || (count != 0 && !Contains(iovecs, static_cast<std::uint64_t>(count) * 8)))
            {
                return WasiErrno::Fault;
            }

            std::vector<WasiIovec> validated;
            validated.reserve(count);

            std::uint64_t total = 0;

            for (std::uint32_t i = 0; i < count; ++i)
            {
                const auto entry = static_cast<std::uint64_t>(iovecs) + static_cast<std::uint64_t>(i) * 8;
                WasiIovec  item{};
                if (!ReadU32(entry, item.offset) || !ReadU32(entry + 4, item.length))
                {
                    return WasiErrno::Fault;
                }

                if (item.length != 0 && !Contains(item.offset, item.length))
                {
                    return WasiErrno::Fault;
                }

                if (item.length > WasiMaxTransferBytes - total)
                {
                    return WasiErrno::TooBig;
                }

                total += item.length;
                validated.push_back(item);
            }

            entries = std::move(validated);
            capacity = static_cast<std::uint32_t>(total);

            return WasiErrno::Success;
        }

        // Scatter an owned host payload into the previously validated guest
        // buffers. All ranges are rechecked before the first guest byte changes.
        [[nodiscard]]
        bool WriteIovecs(
            const std::vector<WasiIovec>& entries,
            const std::uint32_t           nread,
            const ServicePayload&         bytes
        ) const noexcept
        {
            if (entries.size() > WasiMaxIovecs || !Contains(nread, 4) || bytes.size() > WasiMaxTransferBytes)
            {
                return false;
            }

            std::uint64_t totalCapacity = 0;
            for (const auto& entry : entries)
            {
                if (entry.length != 0 && !Contains(entry.offset, entry.length))
                {
                    return false;
                }

                if (entry.length > WasiMaxTransferBytes - totalCapacity)
                {
                    return false;
                }

                totalCapacity += entry.length;
            }

            if (bytes.size() > totalCapacity)
            {
                return false;
            }

            std::size_t copied = 0;
            for (const auto& entry : entries)
            {
                if (copied == bytes.size())
                {
                    break;
                }

                const auto remaining = bytes.size() - copied;
                const auto count = (std::min)(static_cast<std::size_t>(entry.length), remaining);
                if (count != 0)
                {
                    std::memcpy(m_pData + static_cast<std::size_t>(entry.offset), bytes.data() + copied, count);
                    copied += count;
                }
            }

            return copied == bytes.size() && WriteU32(nread, static_cast<std::uint32_t>(bytes.size()));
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
