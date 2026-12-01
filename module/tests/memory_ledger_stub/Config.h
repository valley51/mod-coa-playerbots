#ifndef COA_TEST_STUB_CONFIG_H
#define COA_TEST_STUB_CONFIG_H
#include <string>
#include <type_traits>
class ConfigMgr
{
public:
    template <typename T>
    T GetOption(std::string const& key, T defaultValue) const
    {
        if constexpr (std::is_same_v<T, bool>)
            if (key == "CoaBots.HumanLike.Memory.Enable")
                return true;
        return defaultValue;
    }
};
extern ConfigMgr* sConfigMgr;
#endif
