#pragma once
#include <graph_core/frame.h>
#include <memory>
#include <utility>

namespace graph_core::frames {
struct NodeStats {
    std::int32_t node=-1;
    std::uint64_t calls=0,produced=0,errors=0,self_nanoseconds=0,max_self_nanoseconds=0,deadline_misses=0;
    std::array<std::uint64_t,16> self_histogram{};
    std::uint64_t clipped_frames=0,clipped_values=0;
    float maximum_before_clamp=0;
};
struct Delivery {std::uint64_t graph_revision=0,epoch=0;};
enum class Direction {Input,Output};
enum class PublicationKind {Output,Sink,History};
struct PublicationToken {
    std::size_t slot=std::size_t(-1),index=std::size_t(-1);
    std::uint64_t generation=0;
    PublicationKind kind=PublicationKind::Output;
    std::weak_ptr<const void> owner;
    bool operator==(const PublicationToken& other) const noexcept {
        return slot==other.slot && index==other.index && generation==other.generation && kind==other.kind &&
            !owner.owner_before(other.owner) && !other.owner.owner_before(owner);
    }
};
struct PortFrame {
    std::string_view graph_id;
    std::int32_t node=-1;
    std::uint16_t port=0;
    Direction direction=Direction::Output;
    std::string_view kind;
    DataContract contract;
    View frame;
    Status status=Status::ok;
    Delivery delivery;
    std::uint64_t causal_ticket=0;
    Stamp causal_frame;
    PublicationToken publication;
};
enum class HistoryEvent {Row,Empty,Reset,Unavailable};
// Local evidence from the owner of the actual History payload. Compare only
// within one requested endpoint and delivery fence, for the same owner.
struct HistoryStorageRevision {
    std::int32_t owner_node=-1;
    std::uint16_t owner_port=0;
    std::uint64_t reset_generation=0;
};
struct HistoryReadProgress {
    std::uint64_t filled=0,ordinal=0;
    HistoryStorageRevision storage{};
};
struct HistoryRow {
    HistoryEvent event=HistoryEvent::Row;
    PortFrame endpoint;
    NumericContract history_contract;
    View compact;
    std::uint64_t filled_count=0,capacity=0,accepted_row_ordinal=0;
    std::size_t logical_row=0,physical_row=0,projected_rows=0,projected_capacity=0;
    bool history=false,mask_present=false,silenced=false;
    AxisCoordinates time_axis;
    std::span<const std::byte> time_coordinate,selected_mask;
    HistoryStorageRevision storage{};
};
// Request only from the current serialized publication callback, using its
// unmodified source. Core acquires a bounded owning publication lease before
// returning ok. Work runs on the same computation budget; completed runs on
// the owner after acknowledgement. lifetime owns the prepared projector slot.
// Work uses prepared storage and one computing participant, with no nested
// executor. Only an owning result may survive completed; source views expire.
// History projection receives the owned compact row and endpoint stamp. The
// endpoint payload is empty because the live ring can continue advancing.
enum class ProjectionDisposition {Publish,Discard};
// Publish follows a local endpoint frontier. Discard is cleanup only: it must
// not change latest values, delivery queues, gap state, or unavailable markers.
// Every accepted request receives exactly one terminal callback of either kind.
struct ProjectionResult {Status status=Status::ok;ProjectionDisposition disposition=ProjectionDisposition::Publish;};
struct ProjectionRequest {
    std::variant<PortFrame,HistoryRow> source;
    void* user=nullptr;
    Status (*frame)(void*,const PortFrame&) noexcept=nullptr;
    Status (*history)(void*,const HistoryRow&) noexcept=nullptr;
    void (*completed)(void*,ProjectionResult) noexcept=nullptr;
    std::shared_ptr<const void> lifetime;
};
using FrameCallback=void (*)(void*,const PortFrame&);
using HistoryCallback=void (*)(void*,const HistoryRow&);
enum class Terminal {Succeeded,NoResult,Failed,Cancelled,Stale};
struct TerminalEvent {std::uint64_t ticket=0;Delivery delivery;Status status=Status::ok;Terminal terminal=Terminal::Succeeded;};
using TerminalCallback=void (*)(void*,const TerminalEvent&) noexcept;
enum class Admission {Accepted,NotAccepted,Rejected};
// Capture may abandon a physical PCM packet after NotAccepted. A retryable
// caller keeps the exact event and never signals a gap from backpressure.
enum class IngressDelivery {Retryable,RealtimeDropNew,CapturedLoopback};
struct Submission {Admission admission=Admission::Rejected;std::uint64_t ticket=0;Status status=Status::invalid_argument;};
// Borrowed callback data is valid until return. Retention uses a prepared Pool.
struct Callbacks {
    FrameCallback output=nullptr,sink_input=nullptr;
    HistoryCallback history=nullptr;
    void* user=nullptr;
    TerminalCallback terminal=nullptr;
};
class Runtime {
public:
    virtual ~Runtime()=default;
    virtual Status defer_projection(const ProjectionRequest&) noexcept {return Status::unsupported_version;}
    virtual Submission submit_frame(std::int32_t,std::uint16_t,const View&,Delivery,Callbacks={},
                                    IngressDelivery=IngressDelivery::Retryable) noexcept {
        return {Admission::Rejected,0,Status::unsupported_version};
    }
    virtual Status process_frame(std::int32_t node,std::uint16_t port,const View&,Delivery,Callbacks={}) noexcept=0;
    virtual Status process_owned_frame(std::int32_t node,const OwnedFrame&,Delivery,Callbacks={},
        std::optional<std::uint64_t> history_ordinal={},std::shared_ptr<const void> retention_owner={},
        std::optional<std::uint64_t> history_filled={}) noexcept=0;
    virtual Status process_owned_port_frame(std::int32_t node,std::uint16_t port,const OwnedFrame& frame,Delivery delivery,Callbacks callbacks={},
        std::optional<std::uint64_t> ordinal={},std::shared_ptr<const void> owner={},std::optional<std::uint64_t> filled={}) noexcept {
        return port?Status::unsupported_version:process_owned_frame(node,frame,delivery,callbacks,ordinal,std::move(owner),filled);
    }
    virtual Status process_frame_clock(std::int32_t,const Stamp&,Delivery,Callbacks={}) noexcept=0;
    virtual Status advance_missing_frame(std::int32_t,const Stamp&,Delivery,Callbacks={}) noexcept=0;
    virtual Status advance_missing_port_frame(std::int32_t node,std::uint16_t port,const Stamp& stamp,Delivery delivery,Callbacks callbacks={}) noexcept {
        return port?Status::unsupported_version:advance_missing_frame(node,stamp,delivery,callbacks);
    }
    virtual Status commit_frames(Delivery,Callbacks={}) noexcept=0;
    virtual Status history_frame(std::int32_t,std::uint16_t,View&,std::uint64_t* filled=nullptr,
        std::uint64_t* ordinal=nullptr) const noexcept=0;
};
}
