#ifndef COA_PLAYERBOTS_HUMANLIKE_LOCAL_MODEL_HTTP_TRANSPORT_H
#define COA_PLAYERBOTS_HUMANLIKE_LOCAL_MODEL_HTTP_TRANSPORT_H

#include "humanlike/LocalModelProvider.h"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#  define NOMINMAX
#  include <windows.h>
#  include <winhttp.h>
#  pragma comment(lib, "winhttp.lib")
#else
#  include <arpa/inet.h>
#  include <cerrno>
#  include <fcntl.h>
#  include <netinet/in.h>
#  include <poll.h>
#  include <sys/socket.h>
#  include <unistd.h>
#endif

namespace HumanLike
{
    // Synchronous transport intended exclusively for ModelWorkerPool threads.
    // It only connects to IPv4 loopback, bounds response bytes, and checks the
    // cancellation token between every bounded wait/read/write operation.
    class LoopbackLocalModelHttpTransport final : public ILocalModelHttpTransport
    {
    public:
        static constexpr std::size_t MAX_RESPONSE_BYTES = 16384;

        LocalHttpStatus Post(
            std::string const& url,
            std::string const& body,
            std::uint32_t timeoutMs,
            ModelCancellation const& cancellation,
            std::string& responseBody) override
        {
            responseBody.clear();
            if (cancellation.IsCancelled())
                return LocalHttpStatus::Cancelled;
            if (body.empty() || body.size() > 32768 || !timeoutMs || timeoutMs > 30000)
                return LocalHttpStatus::InternalError;

            Endpoint endpoint;
            if (!ParseEndpoint(url, endpoint))
                return LocalHttpStatus::Unavailable;

#ifdef _WIN32
            return PostWindows(endpoint, body, timeoutMs, cancellation, responseBody);
#else
            return PostPosix(endpoint, body, timeoutMs, cancellation, responseBody);
#endif
        }

    private:
        struct Endpoint
        {
            std::wstring hostWide;
            std::wstring pathWide;
            std::string host;
            std::string path;
            std::uint16_t port = 11434;
        };

