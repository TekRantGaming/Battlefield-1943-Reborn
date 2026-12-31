// The result, error and scope guard types of the app's hooks, as Reborn 0.4.8.7's code names them (SDK 0.12's
// rex::Result, rex::Error, rex::ScopeGuard). Task T-0243.
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <version>

#if defined(__cpp_lib_expected)
#include <expected>
#endif

namespace rex
{

// SDK 0.12's kinds of error. Reborn's code names kNotFound (dev_pad.cpp); our layer keeps the rest for its text.
enum class ErrorCategory : std::uint8_t
{
    kNoError,
    kIO,
    kMemory,
    kFormat,
    kCrypto,
    kCompression,
    kRuntime,
    kPlatform,
    kConfig,
    kValidation,
    kNotFound,
    kNotImplemented,
    kModule,
};

// What went wrong, as text. SDK 0.12 also gives a category and a code; Reborn's code reads only the text. An error
// made from text alone has no category of its own: it counts as a failure when the text is not empty.
class Error
{
public:
    Error() = default;
    explicit Error(std::string description) : description_(std::move(description)) {}
    // SDK 0.12's form. The code, when not 0, is added to the text as SDK 0.12 does.
    Error(ErrorCategory category, std::string description, int code = 0)
        : category_(category), description_(std::move(description)), code_(code)
    {
    }

    bool IsSuccess() const { return category_ == ErrorCategory::kNoError && description_.empty(); }
    std::string GetDescription() const
    {
        if (IsSuccess())
            return std::string("Success");
        return code_ ? description_ + " (code " + std::to_string(code_) + ")" : description_;
    }
    ErrorCategory GetCategory() const { return category_; }

private:
    ErrorCategory category_ = ErrorCategory::kNoError;
    std::string description_;
    int code_ = 0;
};

// An error on its way into a Result (MakeError).
struct Unexpected
{
    Error error;
};

inline Unexpected MakeError(std::string description)
{
    return Unexpected{Error(std::move(description))};
}

// A value or an error, with the calls of std::expected that Reborn's code makes (SDK 0.12's Result is a
// std::expected). Our own, since the repository's host check is C++20.
template <typename T>
class [[nodiscard]] Result
{
public:
    Result(T value) : value_(std::move(value)) {}
    Result(Unexpected failure) : error_(std::move(failure.error)) {}
#if defined(__cpp_lib_expected)
    // SDK 0.12's form of a failure, std::unexpected(rex::Error(...)) (dev_pad.cpp).
    Result(std::unexpected<Error> failure) : error_(std::move(failure.error())) {}
#endif

    bool has_value() const { return value_.has_value(); }
    explicit operator bool() const { return has_value(); }
    T &operator*() { return *value_; }
    const T &operator*() const { return *value_; }
    T *operator->() { return &*value_; }
    const T *operator->() const { return &*value_; }
    T &value() { return *value_; }
    const Error &error() const { return error_; }

private:
    std::optional<T> value_;
    Error error_;
};

template <>
class [[nodiscard]] Result<void>
{
public:
    Result() = default;
    Result(Unexpected failure) : ok_(false), error_(std::move(failure.error)) {}
#if defined(__cpp_lib_expected)
    Result(std::unexpected<Error> failure) : ok_(false), error_(std::move(failure.error())) {}
#endif

    bool has_value() const { return ok_; }
    explicit operator bool() const { return ok_; }
    const Error &error() const { return error_; }

private:
    bool ok_ = true;
    Error error_;
};

// SDK 0.12's success of a Result<void>.
inline Result<void> Ok()
{
    return Result<void>();
}

// Calls its release once: at Reset, at its end, or when another guard is moved over it. An empty one does nothing.
class ScopeGuard
{
public:
    ScopeGuard() = default;
    explicit ScopeGuard(std::function<void()> release) : release_(std::move(release)) {}
    ScopeGuard(ScopeGuard &&other) noexcept : release_(std::exchange(other.release_, nullptr)) {}
    ScopeGuard &operator=(ScopeGuard &&other) noexcept
    {
        if (this != &other)
        {
            Reset();
            release_ = std::exchange(other.release_, nullptr);
        }
        return *this;
    }
    ScopeGuard(const ScopeGuard &) = delete;
    ScopeGuard &operator=(const ScopeGuard &) = delete;
    ~ScopeGuard() { Reset(); }

    void Reset()
    {
        if (auto release = std::exchange(release_, nullptr))
            release();
    }
    // The release is not called.
    void Dismiss() { release_ = nullptr; }
    explicit operator bool() const { return static_cast<bool>(release_); }

private:
    std::function<void()> release_;
};

} // namespace rex
