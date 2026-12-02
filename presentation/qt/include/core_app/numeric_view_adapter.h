#pragma once
#include <pipeline/numeric_projection.h>
#include <map>
#include <optional>
#include <tuple>
#include <barelief/numeric_matrix_snapshot.h>
#include <barelief/quick/numeric_render_ports.h>
namespace presentation {
struct NumericViewLimits {
    std::size_t max_bindings=0;
    pipeline::HistoryPresentationLimits history;
    pipeline::FloatProjectionPolicy vectors;
};
// GUI event-loop adapter. Binding is explicit: Sink Input or Source Output;
// panel/device identity and workspace preferences remain the composition's concern.
class NumericViewAdapter {
public:
    explicit NumericViewAdapter(NumericViewLimits limits):limits_(limits){}
    pipeline::SessionStatus bind(const pipeline::EndpointIdentity&,std::size_t plane=0);
    void unbind(const pipeline::EndpointIdentity&,std::size_t plane=0);
    pipeline::SessionStatus accept(const pipeline::DeliveredNumericFrame&);
    pipeline::SessionStatus accept(const pipeline::DeliveredNumericHistoryRow&);
    pipeline::SessionStatus accept_history_snapshot(const pipeline::DeliveredNumericFrame&,std::uint64_t ordinal,std::uint64_t filled_count);
    pipeline::SessionStatus render(const pipeline::EndpointIdentity&,std::size_t plane,NumericRenderTarget);
    void clear() noexcept;
    static void clear_render_target(NumericRenderTarget);
private:
    struct Key {
        pipeline::EndpointIdentity endpoint;std::size_t plane=0;
        bool operator<(const Key& other) const {return std::tie(endpoint,plane)<std::tie(other.endpoint,other.plane);}
    };
    struct State {
        explicit State(pipeline::HistoryPresentationLimits limits):history(limits){}
        // Contract identity survives temporary unavailability, when no frame
        // owner is retained. A later incompatible stream must reset its ring.
        std::shared_ptr<const pipeline::NumericDeliveryContext> context;
        pipeline::DeliveredNumericFrame latest;
        pipeline::HistoryPresentation history;
        pipeline::SessionStatus status=pipeline::SessionStatus::unavailable;
        bool history_mode=false;
        // Occupancy is supplied by NumberAccumulator's owning snapshot.
        // The GUI does not append or retain its own scalar history.
        std::optional<std::size_t> vector_history_filled;
        std::optional<pipeline::HistoryStorageRevision> vector_history_revision;
        pipeline::DeliveryStamp vector_history_fence;
        NumericMatrixSnapshot matrix_snapshot;
        NumericMatrixSnapshotPool matrix_pool;
        bool matrix_projected=false;
        std::size_t matrix_inexact_elements=0;
        pipeline::DeliveryStamp delivery_fence;
        bool fence_seen=false;
    };
    std::optional<pipeline::SessionStatus> accept_frame_for_state(const Key&,State&,
        const pipeline::DeliveredNumericFrame&,bool reset_history=false);
    std::optional<pipeline::SessionStatus> accept_available_frame(const Key&,State&,
        const pipeline::DeliveredNumericFrame&,bool changed);
    bool reset_frame_state(State&,const pipeline::DeliveredNumericFrame&);
    bool stale_frame_sequence(const State&,const pipeline::DeliveredNumericFrame&,bool changed) const;
    pipeline::SessionStatus validate_scalar_frame(const Key&,State&,const pipeline::SessionFrame&,const pipeline::SessionFrameDescription&);
    pipeline::SessionStatus accept_snapshot_for_state(const Key&,State&,
        const pipeline::DeliveredNumericFrame&,std::uint64_t ordinal,std::uint64_t filled_count);
    pipeline::SessionStatus accept_vector_history_snapshot(const Key&,State&,const pipeline::DeliveredNumericFrame&,
        std::uint64_t ordinal,std::uint64_t filled_count);
    pipeline::SessionStatus render_history(State&,NumericRenderTarget);
    pipeline::SessionStatus publish_history_snapshot(State&,NumericRenderTarget);
    SpectrogramAxisMetadata history_axes(const State&,NumericRenderTarget) const;
    void normalize_history_axes(SpectrogramAxisMetadata&,NumericRenderTarget) const;
    void prepare_history_snapshot(State&);
    void history_captions(const State&,NumericRenderTarget) const;
    void prepare_matrix_snapshot(State&,std::size_t,std::size_t,const std::vector<float>&,const pipeline::FloatProjectionReport&);
    pipeline::SessionStatus render_frame(State&,const pipeline::EndpointIdentity&,std::size_t,NumericRenderTarget);
    pipeline::SessionStatus render_numeric_frame(State&,const pipeline::EndpointIdentity&,std::size_t,
        const pipeline::SessionFrameDescription&,NumericRenderTarget);
    struct FrameProjection {std::vector<float> values;pipeline::FloatProjectionReport report;QString exact;};
    pipeline::SessionStatus project_frame(State&,const pipeline::SessionFrameDescription&,std::size_t,FrameProjection&);
    pipeline::SessionStatus publish_frame(State&,const pipeline::SessionFrameDescription&,FrameProjection&,NumericRenderTarget);
    pipeline::SessionStatus configure_vector(const pipeline::SessionFrame&,const pipeline::SessionFrameDescription&,std::size_t,NumericRenderTarget,std::optional<std::size_t> filled);
    pipeline::SessionStatus vector_coordinates(const pipeline::SessionFrameDescription&,NumericRenderTarget,
        std::vector<double>&,QString&);
    pipeline::SessionStatus render_matrix(State&,const pipeline::SessionFrameDescription&,const std::vector<float>&,const pipeline::FloatProjectionReport&,NumericRenderTarget);
    NumericViewLimits limits_;
    std::map<Key,State> states_;
};
}