        static bool ParseEndpoint(std::string const& url, Endpoint& out)
        {
            constexpr char prefix[] = "http://";
            if (url.rfind(prefix, 0) != 0 || url.find_first_of("\r\n") != std::string::npos)
                return false;
            std::size_t const hostStart = sizeof(prefix) - 1;
            std::size_t const pathStart = url.find('/', hostStart);
            std::string authority = url.substr(hostStart,
                pathStart == std::string::npos ? std::string::npos : pathStart - hostStart);
            out.path = pathStart == std::string::npos ? "/" : url.substr(pathStart);
            if (authority.empty() || out.path.empty() || out.path.find_first_of("\r\n") != std::string::npos)
                return false;

            std::size_t const colon = authority.rfind(':');
            out.host = colon == std::string::npos ? authority : authority.substr(0, colon);
            if (out.host != "127.0.0.1" && out.host != "localhost")
                return false;
            if (colon != std::string::npos)
            {
                try
                {
                    unsigned long const port = std::stoul(authority.substr(colon + 1));
                    if (!port || port > 65535)
                        return false;
                    out.port = static_cast<std::uint16_t>(port);
                }
                catch (...)
                {
                    return false;
                }
            }
#ifdef _WIN32
            out.hostWide.assign(out.host.begin(), out.host.end());
            out.pathWide.assign(out.path.begin(), out.path.end());
#endif
            return true;
        }

#ifdef _WIN32
        static LocalHttpStatus PostWindows(
            Endpoint const& endpoint, std::string const& body, std::uint32_t timeoutMs,
            ModelCancellation const& cancellation, std::string& responseBody)
        {
            HINTERNET session = WinHttpOpen(L"CoA-HumanLike/1.0",
                WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME,
                WINHTTP_NO_PROXY_BYPASS, 0);
            if (!session)
                return LocalHttpStatus::Unavailable;
            WinHttpSetTimeouts(session, timeoutMs, timeoutMs, timeoutMs, timeoutMs);
            HINTERNET connection = WinHttpConnect(session, endpoint.hostWide.c_str(),
                endpoint.port, 0);
            if (!connection)
            {
                WinHttpCloseHandle(session);
                return LocalHttpStatus::Unavailable;
            }
            HINTERNET request = WinHttpOpenRequest(connection, L"POST",
                endpoint.pathWide.c_str(), nullptr, WINHTTP_NO_REFERER,
                WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
            if (!request)
            {
                WinHttpCloseHandle(connection);
                WinHttpCloseHandle(session);
                return LocalHttpStatus::Unavailable;
            }

            LocalHttpStatus result = LocalHttpStatus::InternalError;
            if (cancellation.IsCancelled())
                result = LocalHttpStatus::Cancelled;
            else if (WinHttpSendRequest(request, L"Content-Type: application/json\r\n",
                static_cast<DWORD>(-1), const_cast<char*>(body.data()),
                static_cast<DWORD>(body.size()), static_cast<DWORD>(body.size()), 0) &&
                !cancellation.IsCancelled() && WinHttpReceiveResponse(request, nullptr))
            {
                DWORD statusCode = 0, statusSize = sizeof(statusCode);
                if (WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                    WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX) &&
                    statusCode >= 200 && statusCode < 300)
                {
                    DWORD contentLength = 0;
                    DWORD contentLengthSize = sizeof(contentLength);
                    if (!WinHttpQueryHeaders(request,
                        WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &contentLength, &contentLengthSize,
                        WINHTTP_NO_HEADER_INDEX) ||
                        !contentLength || contentLength > MAX_RESPONSE_BYTES)
                    {
                        result = LocalHttpStatus::InternalError;
                    }
                    else
                    {
                        char buffer[2048];
                        DWORD available = 0;
                        result = LocalHttpStatus::Success;
                        do
                        {
                            if (cancellation.IsCancelled())
                            {
                                result = LocalHttpStatus::Cancelled;
                                break;
                            }
                            available = 0;
                            if (!WinHttpQueryDataAvailable(request, &available))
                            {
                                result = LocalHttpStatus::InternalError;
                                break;
                            }
                            if (!available)
                                break;
                            if (responseBody.size() + available > contentLength)
                            {
                                result = LocalHttpStatus::InternalError;
                                break;
                            }
                            DWORD read = 0;
                            DWORD const wanted = std::min<DWORD>(available, sizeof(buffer));
                            if (!WinHttpReadData(request, buffer, wanted, &read) || !read)
                            {
                                result = LocalHttpStatus::InternalError;
                                break;
                            }
                            responseBody.append(buffer, read);
                        } while (available);

                        if (result == LocalHttpStatus::Success &&
                            responseBody.size() != contentLength)
                            result = LocalHttpStatus::InternalError;
                    }
                }
                else
                    result = LocalHttpStatus::Unavailable;
            }
            else if (cancellation.IsCancelled())
                result = LocalHttpStatus::Cancelled;
            else
                result = LocalHttpStatus::Timeout;

            WinHttpCloseHandle(request);
            WinHttpCloseHandle(connection);
            WinHttpCloseHandle(session);
            return result;
        }
#else
        static LocalHttpStatus PostPosix(
            Endpoint const& endpoint, std::string const& body, std::uint32_t timeoutMs,
            ModelCancellation const& cancellation, std::string& responseBody)
        {
            auto const deadline = std::chrono::steady_clock::now() +
                std::chrono::milliseconds(timeoutMs);
            int const fd = ::socket(AF_INET, SOCK_STREAM, 0);
            if (fd < 0)
                return LocalHttpStatus::Unavailable;
            auto closeSocket = [&]() { ::close(fd); };
#ifdef SO_NOSIGPIPE
            int noSigPipe = 1;
            if (setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &noSigPipe, sizeof(noSigPipe)) < 0)
            {
                closeSocket();
                return LocalHttpStatus::Unavailable;
            }
#endif
            int flags = fcntl(fd, F_GETFL, 0);
            if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0)
            {
                closeSocket();
                return LocalHttpStatus::Unavailable;
            }

            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_port = htons(endpoint.port);
            if (inet_pton(AF_INET, endpoint.host == "localhost" ? "127.0.0.1" :
                endpoint.host.c_str(), &address.sin_addr) != 1)
            {
                closeSocket();
                return LocalHttpStatus::Unavailable;
            }

