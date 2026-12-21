// SPDX-FileCopyrightText: 2025 Contributors to the Media eXchange Layer project.
// SPDX-License-Identifier: Apache-2.0

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <regex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <sys/mman.h>
#include <sys/stat.h>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <mxl/flow.h>
#include <mxl/mxl.h>
#include <mxl/time.h>
#include "../internal/tests/payload_backends/TestMemfdStorage.hpp"
#include "Utils.hpp"

namespace
{
    /**
     * A test case for one discrete flow definition, with the plane count its storage layout must report.
     */
    struct DiscreteFlowCase
    {
        char const* flowDefFile;  ///< Path of the flow definition, relative to the test working directory.
        char const* flowId;       ///< The id found in the flow definition.
        std::uint32_t planeCount; ///< The expected number of planes.
    };

    /**
     * Holds a writer instance, a separate reader instance, and a writer and reader for one flow.
     * Releases everything on destruction.
     */
    class FlowPair
    {
    public:
        /**
         * Create the instances, the writer and the reader.
         * \param[in] domain The MXL domain.
         * \param[in] flowDefFile Path of the flow definition to create.
         * \param[in] flowId The id found in the flow definition.
         * \param[in] writerOptions Options passed to mxlCreateFlowWriter().
         * \param[in] readerOptions Options passed to mxlCreateFlowReader().
         */
        FlowPair(std::filesystem::path const& domain, char const* flowDefFile, char const* flowId, char const* writerOptions = "",
            char const* readerOptions = "")
            : _writerInstance{mxlCreateInstance(domain.string().c_str(), "")}
            , _readerInstance{mxlCreateInstance(domain.string().c_str(), "")}
            , _writer{nullptr}
            , _reader{nullptr}
            , _configInfo{}
        {
            REQUIRE(_writerInstance != nullptr);
            REQUIRE(_readerInstance != nullptr);

            auto const flowDef = mxl::tests::readFile(flowDefFile);
            REQUIRE(mxlCreateFlowWriter(_writerInstance, flowDef.c_str(), writerOptions, &_writer, &_configInfo, nullptr) == MXL_STATUS_OK);
            REQUIRE(mxlCreateFlowReader(_readerInstance, flowId, readerOptions, &_reader) == MXL_STATUS_OK);
        }

        /** Release the reader, the writer and both instances. */
        ~FlowPair()
        {
            mxlReleaseFlowReader(_readerInstance, _reader);
            mxlReleaseFlowWriter(_writerInstance, _writer);
            mxlDestroyInstance(_readerInstance);
            mxlDestroyInstance(_writerInstance);
        }

        FlowPair(FlowPair const&) = delete;
        FlowPair(FlowPair&&) = delete;
        FlowPair& operator=(FlowPair const&) = delete;
        FlowPair& operator=(FlowPair&&) = delete;

        /** \return The flow writer. */
        [[nodiscard]]
        mxlFlowWriter writer() const noexcept
        {
            return _writer;
        }

        /** \return The flow reader. */
        [[nodiscard]]
        mxlFlowReader reader() const noexcept
        {
            return _reader;
        }

        /** \return The configuration returned when the writer was created. */
        [[nodiscard]]
        mxlFlowConfigInfo const& configInfo() const noexcept
        {
            return _configInfo;
        }

    private:
        mxlInstance _writerInstance;   ///< Instance owning the writer.
        mxlInstance _readerInstance;   ///< Instance owning the reader.
        mxlFlowWriter _writer;         ///< The flow writer.
        mxlFlowReader _reader;         ///< The flow reader.
        mxlFlowConfigInfo _configInfo; ///< Configuration of the created flow.
    };

    /**
     * \return The discrete flow cases covered by the tests: progressive v210, v210 with key, and data.
     */
    auto discreteFlowCases()
    {
        return Catch::Generators::values<DiscreteFlowCase>({
            {.flowDefFile = "data/v210_flow.json",  .flowId = "5fbec3b1-1b0f-417d-9059-8b94a47197ed", .planeCount = 1U},
            {.flowDefFile = "data/v210a_flow.json", .flowId = "5fbec3b1-1b0f-417d-9059-8b94a47197ed", .planeCount = 2U},
            {.flowDefFile = "data/data_flow.json",  .flowId = "db3bd465-2772-484f-8fac-830b0471258b", .planeCount = 1U},
        });
    }

    /**
     * Check that two host slot descriptions are equal, field by field.
     * \param[in] lhs The first description.
     * \param[in] rhs The second description.
     */
    void requireSameHostSlot(mxlGrainStorage const& lhs, mxlGrainStorage const& rhs)
    {
        REQUIRE(lhs.version == rhs.version);
        REQUIRE(lhs.size == rhs.size);
        REQUIRE(lhs.slot == rhs.slot);
        REQUIRE(lhs.host.pointer == rhs.host.pointer);
    }
}

TEST_CASE_PERSISTENT_FIXTURE(mxl::tests::mxlDomainFixture, "Grain storage : Layout describes host storage", "[mxl flows][grain storage]")
{
    auto const flowCase = GENERATE(discreteFlowCases());
    CAPTURE(flowCase.flowDefFile);
    auto const flows = FlowPair{domain, flowCase.flowDefFile, flowCase.flowId};

    auto writerLayout = mxl::tests::sizedStorageLayout();
    REQUIRE(mxlFlowWriterGetStorageLayout(flows.writer(), &writerLayout) == MXL_STATUS_OK);
    auto readerLayout = mxl::tests::sizedStorageLayout();
    REQUIRE(mxlFlowReaderGetStorageLayout(flows.reader(), &readerLayout) == MXL_STATUS_OK);

    // Both sides see the same layout.
    REQUIRE(std::memcmp(&writerLayout, &readerLayout, sizeof(mxlGrainStorageLayout)) == 0);

    auto const& discrete = flows.configInfo().discrete;
    REQUIRE(writerLayout.version == 1U);
    REQUIRE(writerLayout.size == sizeof(mxlGrainStorageLayout));
    REQUIRE(std::string_view{writerLayout.storageType} == MXL_PAYLOAD_STORAGE_HOST_POINTER);
    // The name is followed by zeros, so that layouts can be compared byte by byte.
    for (auto i = sizeof(MXL_PAYLOAD_STORAGE_HOST_POINTER); i < sizeof(writerLayout.storageType); ++i)
    {
        REQUIRE(writerLayout.storageType[i] == '\0');
    }
    REQUIRE(writerLayout.slotCount == discrete.grainCount);
    REQUIRE(writerLayout.planeCount == flowCase.planeCount);

    // Planes follow each other and together cover the whole grain payload.
    auto grainInfo = mxlGrainInfo{};
    REQUIRE(mxlFlowWriterGetGrainInfo(flows.writer(), 0U, &grainInfo) == MXL_STATUS_OK);

    auto expectedOffset = std::uint64_t{0};
    for (auto plane = std::uint32_t{0}; plane < writerLayout.planeCount; ++plane)
    {
        CAPTURE(plane);
        REQUIRE(writerLayout.planes[plane].offset == expectedOffset);
        REQUIRE(writerLayout.planes[plane].pitch == discrete.sliceSizes[plane]);
        REQUIRE(writerLayout.planes[plane].reserved == 0U);
        REQUIRE(writerLayout.planes[plane].size == (std::uint64_t{discrete.sliceSizes[plane]} * grainInfo.totalSlices));
        expectedOffset += writerLayout.planes[plane].size;
    }
    REQUIRE(expectedOffset == grainInfo.grainSize);
}

