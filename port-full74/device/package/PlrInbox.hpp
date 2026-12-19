// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
// A one-boot resource can arrive before its worker. Once the deadline expires,
// a concurrent producer either wins transfer to the worker or keeps ownership.
// The address of the inbox denotes terminal state and is never dereferenced.
template<class T> class PlrInbox {
    void *slot = nullptr;
public:
    PlrInbox() = default;
    PlrInbox(const PlrInbox &) = delete;
    PlrInbox &operator=(const PlrInbox &) = delete;
    bool offer(T *value) {
        void *empty = nullptr;
        return value && static_cast<void *>(value) != this &&
            __atomic_compare_exchange_n(&slot, &empty, static_cast<void *>(value),
                                       false, __ATOMIC_RELEASE, __ATOMIC_RELAXED);
    }
    T *close() {
        void *last = __atomic_exchange_n(&slot, static_cast<void *>(this), __ATOMIC_ACQ_REL);
        return last == this ? nullptr : static_cast<T *>(last);
    }
    T *poll() {
        return __atomic_load_n(&slot, __ATOMIC_ACQUIRE) ? close() : nullptr;
    }
};