            int connected = ::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address));
            if (connected < 0 && errno != EINPROGRESS)
            {
                closeSocket();
                return LocalHttpStatus::Unavailable;
            }
            if (connected < 0)
            {
                LocalHttpStatus wait = WaitSocket(fd, POLLOUT, deadline, cancellation);
                if (wait != LocalHttpStatus::Success)
                {
                    closeSocket();
                    return wait;
                }
                int error = 0;
                socklen_t length = sizeof(error);
                if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length) < 0 || error)
                {
                    closeSocket();
                    return LocalHttpStatus::Unavailable;
                }
            }

            std::string request = "POST " + endpoint.path + " HTTP/1.1\r\nHost: " +
                endpoint.host + "\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: " +
                std::to_string(body.size()) + "\r\n\r\n" + body;
            std::size_t sent = 0;
            while (sent < request.size())
            {
                LocalHttpStatus wait = WaitSocket(fd, POLLOUT, deadline, cancellation);
                if (wait != LocalHttpStatus::Success)
                {
                    closeSocket();
                    return wait;
                }
#ifdef MSG_NOSIGNAL
                ssize_t count = ::send(fd, request.data() + sent, request.size() - sent, MSG_NOSIGNAL);
#else
                ssize_t count = ::send(fd, request.data() + sent, request.size() - sent, 0);
#endif
                if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
                    continue;
                if (count <= 0)
                {
                    closeSocket();
                    return LocalHttpStatus::Unavailable;
                }
                sent += static_cast<std::size_t>(count);
            }

            std::string raw;
            char buffer[2048];
            for (;;)
            {
                LocalHttpStatus wait = WaitSocket(fd, POLLIN, deadline, cancellation);
                if (wait == LocalHttpStatus::Timeout && !raw.empty())
                    break;
                if (wait != LocalHttpStatus::Success)
                {
                    closeSocket();
                    return wait;
                }
                ssize_t count = ::recv(fd, buffer, sizeof(buffer), 0);
                if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
                    continue;
                if (count < 0)
                {
                    closeSocket();
                    return LocalHttpStatus::Unavailable;
                }
                if (!count)
                    break;
                if (raw.size() + static_cast<std::size_t>(count) > MAX_RESPONSE_BYTES + 2048)
                {
                    closeSocket();
                    return LocalHttpStatus::InternalError;
                }
                raw.append(buffer, static_cast<std::size_t>(count));
            }
            closeSocket();

            std::size_t const headerEnd = raw.find("\r\n\r\n");
            if (headerEnd == std::string::npos)
                return LocalHttpStatus::InternalError;
            std::size_t const lineEnd = raw.find("\r\n");
            if (lineEnd == std::string::npos || raw.substr(0, lineEnd).find(" 2") == std::string::npos)
                return LocalHttpStatus::Unavailable;
            std::string headers = raw.substr(0, headerEnd);
            if (headers.find("Transfer-Encoding: chunked") != std::string::npos ||
                headers.find("transfer-encoding: chunked") != std::string::npos)
                return LocalHttpStatus::InternalError; // Ollama stream:false uses Content-Length.
            responseBody = raw.substr(headerEnd + 4);
            if (responseBody.empty() || responseBody.size() > MAX_RESPONSE_BYTES)
                return LocalHttpStatus::InternalError;
            std::size_t const lengthHeader = headers.find("Content-Length:");
            if (lengthHeader == std::string::npos)
                return LocalHttpStatus::InternalError;
            std::size_t const valueStart = lengthHeader + sizeof("Content-Length:") - 1;
            std::size_t const valueEnd = headers.find("\r\n", valueStart);
            std::string const lengthText = headers.substr(valueStart,
                valueEnd == std::string::npos ? std::string::npos : valueEnd - valueStart);
            std::size_t expectedLength = 0;
            try
            {
                expectedLength = static_cast<std::size_t>(std::stoul(lengthText));
            }
            catch (...)
            {
                return LocalHttpStatus::InternalError;
            }
            if (!expectedLength || expectedLength > MAX_RESPONSE_BYTES ||
                responseBody.size() != expectedLength)
                return LocalHttpStatus::InternalError;
            return LocalHttpStatus::Success;
        }

        static LocalHttpStatus WaitSocket(
            int fd, short events, std::chrono::steady_clock::time_point deadline,
            ModelCancellation const& cancellation)
        {
            for (;;)
            {
                if (cancellation.IsCancelled())
                    return LocalHttpStatus::Cancelled;
                auto const now = std::chrono::steady_clock::now();
                if (now >= deadline)
                    return LocalHttpStatus::Timeout;
                auto const remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                    deadline - now).count();
                pollfd descriptor{fd, events, 0};
                int const ready = ::poll(&descriptor, 1,
                    static_cast<int>(std::min<std::int64_t>(remaining, 50)));
                if (ready > 0)
                    return (descriptor.revents & (events | POLLERR | POLLHUP)) ?
                        LocalHttpStatus::Success : LocalHttpStatus::Unavailable;
                if (ready < 0 && errno != EINTR)
                    return LocalHttpStatus::Unavailable;
            }
        }
#endif
    };
}

#endif // COA_PLAYERBOTS_HUMANLIKE_LOCAL_MODEL_HTTP_TRANSPORT_H