TEST_CASE_PERSISTENT_FIXTURE(mxl::tests::mxlDomainFixture, "Grain storage : Mapped slots match the pointer based API", "[mxl flows][grain storage]")
{
    auto const flowCase = GENERATE(discreteFlowCases());
    CAPTURE(flowCase.flowDefFile);
    auto const flows = FlowPair{domain, flowCase.flowDefFile, flowCase.flowId};

    auto layout = mxl::tests::sizedStorageLayout();
    REQUIRE(mxlFlowWriterGetStorageLayout(flows.writer(), &layout) == MXL_STATUS_OK);

    // The writer maps all slots up front. Each entry describes the slot with the same index.
    auto writerSlots = mxl::tests::sizedSlots(layout.slotCount);
    REQUIRE(mxlFlowWriterMapSlots(flows.writer(), layout.slotCount, writerSlots.data()) == MXL_STATUS_OK);
    for (auto i = std::uint32_t{0}; i < layout.slotCount; ++i)
    {
        CAPTURE(i);
        REQUIRE(writerSlots[i].version == 1U);
        REQUIRE(writerSlots[i].size == sizeof(mxlGrainStorage));
        REQUIRE(writerSlots[i].slot == i);
        REQUIRE(writerSlots[i].host.pointer != nullptr);
    }

    auto const rate = flows.configInfo().common.grainRate;
    auto const index = mxlGetCurrentIndex(&rate);
    REQUIRE(index != MXL_UNDEFINED_INDEX);

    // The pointer based API returns the address of the slot that mxlFlowWriterOpenGrainSlot() reports.
    auto grainInfo = mxlGrainInfo{};
    std::uint8_t* writerPayload = nullptr;
    REQUIRE(mxlFlowWriterOpenGrain(flows.writer(), index, &grainInfo, &writerPayload) == MXL_STATUS_OK);

    auto writerSlot = std::uint32_t{0};
    REQUIRE(mxlFlowWriterOpenGrainSlot(flows.writer(), index, &grainInfo, &writerSlot) == MXL_STATUS_OK);
    REQUIRE(writerSlot == (index % layout.slotCount));
    REQUIRE(writerSlots[writerSlot].host.pointer == writerPayload);

    // Mark the first and last byte of each plane through the mapped slot, then commit.
    auto* const writerBase = static_cast<std::uint8_t*>(writerSlots[writerSlot].host.pointer);
    for (auto plane = std::uint32_t{0}; plane < layout.planeCount; ++plane)
    {
        writerBase[layout.planes[plane].offset] = static_cast<std::uint8_t>(0xA0U + plane);
        writerBase[layout.planes[plane].offset + layout.planes[plane].size - 1U] = static_cast<std::uint8_t>(0xB0U + plane);
    }
    grainInfo.validSlices = grainInfo.totalSlices;
    REQUIRE(mxlFlowWriterCommitGrain(flows.writer(), &grainInfo) == MXL_STATUS_OK);

    // The reader maps all slots before reading. Mapping again returns the same descriptions.
    auto readerSlots = mxl::tests::sizedSlots(layout.slotCount);
    REQUIRE(mxlFlowReaderMapSlots(flows.reader(), layout.slotCount, readerSlots.data()) == MXL_STATUS_OK);
    auto readerSlotsAgain = mxl::tests::sizedSlots(layout.slotCount);
    REQUIRE(mxlFlowReaderMapSlots(flows.reader(), layout.slotCount, readerSlotsAgain.data()) == MXL_STATUS_OK);
    for (auto i = std::uint32_t{0}; i < layout.slotCount; ++i)
    {
        CAPTURE(i);
        requireSameHostSlot(readerSlots[i], readerSlotsAgain[i]);
    }

    // The reader finds the grain in the slot that the writer used, at the address the pointer based API returns.
    auto readInfo = mxlGrainInfo{};
    std::uint8_t* readerPayload = nullptr;
    REQUIRE(mxlFlowReaderGetGrain(flows.reader(), index, 0U, &readInfo, &readerPayload) == MXL_STATUS_OK);

    auto readerSlot = std::uint32_t{0};
    REQUIRE(mxlFlowReaderGetGrainSlot(flows.reader(), index, MXL_GRAIN_VALID_SLICES_ALL, 0U, &readInfo, &readerSlot) == MXL_STATUS_OK);
    REQUIRE(readInfo.index == index);
    REQUIRE(readerSlot == writerSlot);
    REQUIRE(readerSlots[readerSlot].host.pointer == readerPayload);

    auto const* const readerBase = static_cast<std::uint8_t const*>(readerSlots[readerSlot].host.pointer);
    for (auto plane = std::uint32_t{0}; plane < layout.planeCount; ++plane)
    {
        CAPTURE(plane);
        REQUIRE(readerBase[layout.planes[plane].offset] == static_cast<std::uint8_t>(0xA0U + plane));
        REQUIRE(readerBase[layout.planes[plane].offset + layout.planes[plane].size - 1U] == static_cast<std::uint8_t>(0xB0U + plane));
    }
}

TEST_CASE_PERSISTENT_FIXTURE(mxl::tests::mxlDomainFixture, "Grain storage : Invalid arguments", "[mxl flows][grain storage]")
{
    auto const flows = FlowPair{domain, "data/v210_flow.json", "5fbec3b1-1b0f-417d-9059-8b94a47197ed"};

    auto layout = mxl::tests::sizedStorageLayout();
    REQUIRE(mxlFlowReaderGetStorageLayout(flows.reader(), &layout) == MXL_STATUS_OK);

    // One entry more than the flow has slots, so that both too small and too large counts can be passed.
    auto slots = mxl::tests::sizedSlots(layout.slotCount + 1U);
    auto grainInfo = mxlGrainInfo{};
    auto slot = std::uint32_t{0};

    // The slot count must match the layout.
    REQUIRE(mxlFlowReaderMapSlots(flows.reader(), layout.slotCount - 1U, slots.data()) == MXL_ERR_INVALID_ARG);
    REQUIRE(mxlFlowReaderMapSlots(flows.reader(), layout.slotCount + 1U, slots.data()) == MXL_ERR_INVALID_ARG);
    REQUIRE(mxlFlowWriterMapSlots(flows.writer(), layout.slotCount - 1U, slots.data()) == MXL_ERR_INVALID_ARG);
    REQUIRE(mxlFlowWriterMapSlots(flows.writer(), layout.slotCount + 1U, slots.data()) == MXL_ERR_INVALID_ARG);

    // Null output arguments.
    REQUIRE(mxlFlowReaderGetStorageLayout(flows.reader(), nullptr) == MXL_ERR_INVALID_ARG);
    REQUIRE(mxlFlowWriterGetStorageLayout(flows.writer(), nullptr) == MXL_ERR_INVALID_ARG);
    REQUIRE(mxlFlowReaderMapSlots(flows.reader(), layout.slotCount, nullptr) == MXL_ERR_INVALID_ARG);
    REQUIRE(mxlFlowWriterMapSlots(flows.writer(), layout.slotCount, nullptr) == MXL_ERR_INVALID_ARG);
    REQUIRE(mxlFlowReaderGetGrainSlot(flows.reader(), 0U, MXL_GRAIN_VALID_SLICES_ALL, 0U, nullptr, &slot) == MXL_ERR_INVALID_ARG);
    REQUIRE(mxlFlowReaderGetGrainSlot(flows.reader(), 0U, MXL_GRAIN_VALID_SLICES_ALL, 0U, &grainInfo, nullptr) == MXL_ERR_INVALID_ARG);
    REQUIRE(mxlFlowWriterOpenGrainSlot(flows.writer(), 0U, nullptr, &slot) == MXL_ERR_INVALID_ARG);
    REQUIRE(mxlFlowWriterOpenGrainSlot(flows.writer(), 0U, &grainInfo, nullptr) == MXL_ERR_INVALID_ARG);

    // Null handles.
    REQUIRE(mxlFlowReaderGetStorageLayout(nullptr, &layout) == MXL_ERR_INVALID_FLOW_READER);
    REQUIRE(mxlFlowWriterGetStorageLayout(nullptr, &layout) == MXL_ERR_INVALID_FLOW_WRITER);
    REQUIRE(mxlFlowReaderMapSlots(nullptr, layout.slotCount, slots.data()) == MXL_ERR_INVALID_FLOW_READER);
    REQUIRE(mxlFlowWriterMapSlots(nullptr, layout.slotCount, slots.data()) == MXL_ERR_INVALID_FLOW_WRITER);
    REQUIRE(mxlFlowReaderGetGrainSlot(nullptr, 0U, MXL_GRAIN_VALID_SLICES_ALL, 0U, &grainInfo, &slot) == MXL_ERR_INVALID_FLOW_READER);
    REQUIRE(mxlFlowWriterOpenGrainSlot(nullptr, 0U, &grainInfo, &slot) == MXL_ERR_INVALID_FLOW_WRITER);

    // A zero timeout returns without waiting for a grain that is not written yet.
    auto const rate = flows.configInfo().common.grainRate;
    auto const futureIndex = mxlGetCurrentIndex(&rate) + 10U;
    REQUIRE(
        mxlFlowReaderGetGrainSlot(flows.reader(), futureIndex, MXL_GRAIN_VALID_SLICES_ALL, 0U, &grainInfo, &slot) == MXL_ERR_OUT_OF_RANGE_TOO_EARLY);
}

