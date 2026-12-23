// SPDX-License-Identifier: MIT
#pragma once

/// \file completion_lock.hpp
/// The scope of a transport's completion lock (AR-9).

#include "emb_http/tcp/tcp_transport.hpp"

namespace emb_http::detail {

/// Scope-bound completion lock, released even on an early return (AR-9).
class CompletionLock {
   public:
    /// Take `transport`'s completion lock for the lifetime of this object. The
    /// transport must outlive the lock.
    explicit CompletionLock(ITcpTransport& transport) noexcept
        : transport_(&transport) {
        transport_->lock_completions();
    }

    ~CompletionLock() { transport_->unlock_completions(); }

    CompletionLock(const CompletionLock&) = delete;
    CompletionLock& operator=(const CompletionLock&) = delete;
    CompletionLock(CompletionLock&&) = delete;
    CompletionLock& operator=(CompletionLock&&) = delete;

   private:
    ITcpTransport* transport_;
};

}  // namespace emb_http::detail
