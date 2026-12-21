#ifndef LIVEPIN_CORE_STATUS_H_
#define LIVEPIN_CORE_STATUS_H_

#include <cstdint>
#include <string>
#include <utility>

namespace livepin {

enum class ErrorCode : uint32_t {
    kOk = 0,
    kInvalidArgument = 1,
    kEncodingError = 2,
    kParseError = 3,
    kIoError = 4,
    kNotFound = 5,
    kAlreadyExists = 6,
    kSystemApiFailure = 7,
    kUnsupported = 8,
    kOutOfRange = 9
};

struct Status {
    ErrorCode code = ErrorCode::kOk;
    uint32_t system_error = 0;
    std::string message;

    static Status Ok() {
        return Status{ErrorCode::kOk, 0, {}};
    }

    static Status Error(ErrorCode err_code, std::string msg, uint32_t sys_err = 0) {
        return Status{err_code, sys_err, std::move(msg)};
    }

    bool ok() const noexcept {
        return code == ErrorCode::kOk;
    }
};

template <typename T>
class Result {
public:
    static Result<T> Ok(T value) {
        return Result<T>(std::move(value), Status::Ok());
    }

    static Result<T> Err(ErrorCode code, std::string message, uint32_t sys_err = 0) {
        return Result<T>(T{}, Status::Error(code, std::move(message), sys_err));
    }

    static Result<T> FromStatus(Status status) {
        return Result<T>(T{}, std::move(status));
    }

    bool ok() const noexcept {
        return status_.ok();
    }

    const Status& status() const noexcept {
        return status_;
    }

    const T& value() const noexcept {
        return value_;
    }

    T& value() noexcept {
        return value_;
    }

    T TakeValue() noexcept {
        return std::move(value_);
    }

private:
    Result(T value, Status status)
        : value_(std::move(value)), status_(std::move(status)) {}

    T value_;
    Status status_;
};

const char* ErrorCodeToString(ErrorCode code) noexcept;

}  // namespace livepin

#endif  // LIVEPIN_CORE_STATUS_H_