namespace
{
    /** Bytes of the structures that a caller of a later version of the header would know, past this library's. */
    constexpr auto LATER_FIELDS_SIZE = std::size_t{64};
    /** Bytes after the caller's structures, which the library must not write. */
    constexpr auto GUARD_SIZE = std::size_t{64};
    /** The value of the bytes of a caller's buffer before the library writes it. */
    constexpr auto FILL = std::byte{0xA5};

    /** Set the size of a mxlGrainStorageLayout or mxlGrainStorage at the start of bytes, of whatever version it is. */
    void setSize(std::byte* structure, std::size_t size)
    {
        auto const value = static_cast<std::uint32_t>(size);
        std::memcpy(structure + offsetof(mxlGrainStorage, size), &value, sizeof(value));
    }

    /** Whether count bytes from bytes all have the given value. */
    bool allBytesAre(std::byte const* bytes, std::size_t count, std::byte value)
    {
        return std::all_of(bytes, bytes + count, [value](std::byte b) { return b == value; });
    }

    /** The layout and slots of a reader or writer, read with sizes this library knows. */
    template<typename Handle>
    std::pair<mxlGrainStorageLayout, std::vector<mxlGrainStorage>> knownSizes(Handle handle,
        mxlStatus (*getStorageLayout)(Handle, mxlGrainStorageLayout*), mxlStatus (*mapSlots)(Handle, std::uint32_t, mxlGrainStorage*))
    {
        auto layout = mxl::tests::sizedStorageLayout();
        REQUIRE(getStorageLayout(handle, &layout) == MXL_STATUS_OK);
        REQUIRE(layout.version == 1U);
        REQUIRE(layout.size == sizeof(mxlGrainStorageLayout));
        auto slots = mxl::tests::sizedSlots(layout.slotCount);
        REQUIRE(mapSlots(handle, layout.slotCount, slots.data()) == MXL_STATUS_OK);
        return {layout, std::move(slots)};
    }

    /** Check that mxlFlow*GetStorageLayout() and mxlFlow*MapSlots() refuse the sizes they cannot fill. */
    template<typename Handle>
    void checkRefusedSizes(Handle handle, mxlGrainStorageLayout const& layout, mxlStatus (*getStorageLayout)(Handle, mxlGrainStorageLayout*),
        mxlStatus (*mapSlots)(Handle, std::uint32_t, mxlGrainStorage*))
    {
        // A size smaller than version 1 of the structures is refused, a size of zero included.
        for (auto const size : {std::size_t{0}, sizeof(mxlGrainStorageLayout) - 1U})
        {
            CAPTURE(size);
            auto smaller = mxl::tests::sizedStorageLayout();
            smaller.size = static_cast<std::uint32_t>(size);
            REQUIRE(getStorageLayout(handle, &smaller) == MXL_ERR_INVALID_ARG);
        }
        for (auto const size : {std::size_t{0}, sizeof(mxlGrainStorage) - 8U})
        {
            CAPTURE(size);
            auto smaller = mxl::tests::sizedSlots(layout.slotCount);
            for (auto& slot : smaller)
            {
                slot.size = static_cast<std::uint32_t>(size);
            }
            REQUIRE(mapSlots(handle, layout.slotCount, smaller.data()) == MXL_ERR_INVALID_ARG);
        }

        // The entries of the array must all have the same size, a multiple of the structure's alignment.
        auto mixed = mxl::tests::sizedSlots(layout.slotCount);
        mixed.back().size += 8U;
        REQUIRE(mapSlots(handle, layout.slotCount, mixed.data()) == MXL_ERR_INVALID_ARG);
        auto unaligned = mxl::tests::sizedSlots(layout.slotCount + 1U);
        unaligned.front().size += 4U;
        REQUIRE(mapSlots(handle, layout.slotCount, unaligned.data()) == MXL_ERR_INVALID_ARG);
    }

    /** Check that mxlFlow*GetStorageLayout() fills a layout larger than this library's. */
    template<typename Handle>
    void checkLargerLayout(Handle handle, mxlGrainStorageLayout const& layout, mxlStatus (*getStorageLayout)(Handle, mxlGrainStorageLayout*))
    {
        // A caller that knows a later, larger version of the layout gets this library's fields, with the version it
        // fills and the caller's size, then zeros up to the caller's size. Nothing after it is written.
        auto const largerLayoutSize = sizeof(mxlGrainStorageLayout) + LATER_FIELDS_SIZE;
        auto layoutBuffer = std::vector<std::byte>(largerLayoutSize + GUARD_SIZE, FILL);
        setSize(layoutBuffer.data(), largerLayoutSize);
        auto* const largerLayoutCaller = reinterpret_cast<mxlGrainStorageLayout*>(layoutBuffer.data());
        REQUIRE(getStorageLayout(handle, largerLayoutCaller) == MXL_STATUS_OK);
        auto largerLayout = mxlGrainStorageLayout{};
        std::memcpy(&largerLayout, layoutBuffer.data(), sizeof(largerLayout));
        REQUIRE(largerLayout.version == 1U);
        REQUIRE(largerLayout.size == largerLayoutSize);
        REQUIRE(std::string{largerLayout.storageType} == layout.storageType);
        REQUIRE(largerLayout.slotCount == layout.slotCount);
        REQUIRE(largerLayout.planeCount == layout.planeCount);
        REQUIRE(largerLayout.planes[0].size == layout.planes[0].size);
        REQUIRE(allBytesAre(layoutBuffer.data() + sizeof(mxlGrainStorageLayout), LATER_FIELDS_SIZE, std::byte{0}));
        REQUIRE(allBytesAre(layoutBuffer.data() + largerLayoutSize, GUARD_SIZE, FILL));
    }

