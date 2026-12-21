// SPDX-FileCopyrightText: 2026 Contributors to the Media eXchange Layer project.
// SPDX-License-Identifier: Apache-2.0

/** @file
 * @brief Child process that creates a flow writer and waits to be killed, for tests of a writer that crashed.
 */

#include <fstream>
#include <sstream>
#include <string>
#include <unistd.h>
#include <mxl/flow.h>
#include <mxl/mxl.h>

/**
 * @brief Create a writer, report it on the readiness pipe, and wait until killed, without releasing anything.
 * @param argc Must be five, including the executable name.
 * @param argv Domain, path of the flow definition, writer options and readiness pipe descriptor follow the executable
 * name.
 * @return Nonzero if the writer cannot be created or reported. It does not return otherwise.
 */
int main(int argc, char** argv)
{
    if (argc != 5)
    {
        return 1;
    }
    auto file = std::ifstream{argv[2]};
    auto flowDef = std::stringstream{};
    flowDef << file.rdbuf();
    auto* const instance = mxlCreateInstance(argv[1], "");
    auto writer = mxlFlowWriter{};
    if ((instance == nullptr) || (mxlCreateFlowWriter(instance, flowDef.str().c_str(), argv[3], &writer, nullptr, nullptr) != MXL_STATUS_OK))
    {
        return 2;
    }
    auto const ready = 'R';
    if (::write(std::stoi(argv[4]), &ready, 1) != 1)
    {
        return 3;
    }
    while (true)
    {
        ::pause();
    }
}
