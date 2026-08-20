#pragma once

#include <windows.h>
#include <setupapi.h>
#include <pdh.h>

namespace raii {
    template <typename HandleType, typename CloseFunc>
    class UniqueHandleT {
    public:
        using handle_type = HandleType;

        UniqueHandleT() noexcept = default;
        explicit UniqueHandleT(handle_type handle) noexcept : handle_(handle) {}

        ~UniqueHandleT() noexcept {
            reset();
        }

        UniqueHandleT(const UniqueHandleT&) = delete;
        UniqueHandleT& operator=(const UniqueHandleT&) = delete;

        UniqueHandleT(UniqueHandleT&& other) noexcept : handle_(other.release()) {}
        UniqueHandleT& operator=(UniqueHandleT&& other) noexcept {
            if (this != &other) {
                reset(other.release());
            }
            return *this;
        }

        handle_type get() const noexcept {
            return handle_;
        }

        explicit operator bool() const noexcept {
            return handle_ != nullptr && handle_ != INVALID_HANDLE_VALUE;
        }

        handle_type release() noexcept {
            handle_type value = handle_;
            handle_ = nullptr;
            return value;
        }

        void reset(handle_type handle = nullptr) noexcept {
            if (handle_ && handle_ != INVALID_HANDLE_VALUE) {
                CloseFunc{}(handle_);
            }
            handle_ = handle;
        }

        handle_type* put() noexcept {
            return &handle_;
        }

    private:
        handle_type handle_ = nullptr;
    };

    struct CloseHandleFn {
        void operator()(HANDLE handle) const noexcept {
            if (handle && handle != INVALID_HANDLE_VALUE) {
                ::CloseHandle(handle);
            }
        }
    };

    using UniqueHandle = UniqueHandleT<HANDLE, CloseHandleFn>;

    struct DestroyDeviceInfoListFn {
        void operator()(HDEVINFO handle) const noexcept {
            if (handle && handle != INVALID_HANDLE_VALUE) {
                ::SetupDiDestroyDeviceInfoList(handle);
            }
        }
    };

    using UniqueDevInfo = UniqueHandleT<HDEVINFO, DestroyDeviceInfoListFn>;

    struct ClosePdhQueryFn {
        void operator()(PDH_HQUERY query) const noexcept {
            if (query) {
                ::PdhCloseQuery(query);
            }
        }
    };

    using UniquePdhQuery = UniqueHandleT<PDH_HQUERY, ClosePdhQueryFn>;

    struct RemovePdhCounterFn {
        void operator()(PDH_HCOUNTER counter) const noexcept {
            if (counter) {
                ::PdhRemoveCounter(counter);
            }
        }
    };

    using UniquePdhCounter = UniqueHandleT<PDH_HCOUNTER, RemovePdhCounterFn>;
}