    /** Check that mxlFlow*MapSlots() fills an array of slot descriptions larger than this library's. */
    template<typename Handle>
    void checkLargerSlots(Handle handle, mxlGrainStorageLayout const& layout, std::vector<mxlGrainStorage> const& slots,
        mxlStatus (*mapSlots)(Handle, std::uint32_t, mxlGrainStorage*))
    {
        // A caller that knows a later, larger version of the slot description gets each entry as for the layout,
        // the library stepping through the array by the caller's size. Nothing after the last entry is written.
        auto const largerSlotSize = sizeof(mxlGrainStorage) + LATER_FIELDS_SIZE;
        auto slotBuffer = std::vector<std::byte>((layout.slotCount * largerSlotSize) + GUARD_SIZE, FILL);
        for (auto i = std::size_t{0}; i < layout.slotCount; ++i)
        {
            setSize(slotBuffer.data() + (i * largerSlotSize), largerSlotSize);
        }
        auto* const largerSlotsCaller = reinterpret_cast<mxlGrainStorage*>(slotBuffer.data());
        REQUIRE(mapSlots(handle, layout.slotCount, largerSlotsCaller) == MXL_STATUS_OK);
        for (auto i = std::size_t{0}; i < layout.slotCount; ++i)
        {
            CAPTURE(i);
            auto const* const entry = slotBuffer.data() + (i * largerSlotSize);
            auto largerSlot = mxlGrainStorage{};
            std::memcpy(&largerSlot, entry, sizeof(largerSlot));
            REQUIRE(largerSlot.version == 1U);
            REQUIRE(largerSlot.size == largerSlotSize);
            REQUIRE(largerSlot.slot == i);
            REQUIRE(largerSlot.host.pointer == slots[i].host.pointer);
            REQUIRE(allBytesAre(entry + sizeof(mxlGrainStorage), LATER_FIELDS_SIZE, std::byte{0}));
        }
        REQUIRE(allBytesAre(slotBuffer.data() + (layout.slotCount * largerSlotSize), GUARD_SIZE, FILL));
    }

    /**
     * Check the size rules of mxlFlowReaderGetStorageLayout() or mxlFlowWriterGetStorageLayout(), and of
     * mxlFlowReaderMapSlots() or mxlFlowWriterMapSlots(), for one reader or writer.
     */
    template<typename Handle>
    void checkCallerSizes(Handle handle, mxlStatus (*getStorageLayout)(Handle, mxlGrainStorageLayout*),
        mxlStatus (*mapSlots)(Handle, std::uint32_t, mxlGrainStorage*))
    {
        auto const [layout, slots] = knownSizes(handle, getStorageLayout, mapSlots);
        checkRefusedSizes(handle, layout, getStorageLayout, mapSlots);
        checkLargerLayout(handle, layout, getStorageLayout);
        checkLargerSlots(handle, layout, slots, mapSlots);
    }
}

TEST_CASE_PERSISTENT_FIXTURE(mxl::tests::mxlDomainFixture, "Grain storage : The caller sets the size of the structures", "[mxl flows][grain storage]")
{
    auto const flows = FlowPair{domain, "data/v210_flow.json", "5fbec3b1-1b0f-417d-9059-8b94a47197ed"};
    SECTION("Writer")
    {
        checkCallerSizes(flows.writer(), &mxlFlowWriterGetStorageLayout, &mxlFlowWriterMapSlots);
    }
    SECTION("Reader")
    {
        checkCallerSizes(flows.reader(), &mxlFlowReaderGetStorageLayout, &mxlFlowReaderMapSlots);
    }
}

TEST_CASE_PERSISTENT_FIXTURE(mxl::tests::mxlDomainFixture, "Grain storage : Not available for continuous flows", "[mxl flows][grain storage]")
{
    auto const flows = FlowPair{domain, "data/audio_flow.json", "b3bb5be7-9fe9-4324-a5bb-4c70e1084449"};

    auto layout = mxl::tests::sizedStorageLayout();
    auto slots = mxl::tests::sizedSlots(1U);
    auto grainInfo = mxlGrainInfo{};
    auto slot = std::uint32_t{0};

    REQUIRE(mxlFlowReaderGetStorageLayout(flows.reader(), &layout) == MXL_ERR_INVALID_FLOW_READER);
    REQUIRE(mxlFlowWriterGetStorageLayout(flows.writer(), &layout) == MXL_ERR_INVALID_FLOW_WRITER);
    REQUIRE(mxlFlowReaderMapSlots(flows.reader(), 1U, slots.data()) == MXL_ERR_INVALID_FLOW_READER);
    REQUIRE(mxlFlowWriterMapSlots(flows.writer(), 1U, slots.data()) == MXL_ERR_INVALID_FLOW_WRITER);
    REQUIRE(mxlFlowReaderGetGrainSlot(flows.reader(), 0U, MXL_GRAIN_VALID_SLICES_ALL, 0U, &grainInfo, &slot) == MXL_ERR_INVALID_FLOW_READER);
    REQUIRE(mxlFlowWriterOpenGrainSlot(flows.writer(), 0U, &grainInfo, &slot) == MXL_ERR_INVALID_FLOW_WRITER);
}

namespace
{
    /** Id of the flow in data/v210_flow.json. */
    constexpr auto V210_FLOW_ID = "5fbec3b1-1b0f-417d-9059-8b94a47197ed";

    /** Writer options that select the file backed test backend built by the tests. */
    constexpr auto TEST_BACKEND_OPTIONS = R"({"payload": {"backend": "test-file"}})";

    /**
     * Try to create a writer from a flow definition and return the status. Releases the writer if the call succeeds.
     * \param[in] domain The MXL domain.
     * \param[in] flowDef The flow definition to create.
     * \param[in] options Options passed to mxlCreateFlowWriter().
     * \return The status returned by mxlCreateFlowWriter().
     */
    mxlStatus tryCreateWriterFromDef(std::filesystem::path const& domain, std::string const& flowDef, char const* options)
    {
        auto instance = mxlCreateInstance(domain.string().c_str(), "");
        REQUIRE(instance != nullptr);
        mxlFlowWriter writer = nullptr;
        auto const status = mxlCreateFlowWriter(instance, flowDef.c_str(), options, &writer, nullptr, nullptr);
        if (status == MXL_STATUS_OK)
        {
            mxlReleaseFlowWriter(instance, writer);
        }
        mxlDestroyInstance(instance);
        return status;
    }

    /**
     * Try to create a writer and return the status. Releases the writer if the call succeeds.
     * \param[in] domain The MXL domain.
     * \param[in] flowDefFile Path of the flow definition to create.
     * \param[in] options Options passed to mxlCreateFlowWriter().
     * \return The status returned by mxlCreateFlowWriter().
     */
    mxlStatus tryCreateWriter(std::filesystem::path const& domain, char const* flowDefFile, char const* options)
    {
        return tryCreateWriterFromDef(domain, mxl::tests::readFile(flowDefFile), options);
    }
}

