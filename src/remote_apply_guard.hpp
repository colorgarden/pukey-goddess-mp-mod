#pragma once

namespace pgmp {

namespace detail {
inline int& remote_apply_depth() {
    thread_local int depth = 0;
    return depth;
}
} // namespace detail

inline int remote_apply_depth() {
    return detail::remote_apply_depth();
}

inline bool is_remote_apply_active() {
    return detail::remote_apply_depth() > 0;
}

class RemoteApplyGuard {
public:
    RemoteApplyGuard() noexcept {
        ++detail::remote_apply_depth();
    }

    ~RemoteApplyGuard() noexcept {
        int& depth = detail::remote_apply_depth();
        if (depth > 0) --depth;
    }

    RemoteApplyGuard(const RemoteApplyGuard&) = delete;
    RemoteApplyGuard& operator=(const RemoteApplyGuard&) = delete;
    RemoteApplyGuard(RemoteApplyGuard&&) = delete;
    RemoteApplyGuard& operator=(RemoteApplyGuard&&) = delete;
};

} // namespace pgmp
