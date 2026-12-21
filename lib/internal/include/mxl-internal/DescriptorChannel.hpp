// SPDX-FileCopyrightText: 2025 Contributors to the Media eXchange Layer project.
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include <mxl/platform.h>
#include "FileIdentity.hpp"

namespace mxl::lib
{
    /** Name of the Unix socket in a flow directory on which the writer serves the descriptors of the payload. */
    constexpr auto PAYLOAD_SOCKET_FILE_NAME = "payload.sock";

    /**
     * Owns a file descriptor and closes it on destruction.
     */
    class MXL_EXPORT UniqueFd
    {
    public:
        /** An object that owns no descriptor. */
        UniqueFd() noexcept = default;

        /**
         * \param[in] fd The descriptor to own, or -1.
         */
        explicit UniqueFd(int fd) noexcept;

        /** Closes the descriptor. */
        ~UniqueFd();

        UniqueFd(UniqueFd&& other) noexcept;
        UniqueFd& operator=(UniqueFd&& other) noexcept;
        UniqueFd(UniqueFd const&) = delete;
        UniqueFd& operator=(UniqueFd const&) = delete;

        /** \return The descriptor, or -1. */
        [[nodiscard]]
        int get() const noexcept;

        /**
         * Give up ownership without closing.
         * \return The descriptor, or -1.
         */
        [[nodiscard]]
        int release() noexcept;

    private:
        int _fd{-1};
    };

    /**
     * Serves a fixed set of file descriptors on a Unix socket, so that other processes, including processes in other
     * containers that share the directory, can receive duplicates of them.
     *
     * A thread accepts connections and sends every client all the descriptors with SCM_RIGHTS, in several messages
     * when there are more than one message can carry. It serves its clients together, without blocking on any of
     * them: a client that sends nothing, or does not read its reply, holds only its own connection, which is closed
     * once it has been open for longer than a timeout. At most a fixed number of connections are open at once; others
     * wait in the listen backlog. Connecting requires write permission on the socket file, so the
     * server gives write permission on it to the owner, group and others that may read a reference file, the flow's
     * data file. Whoever may read the flow may then receive its payload, and nobody else.
     *
     * A client names the instance of the flow it opened, by the identity of its data file, and the server sends the
     * descriptors only if that is the reference file it serves: a reader that opened a flow which was then deleted
     * and created again with the same ID, whose socket is at the same path, is refused rather than given the payload
     * of the new flow, which its grain headers do not describe.
     *
     * The socket stays reachable when its directory is renamed, which happens when a flow is published. The server
     * removes the socket when it stops, wherever its directory was renamed to, unless the path no longer is the socket
     * it bound, for example because another writer's socket replaced it.
     */
    class MXL_EXPORT DescriptorServer
    {
    public:
        /**
         * Bind the socket and start serving.
         *
         * \param[in] socketPath Where to create the socket. Must not exist.
         * \param[in] descriptors The descriptors to serve. They are not owned and must stay open while the server
         *      exists.
         * \param[in] accessReference The flow's data file. The write permission of the socket follows its read
         *      permission, and its identity is the flow instance whose readers are served.
         * \throws std::system_error if the socket cannot be created, or accessReference cannot be read.
         * \throws std::invalid_argument if socketPath is too long for a socket address.
         */
        DescriptorServer(std::filesystem::path const& socketPath, std::vector<int> descriptors, std::filesystem::path const& accessReference);

        /** Stops serving, closes the socket and removes the socket file if it still is the socket this server bound. */
        ~DescriptorServer();

        DescriptorServer(DescriptorServer const&) = delete;
        DescriptorServer(DescriptorServer&&) = delete;
        DescriptorServer& operator=(DescriptorServer const&) = delete;
        DescriptorServer& operator=(DescriptorServer&&) = delete;

    private:
        /** A connection being served. */
        struct Client
        {
            UniqueFd socket;                                ///< The connected socket, non-blocking.
            std::chrono::steady_clock::time_point deadline; ///< When the connection is closed if not done.
            std::size_t requestBytes{0};                    ///< How many bytes of the request have arrived.
            bool replying{false};                           ///< Whether the request is complete and the reply is being sent.
            bool otherFlow{false};                          ///< Whether the request names another instance of the flow.
            std::size_t sent{0};                            ///< How many descriptors have been sent.
            std::byte request[32]{};                        ///< The request as it arrives. Larger than any request.
        };

        /** Accept and serve connections until stopped. */
        void serve() noexcept;

        /**
         * Accept the connections that are waiting, as many as there is room for.
         * \param[in,out] clients The connections being served.
         * \param[out] out_retryAt Set when accept() ran out of resources: when to try again.
         */
        void acceptClients(std::vector<Client>& clients, std::chrono::steady_clock::time_point& out_retryAt) const noexcept;

        /**
         * Read what has arrived of a client's request, and once it is complete, send what fits of the reply.
         * \param[in,out] client The connection.
         * \return true if the connection is still being served, false if it is done or failed, and must be closed.
         */
        bool serveClient(Client& client) const noexcept;

        /** Remove the socket file if it still is the one this server bound. */
        void removeSocket() const noexcept;

        std::vector<int> _descriptors; ///< The served descriptors, not owned.
        UniqueFd _listener;            ///< The listening socket.
        UniqueFd _directory;           ///< The directory of the socket, which follows it when the directory is renamed.
        std::string _socketName;       ///< The file name of the socket in _directory.
        std::uint64_t _socketDevice{}; ///< The device of the socket file this server bound.
        std::uint64_t _socketInode{};  ///< The inode of the socket file this server bound.
        FileIdentity _flow;            ///< The identity of the flow's data file, the reference.
        UniqueFd _stopRead;            ///< Read end of a pipe whose write end stops the thread.
        UniqueFd _stopWrite;           ///< Write end of the stop pipe.
        std::thread _thread;           ///< Accepts and serves connections.
    };

    /**
     * Thrown when the writer that serves a socket serves another instance of the flow than the one the reader opened:
     * the flow was deleted and created again with the same ID.
     */
    class MXL_EXPORT OtherFlowInstanceError : public std::runtime_error
    {
    public:
        using std::runtime_error::runtime_error;
    };

    /**
     * Receive the descriptors a DescriptorServer serves.
     *
     * \param[in] socketPath The socket to connect to.
     * \param[in] flow The identity of the data file of the flow the reader opened.
     * \return Duplicates of the served descriptors, in the order the server holds them.
     * \throws std::system_error if the socket cannot be reached, for example because no writer serves it any more.
     * \throws OtherFlowInstanceError if the server serves another instance of the flow.
     * \throws std::runtime_error if the server sends an invalid reply.
     * \throws std::invalid_argument if socketPath is too long for a socket address.
     */
    MXL_EXPORT
    std::vector<UniqueFd> receiveDescriptors(std::filesystem::path const& socketPath, FileIdentity const& flow);
}
