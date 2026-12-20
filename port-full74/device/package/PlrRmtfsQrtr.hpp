// SPDX-License-Identifier: BSD-2-Clause-Patent
// Serialized QRTR adapter. The sole transport owner supplies the link epoch.
#pragma once
#include <sys/errno.h>
#include "PlrRmtfsQmi.hpp"

namespace plrrmtfs {
template<class Wire> class QrtrService {
    static constexpr unsigned kDepth = 8;
    struct Reply { uint32_t port, bytes; uint8_t data[kReplyBytes], readSlot; };
    Wire *wire{};
    QmiServer *qmi{};
    uint32_t epoch{}, storageEpoch{}, node{};
    bool announced{}, draining{}, sending{}, granted{};
    unsigned head{}, used{};
    Reply queue[kDepth]{};

    bool live(uint32_t observed) {
        if (!wire) return false;
        if (observed == epoch && qmi->adapter==this && qmi->ready() && qmi->generation() == storageEpoch &&
            qmi->node() == node) return true;
        shutdown();
        return false;
    }
    int fail(int error) {
        if (error != EAGAIN) shutdown();
        return error;
    }
public:
    QrtrService() = default;
    QrtrService(const QrtrService &) = delete;
    QrtrService &operator=(const QrtrService &) = delete;
    bool attach(Wire &owner, QmiServer &server, uint32_t generation) {
        if (wire || !generation || !server.ready() || server.adapter || server.store->openCount) return false;
        wire = &owner;
        qmi = &server;
        server.adapter=this;
        epoch = generation;
        node = server.node();
        storageEpoch = server.generation();
        return true;
    }
    // Caller passes the transport's *current* generation and discards any
    // stale enqueued datagrams before calling this synchronous callback.
    bool receive(uint32_t generation, uint32_t local, uint32_t peer, uint32_t port,
                 const void *request, uint32_t bytes) {
        if (local != kPort || sending || !live(generation) || !announced || draining || peer != node ||
            !port || port >= 0xfffffffeu || used == kDepth || bytes < 7 || bytes > 4096 ||
            !detail::valid(request,bytes) || detail::overlap(request,bytes,this,sizeof *this))
            return false;
        const auto *p = static_cast<const uint8_t *>(request);
        for (unsigned i = 0; i < used; ++i) {
            const Reply &r = queue[(head+i)%kDepth];
            if (r.port == port && r.data[1] == p[1] && r.data[2] == p[2]) return false;
        }
        Reply &r = queue[(head+used)%kDepth];
        const size_t n = qmi->prepare(node,storageEpoch,p,bytes,r.data,sizeof r.data,port,r.readSlot);
        if (!n) return false;
        r.port = port;
        r.bytes = uint32_t(n);
        ++used;
        return true;
    }
    // Only the exact in-flight response may pass the transport TX policy.
    bool allow(uint32_t service, uint32_t local, uint32_t peer, uint32_t port,
               const void *data, uint32_t bytes) {
        if (!sending || granted || !used || !data || local != kPort || service != kService || peer != node)
            return false;
        const auto &r = queue[head];
        if (r.port != port || r.bytes != bytes) return false;
        const auto *p = static_cast<const uint8_t *>(data);
        for (unsigned i = 0; i < bytes; ++i) if (r.data[i] != p[i]) return false;
        granted = true;
        return true;
    }
    void remove(uint32_t port) {
        if (!wire || !port) return;
        if (sending) { shutdown(); return; }
        if (qmi->adapter!=this || qmi->generation() != storageEpoch) { shutdown(); return; }
        qmi->clientGone(node,port);
        unsigned keep = 0;
        for (unsigned i = 0; i < used; ++i) {
            auto &r = queue[(head+i)%kDepth];
            if (r.port == port) continue;
            if (i != keep) queue[(head+keep)%kDepth] = r;
            ++keep;
        }
        for (unsigned i = keep; i < used; ++i) queue[(head+i)%kDepth] = {};
        used = keep;
    }
    int poll(uint32_t generation) {
        if (sending) return EAGAIN;
        if (!live(generation)) return ENETDOWN;
        if (!announced) {
            if (draining) return 0;
            const int rc = wire->announce(kService,kInstance,kPort);
            if (rc) return fail(rc);
            announced = true;
        }
        while (used) {
            auto &r = queue[head];
            granted = false;
            sending = true;
            const int rc = wire->send(kPort,node,r.port,r.data,r.bytes);
            const bool permitted=granted;
            sending = granted = false;
            if (!live(generation)) return ENETDOWN;
            if (rc) return fail(rc);
            if (!permitted) return fail(EPERM);
            // TX completion exposes the receipt, never the held bytes. Only a
            // separate owner-confirmed peer consumption can retire the hold.
            if (r.readSlot) qmi->holds[r.readSlot-1].submitted=true;
            r = {};
            head = (head+1)%kDepth;
            --used;
        }
        return 0;
    }
    int retire(uint32_t generation) {
        if (!live(generation)) return ENETDOWN;
        draining = true;
        const int pending = poll(generation);
        if (pending) return pending;
        if (announced) {
            const int rc = wire->retire(kPort);
            if (rc) return fail(rc);
        }
        shutdown();
        return 0;
    }
    // For disconnect/SSR. The owner must reset QRTR registrations as well.
    void shutdown() {
        if (qmi && qmi->adapter==this && qmi->generation() == storageEpoch && qmi->node() == node)
            qmi->shutdown();
        qmi = nullptr;
        wire = nullptr;
        epoch = storageEpoch = node = 0;
        announced = draining = sending = granted = false;
        head = used = 0;
        for (auto &r : queue) r = {};
    }
};
} // namespace plrrmtfs
