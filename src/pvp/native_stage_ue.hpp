#pragma once

#include "remote_avatar.hpp"
#include "stage_api.hpp"
#include "travel_coordinator.hpp"

#include <cstdint>
#include <deque>
#include <string>
#include <unordered_map>
#include <vector>

namespace pgmp::pvp {

struct ActiveProxyVisuals {
    bool active = false;
    uint64_t handle = 0;
    AvatarSpec spec;
    AvatarTransform transform;
    uint32_t flipbook_id = 0;
};

// Real UE 5.8 stage/world/avatar bridge with a deterministic recording backend
// when built off-Windows (Linux tests) so build.sh can compile both targets.
class NativeStageUe final : public IStageAdapter,
                            public IWorldBridge,
                            public IAvatarBridge {
public:
    NativeStageUe() = default;
    explicit NativeStageUe(uintptr_t module_base);
    ~NativeStageUe() override;

    // IStageAdapter
    bool prepare(StageMode mode, StageSeatView viewer) override;
    bool bind() override;
    bool present(const StageFrame& frame) override;
    bool enqueue_cue(const StageCue& cue) override;
    bool poll_input(StageInputEvent& out) override;
    void teardown() override;
    StageLifecycleState state() const override;
    const std::string& last_error() const override;

    // IWorldBridge
    std::string current_map_path() const override;
    bool is_in_search_mode() const override;
    bool is_in_main_game() const override;
    bool request_open_level(const std::string& map_path) override;
    bool start_guest_search_mode() override;
    bool start_duel_phase() override;

    // IAvatarBridge
    bool spawn_unregistered_proxy(const AvatarSpec& spec,
                                  const AvatarTransform& transform,
                                  uint64_t& out_handle) override;
    bool update_proxy(uint64_t handle,
                      const AvatarTransform& transform,
                      uint32_t flipbook_id) override;
    void destroy_proxy(uint64_t handle) override;

    void set_module_base(uintptr_t module_base) { module_base_ = module_base; }
    uintptr_t module_base() const { return module_base_; }
    void retry_pending_open_level();
    bool has_pending_open_level() const { return !pending_open_level_map_.empty(); }
    std::string debug_world_info() const;

    // Read-only local camera view (GetPlayerController/GetPawn/GetPlayerViewPoint).
    bool sample_player_view(Vec3& out_location, Rotator& out_rotation) const;

    StagePresentationFence& fence() { return fence_; }
    const StagePresentationFence& fence() const { return fence_; }

    // Recording-backend / probe inspection helpers.
    bool inject_input(const StageInputEvent& event);
    bool simulate_native_mutation(NativeMutationKind kind, const std::string& detail);
    void set_world_state_for_recording(const std::string& map_path,
                                       bool search_mode,
                                       bool main_game);

    const StageFrame& last_frame() const { return last_frame_; }
    bool has_frame() const { return has_frame_; }
    const std::vector<StageFrame>& presented_frames() const { return presented_frames_; }
    const std::vector<StageCue>& enqueued_cues() const { return enqueued_cues_; }
    const std::vector<NativeMutationAttempt>& violation_log() const {
        return fence_.violations();
    }
    const std::string& requested_map_path() const { return last_requested_map_; }
    uint64_t spawn_count() const { return spawn_count_; }
    uint64_t destroy_count() const { return destroy_count_; }
    uint64_t proxy_count() const;
    bool has_proxy(uint64_t handle) const;
    ActiveProxyVisuals active_proxy_visuals() const;

private:
    struct ProxyRecord {
        AvatarSpec spec;
        AvatarTransform transform;
        uint32_t flipbook_id = 0;
        void* actor = nullptr;
    };

    bool reject(const std::string& message);
    void clear_bindings();

    StageLifecycleState state_ = StageLifecycleState::Uninitialized;
    StageMode mode_ = StageMode::ModeA_Symmetric;
    StageSeatView viewer_ = StageSeatView::Host;
    StagePresentationFence fence_;
    std::vector<StageFrame> presented_frames_;
    std::vector<StageCue> enqueued_cues_;
    std::deque<StageInputEvent> pending_inputs_;
    StageFrame last_frame_{};
    bool has_frame_ = false;
    bool bound_ = false;
    bool cue_sink_attached_ = false;
    bool input_sink_attached_ = false;
    std::string error_;

    uintptr_t module_base_ = 0;
    std::string current_map_ = "Menu";
    std::string last_requested_map_;
    std::string pending_open_level_map_;
    bool in_search_mode_ = false;
    bool in_main_game_ = false;

    std::unordered_map<uint64_t, ProxyRecord> proxies_;
    uint64_t active_proxy_handle_ = 0;
    uint64_t next_proxy_handle_ = 1;
    uint64_t spawn_count_ = 0;
    uint64_t destroy_count_ = 0;

#ifdef _WIN32
    void* saved_mgs_bartender_ = nullptr;
    void* saved_search_mode_player_ = nullptr;
    void* search_mode_subsystem_ = nullptr;
    bool has_subsystem_snapshot_ = false;
    bool started_native_duel_ = false;
#endif
};

} // namespace pgmp::pvp
