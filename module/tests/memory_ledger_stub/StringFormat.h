#ifndef COA_TEST_STUB_STRING_FORMAT_H
#define COA_TEST_STUB_STRING_FORMAT_H
#include <string>
#include <string_view>
namespace Acore
{
    template <typename... Args>
    std::string StringFormat(std::string_view format, Args&&...)
    {
        return std::string(format);
    }
}
#endif
