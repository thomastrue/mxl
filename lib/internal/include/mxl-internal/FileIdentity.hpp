// SPDX-FileCopyrightText: 2026 Contributors to the Media eXchange Layer project.
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <mxl/platform.h>

namespace mxl::lib
{
    /**
     * Identifies a file by its device and inode, which a rename keeps and which a file created again with the same
     * name does not have. A flow's data file identifies one instance of the flow: a flow deleted and created again
     * with the same ID has another.
     */
    struct FileIdentity
    {
        std::uint64_t device{0}; ///< The device that holds the file.
        std::uint64_t inode{0};  ///< The file's inode on that device.

        [[nodiscard]]
        friend constexpr bool operator==(FileIdentity const&, FileIdentity const&) noexcept = default;
    };

    /**
     * \param[in] fd An open file.
     * \return The identity of the file, or nothing if it cannot be read.
     */
    MXL_EXPORT
    std::optional<FileIdentity> fileIdentityOf(int fd) noexcept;

    /**
     * \param[in] path A file. A symbolic link is not followed.
     * \return The identity of the file, or nothing if it cannot be read.
     */
    MXL_EXPORT
    std::optional<FileIdentity> fileIdentityOf(std::filesystem::path const& path) noexcept;
}
