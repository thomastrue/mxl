// SPDX-FileCopyrightText: 2026 Contributors to the Media eXchange Layer project.
// SPDX-License-Identifier: Apache-2.0

#include "mxl-internal/FileIdentity.hpp"
#include <sys/stat.h>

namespace mxl::lib
{
    namespace
    {
        FileIdentity identityOf(struct stat const& info) noexcept
        {
            return FileIdentity{.device = static_cast<std::uint64_t>(info.st_dev), .inode = static_cast<std::uint64_t>(info.st_ino)};
        }
    }

    std::optional<FileIdentity> fileIdentityOf(int fd) noexcept
    {
        struct stat info{};
        if ((fd < 0) || (::fstat(fd, &info) != 0))
        {
            return std::nullopt;
        }
        return identityOf(info);
    }

    std::optional<FileIdentity> fileIdentityOf(std::filesystem::path const& path) noexcept
    {
        struct stat info{};
        if (::lstat(path.c_str(), &info) != 0)
        {
            return std::nullopt;
        }
        return identityOf(info);
    }
}