TEST_CASE_PERSISTENT_FIXTURE(mxl::tests::mxlDomainFixture, "Grain storage : A flow can use a payload backend", "[mxl flows][grain storage]")
{
    auto const flows = FlowPair{domain, "data/v210_flow.json", V210_FLOW_ID, TEST_BACKEND_OPTIONS};

    // The flow uses flow data version 2, so that SDK releases without backends refuse it.
    auto info = mxlFlowInfo{};
    REQUIRE(mxlFlowReaderGetInfo(flows.reader(), &info) == MXL_STATUS_OK);
    REQUIRE(info.version == 2U);
    REQUIRE(info.config.common.payloadLocation == 0U);
    REQUIRE(info.config.common.deviceIndex == -1);

    // The flow directory holds the payload descriptor and the backend's own file, and grain files hold only their header.
    auto const flowDir = mxl::lib::makeFlowDirectoryName(domain, V210_FLOW_ID);
    REQUIRE(std::filesystem::exists(flowDir / "payload.json"));
    REQUIRE(std::filesystem::exists(flowDir / "payload.test"));
    REQUIRE(std::filesystem::file_size(mxl::lib::makeGrainDataFilePath(domain, V210_FLOW_ID, 0U)) == 8192U);

    // The layout comes from the backend, whose file holds the slots like host memory.
    auto layout = mxl::tests::sizedStorageLayout();
    REQUIRE(mxlFlowReaderGetStorageLayout(flows.reader(), &layout) == MXL_STATUS_OK);
    REQUIRE(std::string_view{layout.storageType} == MXL_PAYLOAD_STORAGE_HOST_POINTER);

    auto writerSlots = mxl::tests::sizedSlots(layout.slotCount);
    REQUIRE(mxlFlowWriterMapSlots(flows.writer(), layout.slotCount, writerSlots.data()) == MXL_STATUS_OK);
    auto readerSlots = mxl::tests::sizedSlots(layout.slotCount);
    REQUIRE(mxlFlowReaderMapSlots(flows.reader(), layout.slotCount, readerSlots.data()) == MXL_STATUS_OK);

    // A grain written through the writer's mapping is read through the reader's.
    auto const rate = flows.configInfo().common.grainRate;
    auto const index = mxlGetCurrentIndex(&rate);
    auto grainInfo = mxlGrainInfo{};
    auto writerSlot = std::uint32_t{0};
    REQUIRE(mxlFlowWriterOpenGrainSlot(flows.writer(), index, &grainInfo, &writerSlot) == MXL_STATUS_OK);
    auto* const writerBytes = static_cast<std::uint8_t*>(writerSlots[writerSlot].host.pointer);
    writerBytes[0] = 0x42;
    writerBytes[grainInfo.grainSize - 1U] = 0x24;
    grainInfo.validSlices = grainInfo.totalSlices;
    REQUIRE(mxlFlowWriterCommitGrain(flows.writer(), &grainInfo) == MXL_STATUS_OK);

    auto readerSlot = std::uint32_t{0};
    REQUIRE(mxlFlowReaderGetGrainSlot(flows.reader(), index, MXL_GRAIN_VALID_SLICES_ALL, 0U, &grainInfo, &readerSlot) == MXL_STATUS_OK);
    REQUIRE(readerSlot == writerSlot);
    auto const* const readerBytes = static_cast<std::uint8_t const*>(readerSlots[readerSlot].host.pointer);
    REQUIRE(readerBytes != writerBytes);
    REQUIRE(readerBytes[0] == 0x42);
    REQUIRE(readerBytes[grainInfo.grainSize - 1U] == 0x24);
}

TEST_CASE_PERSISTENT_FIXTURE(mxl::tests::mxlDomainFixture, "Grain storage : A data flow can use a payload backend", "[mxl flows][grain storage]")
{
    // libmxl does not restrict backends to video. The test backend stores data flows too.
    auto const flows = FlowPair{domain, "data/data_flow.json", "db3bd465-2772-484f-8fac-830b0471258b", TEST_BACKEND_OPTIONS};

    auto layout = mxl::tests::sizedStorageLayout();
    REQUIRE(mxlFlowReaderGetStorageLayout(flows.reader(), &layout) == MXL_STATUS_OK);
    REQUIRE(std::string_view{layout.storageType} == MXL_PAYLOAD_STORAGE_HOST_POINTER);
    REQUIRE(layout.planeCount == 1U);
}

TEST_CASE_PERSISTENT_FIXTURE(mxl::tests::mxlDomainFixture, "Grain storage : Invalid payload options are rejected", "[mxl flows][grain storage]")
{
    // Malformed generic keys.
    REQUIRE(tryCreateWriter(domain, "data/v210_flow.json", R"({"payload": "device"})") == MXL_ERR_INVALID_ARG);
    REQUIRE(tryCreateWriter(domain, "data/v210_flow.json", R"({"payload": {"backend": "../escape"}})") == MXL_ERR_INVALID_ARG);

    // The built-in host storage accepts no other keys. There is no "location" key, and no default backend for device
    // memory: a writer that wants storage other than host memory names its backend.
    REQUIRE(tryCreateWriter(domain, "data/v210_flow.json", R"({"payload": {"location": "device"}})") == MXL_ERR_INVALID_ARG);
    REQUIRE(tryCreateWriter(domain, "data/v210_flow.json", R"({"payload": {"location": "device", "backend": "host"}})") == MXL_ERR_INVALID_ARG);
    REQUIRE(tryCreateWriter(domain, "data/v210_flow.json", R"({"payload": {"backend": "", "deviceUuid": "GPU-0"}})") == MXL_ERR_INVALID_ARG);
    REQUIRE(tryCreateWriter(domain, "data/v210_flow.json", R"({"payload": {"deviceIndex": 0}})") == MXL_ERR_INVALID_ARG);
    REQUIRE(tryCreateWriter(domain, "data/v210_flow.json", R"({"payload": {"unknown": 1}})") == MXL_ERR_INVALID_ARG);

    // Other keys belong to the backend, which validates them.
    REQUIRE(tryCreateWriter(domain, "data/v210_flow.json", R"({"payload": {"backend": "test-file", "alignment": 100}})") == MXL_ERR_INVALID_ARG);
    REQUIRE(tryCreateWriter(domain, "data/v210_flow.json", R"({"payload": {"backend": "test-file", "deviceIndex": 0}})") == MXL_ERR_INVALID_ARG);

    // Backends that libmxl cannot find: only the test backends are built next to this test executable.
    REQUIRE(tryCreateWriter(domain, "data/v210_flow.json", R"({"payload": {"backend": "does-not-exist"}})") == MXL_ERR_UNSUPPORTED_OPERATION);
    REQUIRE(tryCreateWriter(domain, "data/v210_flow.json", R"({"payload": {"backend": "cuda-linear"}})") == MXL_ERR_UNSUPPORTED_OPERATION);

    // Continuous flows only use the built-in host storage.
    REQUIRE(tryCreateWriter(domain, "data/audio_flow.json", TEST_BACKEND_OPTIONS) == MXL_ERR_UNSUPPORTED_OPERATION);

    // None of the failed attempts left a flow behind.
    REQUIRE_FALSE(flowDirectoryExists(V210_FLOW_ID));

    // The built-in host storage can be named explicitly.
    REQUIRE(tryCreateWriter(domain, "data/v210_flow.json", R"({"payload": {"backend": "host"}})") == MXL_STATUS_OK);
}

TEST_CASE_PERSISTENT_FIXTURE(mxl::tests::mxlDomainFixture, "Grain storage : Backend options reach the backend", "[mxl flows][grain storage]")
{
    auto const flows = FlowPair{domain, "data/v210_flow.json", V210_FLOW_ID, R"({"payload": {"backend": "test-file", "alignment": 16384}})"};

    auto layout = mxl::tests::sizedStorageLayout();
    REQUIRE(mxlFlowWriterGetStorageLayout(flows.writer(), &layout) == MXL_STATUS_OK);
    auto slots = mxl::tests::sizedSlots(layout.slotCount);
    REQUIRE(mxlFlowWriterMapSlots(flows.writer(), layout.slotCount, slots.data()) == MXL_STATUS_OK);

    // The test backend rounds the distance between slots up to the requested alignment.
    auto const distance = static_cast<std::uint8_t*>(slots[1].host.pointer) - static_cast<std::uint8_t*>(slots[0].host.pointer);
    REQUIRE((distance % 16384) == 0);
    REQUIRE(static_cast<std::uint64_t>(distance) >= layout.planes[0].size);
}

