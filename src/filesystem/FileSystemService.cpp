#include "filesystem/FileSystemSession.hpp"

#include <iterator>

namespace nexus
{
    ServiceId FileSystemService::Id()
    {
        return ServiceId{ "nexus.filesystem" };
    }

    FrontendId FileSystemService::WasiPreview1Frontend()
    {
        return { "wasi_snapshot_preview1", 1 };
    }

    ResourceId FileSystemService::Descriptors()
    {
        return ResourceId{ "nexus.filesystem.descriptors" };
    }

    std::vector<std::string> FileSystemService::Operations()
    {
        return std::vector<std::string>(std::begin(detail::FsOperationNames), std::end(detail::FsOperationNames));
    }

    Result<void> FileSystemService::Register(const ServiceScope& runtime)
    {
        auto result = runtime.RegisterService({ Id(), Version(), Operations() });
        if (!result)
        {
            return result.GetError();
        }

        return runtime.RegisterFrontend(Id(), WasiPreview1Frontend());
    }
}
