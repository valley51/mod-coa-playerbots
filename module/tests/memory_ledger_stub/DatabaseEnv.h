#ifndef COA_TEST_STUB_DATABASE_ENV_H
#define COA_TEST_STUB_DATABASE_ENV_H
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

class Field
{
public:
    template <typename T>
    T Get() const { return T{}; }
};

class QueryResult
{
public:
    explicit operator bool() const { return false; }
    Field* Fetch() { return nullptr; }
    bool NextRow() { return false; }
    QueryResult* operator->() { return this; }
};

class TestTransaction
{
public:
    template <typename... Args>
    void Append(std::string_view, Args&&...) {}
};
using CharacterDatabaseTransaction = std::shared_ptr<TestTransaction>;

class TransactionCallback
{
public:
    TransactionCallback() = default;
    TransactionCallback(TransactionCallback&&) noexcept = default;
    TransactionCallback& operator=(TransactionCallback&&) noexcept = default;

    void AfterComplete(std::function<void(bool)> callback)
    {
        _callback = std::move(callback);
    }

    bool InvokeIfReady()
    {
        if (!_callback)
            return false;
        auto callback = std::move(_callback);
        callback(true);
        return true;
    }

private:
    std::function<void(bool)> _callback;
};

class TestCharacterDatabase
{
public:
    QueryResult Query(std::string const&) { return QueryResult{}; }
    CharacterDatabaseTransaction BeginTransaction() { return std::make_shared<TestTransaction>(); }
    TransactionCallback AsyncCommitTransaction(CharacterDatabaseTransaction&&)
    {
        return TransactionCallback{};
    }
    void CommitTransaction(CharacterDatabaseTransaction) {}
};
extern TestCharacterDatabase CharacterDatabase;
#endif