TEST_CASE_PERSISTENT_FIXTURE(mxl::tests::mxlDomainFixture, "Grain storage : Invalid reader options are rejected", "[mxl flows][grain storage]")
{
    // Flows with the built-in host storage ignore the backend keys of reader options.
    auto const hostFlows = FlowPair{domain, "data/v210_flow.json", V210_FLOW_ID, "", R"({"payload": {"deviceIndex": 0}})"};

    auto instance = mxlCreateInstance(domain.string().c_str(), "");
    REQUIRE(instance != nullptr);
    mxlFlowReader reader = nullptr;

    // The options are a JSON object.
    REQUIRE(mxlCreateFlowReader(instance, V210_FLOW_ID, "{", &reader) == MXL_ERR_INVALID_ARG);
    REQUIRE(mxlCreateFlowReader(instance, V210_FLOW_ID, "[]", &reader) == MXL_ERR_INVALID_ARG);

    // Readers cannot select the storage.
    REQUIRE(mxlCreateFlowReader(instance, V210_FLOW_ID, R"({"payload": "any"})", &reader) == MXL_ERR_INVALID_ARG);
    REQUIRE(mxlCreateFlowReader(instance, V210_FLOW_ID, R"({"payload": {"backend": "test-file"}})", &reader) == MXL_ERR_INVALID_ARG);
    mxlDestroyInstance(instance);
}

TEST_CASE_PERSISTENT_FIXTURE(mxl::tests::mxlDomainFixture, "Grain storage : The backend validates reader options", "[mxl flows][grain storage]")
{
    auto const flows = FlowPair{domain, "data/v210_flow.json", V210_FLOW_ID, TEST_BACKEND_OPTIONS};

    // The test backend accepts no reader options.
    auto instance = mxlCreateInstance(domain.string().c_str(), "");
    REQUIRE(instance != nullptr);
    mxlFlowReader reader = nullptr;
    REQUIRE(mxlCreateFlowReader(instance, V210_FLOW_ID, R"({"payload": {"deviceIndex": 0}})", &reader) == MXL_ERR_INVALID_ARG);
    REQUIRE(mxlCreateFlowReader(instance, V210_FLOW_ID, R"({"payload": {}})", &reader) == MXL_STATUS_OK);
    REQUIRE(mxlReleaseFlowReader(instance, reader) == MXL_STATUS_OK);
    mxlDestroyInstance(instance);
}

TEST_CASE_PERSISTENT_FIXTURE(mxl::tests::mxlDomainFixture, "Grain storage : A backend flow has one writer", "[mxl flows][grain storage]")
{
    {
        auto const flows = FlowPair{domain, "data/v210_flow.json", V210_FLOW_ID, TEST_BACKEND_OPTIONS};

        // A second writer, with or without a backend, is refused while the first one exists.
        REQUIRE(tryCreateWriter(domain, "data/v210_flow.json", TEST_BACKEND_OPTIONS) == MXL_ERR_CONFLICT);
        REQUIRE(tryCreateWriter(domain, "data/v210_flow.json", "") == MXL_ERR_CONFLICT);
    }

    {
        // A writer that asks for a backend cannot join a flow with built-in storage.
        auto const flows = FlowPair{domain, "data/v210_flow.json", V210_FLOW_ID};
        REQUIRE(tryCreateWriter(domain, "data/v210_flow.json", TEST_BACKEND_OPTIONS) == MXL_ERR_CONFLICT);
    }
}

TEST_CASE_PERSISTENT_FIXTURE(mxl::tests::mxlDomainFixture, "Grain storage : A reader without the backend can read metadata",
    "[mxl flows][grain storage]")
{
    auto const flows = FlowPair{domain, "data/v210_flow.json", V210_FLOW_ID, TEST_BACKEND_OPTIONS};

    // Make the flow name a backend that is not installed, as on a machine without the right device runtime.
    auto const descriptorPath = mxl::lib::makeFlowDirectoryName(domain, V210_FLOW_ID) / "payload.json";
    auto descriptor = mxl::tests::readFile(descriptorPath);
    auto const pos = descriptor.find("test-file");
    REQUIRE(pos != std::string::npos);
    descriptor.replace(pos, std::strlen("test-file"), "not-installed");
    {
        auto out = std::ofstream{descriptorPath, std::ios::out | std::ios::trunc};
        out << descriptor;
    }

    auto instance = mxlCreateInstance(domain.string().c_str(), "");
    REQUIRE(instance != nullptr);
    mxlFlowReader reader = nullptr;
    REQUIRE(mxlCreateFlowReader(instance, V210_FLOW_ID, "", &reader) == MXL_STATUS_OK);

    // Metadata is available.
    auto info = mxlFlowInfo{};
    REQUIRE(mxlFlowReaderGetInfo(reader, &info) == MXL_STATUS_OK);
    REQUIRE(info.version == 2U);

    // The payload is not, and the error says why.
    auto layout = mxl::tests::sizedStorageLayout();
    REQUIRE(mxlFlowReaderGetStorageLayout(reader, &layout) == MXL_ERR_UNSUPPORTED_OPERATION);
    auto slots = mxl::tests::sizedSlots(info.config.discrete.grainCount);
    REQUIRE(mxlFlowReaderMapSlots(reader, info.config.discrete.grainCount, slots.data()) == MXL_ERR_UNSUPPORTED_OPERATION);

    REQUIRE(mxlReleaseFlowReader(instance, reader) == MXL_STATUS_OK);
    mxlDestroyInstance(instance);
}

TEST_CASE_PERSISTENT_FIXTURE(mxl::tests::mxlDomainFixture, "Grain storage : Payload files in an unknown format are refused",
    "[mxl flows][grain storage]")
{
    // Writer and reader can come from different SDK releases. payload.json and the backend's own file each record
    // the version of their format.
    auto const flows = FlowPair{domain, "data/v210_flow.json", V210_FLOW_ID, TEST_BACKEND_OPTIONS};
    auto const flowDir = mxl::lib::makeFlowDirectoryName(domain, V210_FLOW_ID);
    auto const setVersion = [](std::filesystem::path const& path, char const* version)
    {
        auto const content = std::regex_replace(
            mxl::tests::readFile(path), std::regex{R"("version"\s*:\s*[0-9.]+)"}, std::string{"\"version\": "} + version);
        auto out = std::ofstream{path, std::ios::out | std::ios::trunc};
        out << content;
    };

    auto instance = mxlCreateInstance(domain.string().c_str(), "");
    REQUIRE(instance != nullptr);
    mxlFlowReader reader = nullptr;

    // libmxl refuses a payload.json it cannot read.
    setVersion(flowDir / "payload.json", "2");
    REQUIRE(mxlCreateFlowReader(instance, V210_FLOW_ID, "", &reader) == MXL_ERR_UNSUPPORTED_OPERATION);
    setVersion(flowDir / "payload.json", "1");

    // The descriptor records the storage type by name, and libmxl refuses a name that is not valid.
    auto const descriptor = mxl::tests::readFile(flowDir / "payload.json");
    auto const storageType = std::regex{R"("storageType"\s*:\s*"host-pointer")"};
    REQUIRE(std::regex_search(descriptor, storageType));
    {
        auto out = std::ofstream{flowDir / "payload.json", std::ios::out | std::ios::trunc};
        out << std::regex_replace(descriptor, storageType, R"("storageType": "Not A Name")");
    }
    REQUIRE(mxlCreateFlowReader(instance, V210_FLOW_ID, "", &reader) == MXL_ERR_INVALID_STATE);
    {
        auto out = std::ofstream{flowDir / "payload.json", std::ios::out | std::ios::trunc};
        out << descriptor;
    }

    // The backend refuses its own file, payload.test.json, when it cannot read it.
    setVersion(flowDir / "payload.test.json", "2");
    REQUIRE(mxlCreateFlowReader(instance, V210_FLOW_ID, "", &reader) == MXL_STATUS_OK);
    auto info = mxlFlowInfo{};
    REQUIRE(mxlFlowReaderGetInfo(reader, &info) == MXL_STATUS_OK);
    auto slots = mxl::tests::sizedSlots(info.config.discrete.grainCount);
    REQUIRE(mxlFlowReaderMapSlots(reader, info.config.discrete.grainCount, slots.data()) == MXL_ERR_UNSUPPORTED_OPERATION);

    REQUIRE(mxlReleaseFlowReader(instance, reader) == MXL_STATUS_OK);
    mxlDestroyInstance(instance);
}

