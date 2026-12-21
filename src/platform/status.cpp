#include "livepin/core/status.h"

namespace livepin {

const char* ErrorCodeToString(ErrorCode code) noexcept {
    switch (code) {
        case ErrorCode::kOk:
            return "OK";
        case ErrorCode::kInvalidArgument:
            return "INVALID_ARGUMENT";
        case ErrorCode::kEncodingError:
            return "ENCODING_ERROR";
        case ErrorCode::kParseError:
            return "PARSE_ERROR";
        case ErrorCode::kIoError:
            return "IO_ERROR";
        case ErrorCode::kNotFound:
            return "NOT_FOUND";
        case ErrorCode::kAlreadyExists:
            return "ALREADY_EXISTS";
        case ErrorCode::kSystemApiFailure:
            return "SYSTEM_API_FAILURE";
        case ErrorCode::kUnsupported:
            return "UNSUPPORTED";
        case ErrorCode::kOutOfRange:
            return "OUT_OF_RANGE";
    }
    return "UNKNOWN_ERROR";
}

}  // namespace livepin
