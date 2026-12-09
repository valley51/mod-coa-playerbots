#include "humanlike/LocalModelHttpTransport.h"

#include <cassert>
#include <cstdint>
#include <iostream>
#include <string>

int main(int argc, char** argv)
{
    using namespace HumanLike;
    if (argc != 4)
        return 2;

    std::string const url = argv[1];
    std::uint32_t const timeoutMs = static_cast<std::uint32_t>(std::stoul(argv[2]));
    LocalHttpStatus const expected = static_cast<LocalHttpStatus>(std::stoul(argv[3]));

    LoopbackLocalModelHttpTransport transport;
    ModelCancellation cancellation;
    std::string response;
    LocalHttpStatus const actual = transport.Post(
        url, R"({"model":"mock","stream":false})", timeoutMs, cancellation, response);
    if (actual != expected)
    {
        std::cerr << "Expected transport status " << static_cast<unsigned>(expected)
                  << ", got " << static_cast<unsigned>(actual) << "\n";
        return 1;
    }
    if (expected == LocalHttpStatus::Success &&
        response != R"({"response":"mock-ok"})")
    {
        std::cerr << "Unexpected mock response body: " << response << "\n";
        return 1;
    }

    std::cout << "Local HTTP integration case passed\n";
    return 0;
}
