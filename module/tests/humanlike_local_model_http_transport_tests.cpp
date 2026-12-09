#include "humanlike/LocalModelHttpTransport.h"

#include <cassert>
#include <iostream>
#include <string>

int main()
{
    using namespace HumanLike;
    LoopbackLocalModelHttpTransport transport;
    ModelCancellation token;
    std::string response;

    // A closed loopback port must fail quickly and never attempt external egress.
    LocalHttpStatus status = transport.Post(
        "http://127.0.0.1:1/api/generate", "{\"model\":\"test\"}",
        250, token, response);
    assert(status == LocalHttpStatus::Unavailable ||
        status == LocalHttpStatus::Timeout);
    assert(response.empty());

    ModelCancellation cancelled;
    cancelled.Cancel();
    status = transport.Post(
        "http://127.0.0.1:11434/api/generate", "{\"model\":\"test\"}",
        250, cancelled, response);
    assert(status == LocalHttpStatus::Cancelled);

    status = transport.Post(
        "https://example.com/api/generate", "{\"model\":\"test\"}",
        250, token, response);
    assert(status == LocalHttpStatus::Unavailable);

    std::cout << "Local loopback HTTP transport tests passed\n";
    return 0;
}