namespace
{
    /** Flow options that keep the payload in memory files shared through payload.sock. */
    constexpr auto MEMFD_BACKEND_OPTIONS = R"({"payload": {"backend": "test-memfd"}})";

    /** The id of data/two_plane_flow.json, a flow of the media type the test-memfd backend defines. */
    constexpr auto TWO_PLANE_FLOW_ID = "c1a2e3f4-5b6c-4d7e-8f90-a1b2c3d4e5f6";

    /** The id of data/two_plane_interlaced_flow.json, the same flow interlaced. */
    constexpr auto TWO_PLANE_INTERLACED_FLOW_ID = "d2b3f4a5-6c7d-4e8f-9a01-b2c3d4e5f6a7";

    /** The length in bytes of a line of each plane of a two-plane flow of 1920 pixels. */
    constexpr auto TWO_PLANE_LINE_LENGTHS = std::array<std::uint32_t, MXL_MAX_PLANES_PER_GRAIN>{
        1920U * mxl::tests::memfd::TWO_PLANE_FIRST_BYTES_PER_PIXEL, 1920U * mxl::tests::memfd::TWO_PLANE_SECOND_BYTES_PER_PIXEL, 0U, 0U};

    /**
     * \param[in] flowDef A flow definition.
     * \param[in] mediaType A media type.
     * \return The definition with its media type replaced.
     */
    std::string withMediaType(std::string const& flowDef, char const* mediaType)
    {
        return std::regex_replace(flowDef, std::regex{R"("media_type"\s*:\s*"[^"]*")"}, std::string{"\"media_type\": \""} + mediaType + "\"");
    }

    /**
     * \param[in] lhs A descriptor.
     * \param[in] rhs Another descriptor.
     * \return true if both refer to the same buffer.
     */
    bool sameBuffer(int lhs, int rhs)
    {
        struct stat a{};
        struct stat b{};
        return (::fstat(lhs, &a) == 0) && (::fstat(rhs, &b) == 0) && (a.st_dev == b.st_dev) && (a.st_ino == b.st_ino);
    }

