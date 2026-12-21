// SPDX-FileCopyrightText: 2026 Contributors to the Media eXchange Layer project.
//
// SPDX-License-Identifier: Apache-2.0

#include <cstdint>
#include <array>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>
#include <unistd.h>
#include <uuid.h>
#include <catch2/catch_test_macros.hpp>
#include "mxl-internal/FlowManager.hpp"
#include "mxl-internal/PayloadBackend.hpp"
#include "mxl-internal/PayloadStorage.hpp"
#include "Exception.hpp"
#include "Region.hpp"

using namespace mxl::lib::fabrics::ofi;

TEST_CASE("ofi: Region constructors", "[ofi][Constructors]")
{
    auto hostLoc = Region::Location::host();
    REQUIRE(hostLoc.isHost());
    REQUIRE(hostLoc.id() == 0);
    REQUIRE(hostLoc.iface() == FI_HMEM_SYSTEM);
    REQUIRE(hostLoc.toString() == "host");

    auto cudaLoc = Region::Location::cuda(3);
    REQUIRE_FALSE(cudaLoc.isHost());
    REQUIRE(cudaLoc.id() == 3);
    REQUIRE(cudaLoc.iface() == FI_HMEM_CUDA);
    REQUIRE(cudaLoc.toString() == "cuda, id=3");
}

TEST_CASE("ofi: RegionGroup view and iovec conversion", "[ofi][RegionGroup]")
{
    std::uint64_t dummyGrainIndex = 0;
    std::uint16_t dummyValidSlices = 0;

    auto r1 = Region{0x1000, 64, &dummyGrainIndex, &dummyValidSlices, Region::Location::host()};
    auto r2 = Region{0x2000, 128, &dummyGrainIndex, &dummyValidSlices, Region::Location::host()};
    auto group = RegionGroup({r1, r2});
    REQUIRE(group.size() == 2);

    auto const* iovecs = group.asIovec();
    REQUIRE(iovecs[0].iov_base == reinterpret_cast<void*>(0x1000));
    REQUIRE(iovecs[0].iov_len == 64);

    REQUIRE(iovecs[1].iov_base == reinterpret_cast<void*>(0x2000));
    REQUIRE(iovecs[1].iov_len == 128);
}

namespace
{
    /** A domain directory of its own, removed with whatever it holds when the test ends. */
    class TemporaryDomain
    {
    public:
        TemporaryDomain()
            : _path{std::filesystem::temp_directory_path() / ("mxl_fabrics_ofi_test_" + std::to_string(::getpid()))}
        {
            std::filesystem::remove_all(_path);
            std::filesystem::create_directory(_path);
        }

        ~TemporaryDomain()
        {
            auto error = std::error_code{};
            std::filesystem::remove_all(_path, error);
        }

        TemporaryDomain(TemporaryDomain const&) = delete;
        TemporaryDomain(TemporaryDomain&&) = delete;
        TemporaryDomain& operator=(TemporaryDomain const&) = delete;
        TemporaryDomain& operator=(TemporaryDomain&&) = delete;

        [[nodiscard]]
        std::filesystem::path const& path() const noexcept
        {
            return _path;
        }

    private:
        std::filesystem::path _path;
    };
}

TEST_CASE("ofi: Regions of a flow whose payload is held by a backend", "[ofi][MxlRegions]")
{
    // A flow whose payload a backend holds has only the grain headers in its grain files, which the regions cannot cover.
    auto const domain = TemporaryDomain{};
    auto loader = mxl::lib::PayloadBackendLoader{std::vector{std::filesystem::path{MXL_TEST_PAYLOAD_BACKEND_DIR}}};
    auto manager = mxl::lib::FlowManager{domain.path(), loader};
    auto const sliceSizes = std::array<std::uint32_t, MXL_MAX_PLANES_PER_GRAIN>{1024U, 0U, 0U, 0U};
    auto const [created, flowData] = manager.createOrOpenDiscreteFlowWithStorage(uuids::uuid_system_generator{}(),
        "{}",
        MXL_DATA_FORMAT_VIDEO,
        4U,
        mxlRational{50, 1},
        1024U,
        1U,
        sliceSizes,
        1U,
        1U,
        mxl::lib::PayloadStorageSpec{"test-file", ""});
    REQUIRE(created);
    REQUIRE(flowData != nullptr);

    try
    {
        (void)mxlFabricsRegionsFromFlow(*flowData);
        FAIL("The regions of a backend flow were made.");
    }
    catch (Exception const& e)
    {
        REQUIRE(e.status() == MXL_ERR_UNSUPPORTED_OPERATION);
    }
}