    /**
     * Map a buffer for the duration of a call.
     * \param[in] fd The buffer.
     * \param[in] size Its size.
     * \param[in] use Called with the mapped bytes.
     */
    template<typename Use>
    void withMapping(int fd, std::uint64_t size, Use use)
    {
        auto* const bytes = ::mmap(nullptr, static_cast<std::size_t>(size), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        REQUIRE(bytes != MAP_FAILED);
        use(static_cast<std::uint8_t*>(bytes));
        ::munmap(bytes, static_cast<std::size_t>(size));
    }
}

TEST_CASE_PERSISTENT_FIXTURE(mxl::tests::mxlDomainFixture, "Grain storage : Readers receive descriptors from the writer",
    "[mxl flows][grain storage]")
{
    auto const flows = FlowPair{domain, "data/two_plane_flow.json", TWO_PLANE_FLOW_ID, MEMFD_BACKEND_OPTIONS};
    auto const flowDir = mxl::lib::makeFlowDirectoryName(domain, TWO_PLANE_FLOW_ID);
    REQUIRE(std::filesystem::exists(flowDir / "payload.sock"));

    // Whoever may read the flow's data may connect to the socket, which needs write permission.
    using std::filesystem::perms;
    auto const data = std::filesystem::status(mxl::lib::makeFlowDataFilePath(flowDir)).permissions();
    auto const socket = std::filesystem::status(flowDir / "payload.sock").permissions();
    REQUIRE((socket & perms::owner_all) == (perms::owner_read | perms::owner_write));
    REQUIRE(((socket & perms::group_write) != perms::none) == ((data & perms::group_read) != perms::none));
    REQUIRE(((socket & perms::others_write) != perms::none) == ((data & perms::others_read) != perms::none));

    // The layout carries the backend's storage type and the part the backend defines.
    auto layout = mxl::tests::sizedStorageLayout();
    REQUIRE(mxlFlowReaderGetStorageLayout(flows.reader(), &layout) == MXL_STATUS_OK);
    REQUIRE(std::string_view{layout.storageType} == mxl::tests::memfd::STORAGE_TYPE);
    REQUIRE(std::string{mxl::tests::memfd::layoutOf(layout).mediaType} == mxl::tests::memfd::MEDIA_TYPE);
    REQUIRE(layout.planeCount == 2U);
    REQUIRE(layout.planes[0].pitch == TWO_PLANE_LINE_LENGTHS[0]);
    REQUIRE(layout.planes[1].pitch == TWO_PLANE_LINE_LENGTHS[1]);

    auto writerSlots = mxl::tests::sizedSlots(layout.slotCount);
    REQUIRE(mxlFlowWriterMapSlots(flows.writer(), layout.slotCount, writerSlots.data()) == MXL_STATUS_OK);
    auto readerSlots = mxl::tests::sizedSlots(layout.slotCount);
    REQUIRE(mxlFlowReaderMapSlots(flows.reader(), layout.slotCount, readerSlots.data()) == MXL_STATUS_OK);

    // The reader received its own descriptors for the writer's buffers.
    for (auto slot = std::uint32_t{0}; slot < layout.slotCount; ++slot)
    {
        auto const readerStorage = mxl::tests::memfd::slotStorageOf(readerSlots[slot]);
        auto const writerStorage = mxl::tests::memfd::slotStorageOf(writerSlots[slot]);
        REQUIRE(readerStorage.fd != writerStorage.fd);
        REQUIRE(sameBuffer(readerStorage.fd, writerStorage.fd));
        REQUIRE(readerStorage.fileSize >= layout.planes[0].size + layout.planes[1].size);
    }

    // A grain written through the writer's mapping is read through the reader's.
    auto const rate = flows.configInfo().common.grainRate;
    auto const index = mxlGetCurrentIndex(&rate);
    auto grainInfo = mxlGrainInfo{};
    auto writerSlot = std::uint32_t{0};
    REQUIRE(mxlFlowWriterOpenGrainSlot(flows.writer(), index, &grainInfo, &writerSlot) == MXL_STATUS_OK);
    auto const written = mxl::tests::memfd::slotStorageOf(writerSlots[writerSlot]);
    withMapping(written.fd,
        written.fileSize,
        [&](std::uint8_t* bytes)
        {
            bytes[0] = 0x3C;
            bytes[grainInfo.grainSize - 1U] = 0xC3;
        });
    grainInfo.validSlices = grainInfo.totalSlices;
    REQUIRE(mxlFlowWriterCommitGrain(flows.writer(), &grainInfo) == MXL_STATUS_OK);

    auto readerSlot = std::uint32_t{0};
    REQUIRE(mxlFlowReaderGetGrainSlot(flows.reader(), index, MXL_GRAIN_VALID_SLICES_ALL, 0U, &grainInfo, &readerSlot) == MXL_STATUS_OK);
    REQUIRE(readerSlot == writerSlot);
    auto const read = mxl::tests::memfd::slotStorageOf(readerSlots[readerSlot]);
    withMapping(read.fd,
        read.fileSize,
        [&](std::uint8_t* bytes)
        {
            REQUIRE(bytes[0] == 0x3C);
            REQUIRE(bytes[grainInfo.grainSize - 1U] == 0xC3);
        });

    // Memory files of a storage type the backend defines are not host memory for the pointer API.
    std::uint8_t* payload = nullptr;
    REQUIRE(mxlFlowReaderGetGrain(flows.reader(), index, 0U, &grainInfo, &payload) == MXL_ERR_UNSUPPORTED_OPERATION);
}

TEST_CASE_PERSISTENT_FIXTURE(mxl::tests::mxlDomainFixture, "Grain storage : A backend reads the media type from the flow definition",
    "[mxl flows][grain storage]")
{
    REQUIRE(tryCreateWriter(domain, "data/v210_flow.json", MEMFD_BACKEND_OPTIONS) == MXL_ERR_UNSUPPORTED_OPERATION);
    REQUIRE(tryCreateWriter(domain, "data/data_flow.json", MEMFD_BACKEND_OPTIONS) == MXL_ERR_UNSUPPORTED_OPERATION);
    REQUIRE(tryCreateWriter(domain, "data/two_plane_flow.json", MEMFD_BACKEND_OPTIONS) == MXL_STATUS_OK);
}

TEST_CASE_PERSISTENT_FIXTURE(mxl::tests::mxlDomainFixture, "Grain storage : A backend defines the geometry of its media types",
    "[mxl flows][grain storage]")
{
    // libmxl does not know the media type. The backend reports its geometry, which libmxl records in the flow, for the
    // writer and for readers alike.
    {
        auto const flows = FlowPair{domain, "data/two_plane_flow.json", TWO_PLANE_FLOW_ID, MEMFD_BACKEND_OPTIONS};
        auto const& discrete = flows.configInfo().discrete;
        REQUIRE(std::ranges::equal(discrete.sliceSizes, TWO_PLANE_LINE_LENGTHS));
        REQUIRE(discrete.grainCount > 0U);

        auto info = mxlFlowInfo{};
        REQUIRE(mxlFlowReaderGetInfo(flows.reader(), &info) == MXL_STATUS_OK);
        REQUIRE(std::ranges::equal(info.config.discrete.sliceSizes, TWO_PLANE_LINE_LENGTHS));

        auto const rate = flows.configInfo().common.grainRate;
        auto grainInfo = mxlGrainInfo{};
        auto slot = std::uint32_t{0};
        REQUIRE(mxlFlowWriterOpenGrainSlot(flows.writer(), mxlGetCurrentIndex(&rate), &grainInfo, &slot) == MXL_STATUS_OK);
        REQUIRE(grainInfo.totalSlices == 1080U);
        REQUIRE(grainInfo.grainSize == (TWO_PLANE_LINE_LENGTHS[0] + TWO_PLANE_LINE_LENGTHS[1]) * 1080U);
        REQUIRE(mxlFlowWriterCancelGrain(flows.writer()) == MXL_STATUS_OK);
    }

    // An interlaced flow holds a field per grain. libmxl halves the lines before it asks the backend.
    {
        auto const flows = FlowPair{domain, "data/two_plane_interlaced_flow.json", TWO_PLANE_INTERLACED_FLOW_ID, MEMFD_BACKEND_OPTIONS};
        REQUIRE(std::ranges::equal(flows.configInfo().discrete.sliceSizes, TWO_PLANE_LINE_LENGTHS));
        REQUIRE(flows.configInfo().common.grainRate.numerator == 60000);

        auto const rate = flows.configInfo().common.grainRate;
        auto grainInfo = mxlGrainInfo{};
        auto slot = std::uint32_t{0};
        REQUIRE(mxlFlowWriterOpenGrainSlot(flows.writer(), mxlGetCurrentIndex(&rate), &grainInfo, &slot) == MXL_STATUS_OK);
        REQUIRE(grainInfo.totalSlices == 540U);
        REQUIRE(grainInfo.grainSize == (TWO_PLANE_LINE_LENGTHS[0] + TWO_PLANE_LINE_LENGTHS[1]) * 540U);
        REQUIRE(mxlFlowWriterCancelGrain(flows.writer()) == MXL_STATUS_OK);
    }

    // The built-in host storage, and a backend that does not define media types, store only the media types libmxl
    // defines.
    REQUIRE(tryCreateWriter(domain, "data/two_plane_flow.json", "") == MXL_ERR_UNSUPPORTED_OPERATION);
    REQUIRE(tryCreateWriter(domain, "data/two_plane_flow.json", R"({"payload": {"backend": "host"}})") == MXL_ERR_UNSUPPORTED_OPERATION);
    REQUIRE(tryCreateWriter(domain, "data/two_plane_flow.json", TEST_BACKEND_OPTIONS) == MXL_ERR_UNSUPPORTED_OPERATION);

    // The backend refuses a flow its media type cannot hold, and libmxl refuses a geometry that is not valid.
    auto const flowDef = mxl::tests::readFile("data/two_plane_flow.json");
    auto const oddWidth = std::regex_replace(flowDef, std::regex{R"("frame_width"\s*:\s*1920)"}, R"("frame_width": 1921)");
    REQUIRE(tryCreateWriterFromDef(domain, oddWidth, MEMFD_BACKEND_OPTIONS) == MXL_ERR_INVALID_ARG);
    REQUIRE(
        tryCreateWriterFromDef(domain, withMediaType(flowDef, mxl::tests::memfd::BAD_PLANES_MEDIA_TYPE), MEMFD_BACKEND_OPTIONS) == MXL_ERR_INTERNAL);
    REQUIRE(
        tryCreateWriterFromDef(domain, withMediaType(flowDef, mxl::tests::memfd::HUGE_GRAIN_MEDIA_TYPE), MEMFD_BACKEND_OPTIONS) == MXL_ERR_INTERNAL);
    REQUIRE(tryCreateWriterFromDef(domain, withMediaType(flowDef, "video/x-test-unknown"), MEMFD_BACKEND_OPTIONS) == MXL_ERR_UNSUPPORTED_OPERATION);
}

TEST_CASE_PERSISTENT_FIXTURE(mxl::tests::mxlDomainFixture, "Grain storage : Mapping fails cleanly when the writer is gone",
    "[mxl flows][grain storage]")
{
    auto writerInstance = mxlCreateInstance(domain.string().c_str(), "");
    auto readerInstance = mxlCreateInstance(domain.string().c_str(), "");
    REQUIRE(writerInstance != nullptr);
    REQUIRE(readerInstance != nullptr);

    auto const flowDef = mxl::tests::readFile("data/two_plane_flow.json");
    mxlFlowWriter writer = nullptr;
    mxlFlowConfigInfo configInfo;
    REQUIRE(mxlCreateFlowWriter(writerInstance, flowDef.c_str(), MEMFD_BACKEND_OPTIONS, &writer, &configInfo, nullptr) == MXL_STATUS_OK);
    mxlFlowReader reader = nullptr;
    REQUIRE(mxlCreateFlowReader(readerInstance, TWO_PLANE_FLOW_ID, "", &reader) == MXL_STATUS_OK);

    // The writer stops serving its descriptors when it is released. The reader has not received them yet.
    REQUIRE(mxlReleaseFlowWriter(writerInstance, writer) == MXL_STATUS_OK);
    auto const slotCount = configInfo.discrete.grainCount;
    auto slots = mxl::tests::sizedSlots(slotCount);
    REQUIRE(mxlFlowReaderMapSlots(reader, slotCount, slots.data()) == MXL_ERR_INVALID_STATE);

    REQUIRE(mxlReleaseFlowReader(readerInstance, reader) == MXL_STATUS_OK);
    mxlDestroyInstance(readerInstance);
    mxlDestroyInstance(writerInstance);
}
