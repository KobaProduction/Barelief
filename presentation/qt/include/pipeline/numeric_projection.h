#pragma once
#include <array>
#include <string>
#include <type_traits>
#include <bit>
#include <charconv>
#include <cmath>
#include <limits>
#include <span>
#include <pipeline/numeric_delivery.h>
#include <vector>
#include <algorithm>
namespace pipeline {
using Status=SessionStatus;
using NumericLiteral=SessionNumericValue;
enum class HistoryStorageOrder { Unproven, Older, Same, Newer };
inline HistoryStorageOrder history_storage_order(const std::optional<HistoryStorageRevision>& incoming,DeliveryStamp incoming_fence,
    const std::optional<HistoryStorageRevision>& current,DeliveryStamp current_fence) noexcept {
    if(incoming_fence!=current_fence || !incoming || !current || incoming->owner_node!=current->owner_node ||
       incoming->owner_port!=current->owner_port)return HistoryStorageOrder::Unproven;
    if(incoming->reset_generation<current->reset_generation)return HistoryStorageOrder::Older;
    if(incoming->reset_generation>current->reset_generation)return HistoryStorageOrder::Newer;
    return HistoryStorageOrder::Same;
}
inline bool can_refresh_history_preview(const DeliveredNumericHistoryRow& row) noexcept {
    if(row.event!=NumericHistoryEvent::Row || !row.compact.frame)return false;
    const auto stamp=row.compact.frame.stamp();
    return !stamp.discontinuity || (row.compact.history_storage_revision && row.compact.status==Status::ok &&
        stamp.available && stamp.epoch==row.compact.delivery.epoch && stamp.graph_revision==row.compact.delivery.graph_revision &&
        stamp.producer_epoch && stamp.generation && stamp.source_sequence && row.accepted_row_ordinal);
}
// Renderer conversion is explicit, bounded and never part of DSP compatibility.
struct FloatProjectionPolicy { bool allow_precision_loss=false; std::size_t max_elements=0; };
struct FloatProjectionReport { std::size_t elements=0, inexact_elements=0; };
inline bool float_exact_integer(std::uint64_t magnitude) noexcept {
    const auto bits=std::bit_width(magnitude);
    return bits<=24 || (magnitude & ((std::uint64_t{1}<<(bits-24))-1))==0;
}
template<class T> inline std::uint64_t projection_integer_magnitude(T value) noexcept {
    if constexpr(std::is_signed_v<T>)return value<0?std::uint64_t(-(value+1))+1:std::uint64_t(value);
    else return value;
}
template<class T> inline Status projection_exactness(T value,bool& exact) noexcept {
    if constexpr(std::is_integral_v<T>)exact=float_exact_integer(projection_integer_magnitude(value));
    else {
        if(!std::isfinite(value) || value>std::numeric_limits<float>::max() || value<-std::numeric_limits<float>::max())
            return Status::malformed;
        exact=T(float(value))==value;
    }
    return Status::ok;
}
template<class T> inline Status project_typed_literal(T value,bool allow_loss,float& out,bool& inexact) noexcept {
    bool exact=true;
    const auto status=projection_exactness(value,exact);
    if(status!=Status::ok)return status;
    if(!exact && !allow_loss)return Status::incompatible_contract;
    out=float(value);
    inexact=!exact;
    return Status::ok;
}
inline Status project_literal(const NumericLiteral& literal,bool allow_loss,float& out,bool& inexact) noexcept {
    return std::visit([&](auto value){return project_typed_literal(value,allow_loss,out,inexact);},literal);
}
inline std::string exact_scalar_text(const NumericLiteral& literal) {
    char buffer[128];
    return std::visit([&](auto value)->std::string {
        using T=decltype(value);
        std::to_chars_result result;
        if constexpr(std::is_integral_v<T>)result=std::to_chars(buffer,buffer+sizeof(buffer),value);
        else result=std::to_chars(buffer,buffer+sizeof(buffer),value,std::chars_format::general,std::numeric_limits<T>::max_digits10);
        return result.ec==std::errc{}?std::string(buffer,result.ptr):std::string{};
    },literal);
}
template<class Read> inline Status preflight_float_projection(std::size_t count,const Read& read,bool allow_loss,FloatProjectionReport& candidate) noexcept {
    for(std::size_t i=0;i<count;++i) {
        NumericLiteral literal;
        const auto status=read(i,literal);
        if(status!=Status::ok)return status;
        float projected;
        bool loss=false;
        const auto conversion=project_literal(literal,allow_loss,projected,loss);
        if(conversion!=Status::ok)return conversion;
        candidate.inexact_elements+=loss;
    }
    return Status::ok;
}
template<class Read> inline void publish_float_projection(std::size_t count,const Read& read,bool allow_loss,std::span<float> destination) noexcept {
    for(std::size_t i=0;i<count;++i) {
        NumericLiteral literal;
        (void)read(i,literal);
        bool loss=false;
        (void)project_literal(literal,allow_loss,destination[i],loss);
    }
}
template<class Read> inline Status project_float_values(std::size_t count,const Read& read,FloatProjectionPolicy policy,
    std::span<float> destination,FloatProjectionReport& report) noexcept {
    if(count>policy.max_elements || count>destination.size())return Status::buffer_too_small;
    FloatProjectionReport candidate{count,0};
    const auto status=preflight_float_projection(count,read,policy.allow_precision_loss,candidate);
    if(status!=Status::ok)return status;
    publish_float_projection(count,read,policy.allow_precision_loss,destination);
    report=candidate;
    return Status::ok;
}
// One selected plane; old->new logical order. Preflight prevents partial publication.
inline Status project_numeric_float(const SessionFrame& frame,const SessionFrameDescription& view,std::size_t plane,
    FloatProjectionPolicy policy,std::span<float> destination,FloatProjectionReport& report) noexcept {
    if(!view.dtype || plane>=view.planes)return Status::malformed;
    const auto rows=view.extents[0];
    const auto columns=view.shape==SessionFrameShape::Matrix?view.extents[1]:std::size_t{1};
    if(columns && rows>policy.max_elements/columns)return Status::buffer_too_small;
    const auto read=[&](std::size_t i,NumericLiteral& literal){return frame.read_number(plane,i/columns,i%columns,literal);};
    return project_float_values(rows*columns,read,policy,destination,report);
}
// Fixed ring retains exact tagged values; first sequence=0 is a valid first frame.
class ScalarPresentation {
public:
    bool accept(const SessionFrameStamp& stamp, NumericLiteral value) noexcept {
        if(!stamp.available)return false;
        if(seen_ && stamp.epoch<delivery_epoch_)return false;
        // Delivery fences reject stale queued work, but a newer graph fence alone
        // does not reset an exact compatible producer stream.
        const bool same_stream=same_scalar_stream(stamp);
        // Test duplicates before applying a latched discontinuity bit.
        if(same_stream && stamp.sequence<=sequence_)return false;
        // Presentation delivery may skip producer frames. Retain sparse samples;
        // source timestamps preserve the real interval between them.
        if(!same_stream || stamp.discontinuity)clear();
        append_scalar(value,stamp.timestamp_ticks);
        remember_scalar_stamp(stamp);
        return true;
    }
    void clear() noexcept {start_=count_=0;seen_=false;}
    std::size_t size() const noexcept { return count_; }
    const NumericLiteral& at(std::size_t index) const {return values_.at((start_+index)%values_.size());}
    std::string latest_text() const {return count_?exact_scalar_text(at(count_-1)):std::string{};}
    // Source-clock coordinates, oldest to newest; newest is exactly zero.
    // Unknown, repeated or non-monotonic clocks are honestly shown as frames.
    std::vector<double> relative_seconds(std::string_view clock,std::int64_t tick_numerator,std::uint64_t tick_denominator) const {
        if(!count_ || clock.empty() || tick_numerator<=0 ||
           !tick_denominator)return {};
        std::vector<double> result(count_);
        const auto newest=times_[(start_+count_-1)%times_.size()];
        const long double tick=static_cast<long double>(tick_numerator)/tick_denominator;
        if(!project_relative_times(newest,tick,result))return {};
        return result;
    }

    Status project(FloatProjectionPolicy policy,std::span<float> destination,FloatProjectionReport& report) const noexcept {
        const auto read=[&](std::size_t i,NumericLiteral& literal){literal=at(i);return Status::ok;};
        return project_float_values(count_,read,policy,destination,report);
    }
private:
    bool same_scalar_stream(const SessionFrameStamp& stamp) const noexcept {
        return seen_ && epoch_==stamp.producer_epoch && generation_==stamp.generation;
    }
    void append_scalar(NumericLiteral value,std::int64_t time) noexcept {
        const auto slot=(start_+count_)%values_.size();
        values_[slot]=value;
        times_[slot]=time;
        if(count_<values_.size())++count_;
        else start_=(start_+1)%values_.size();
    }
    void remember_scalar_stamp(const SessionFrameStamp& stamp) noexcept {
        seen_=true;
        sequence_=stamp.sequence;
        epoch_=stamp.producer_epoch;
        generation_=stamp.generation;
        delivery_epoch_=stamp.epoch;
    }
    static long double relative_tick_delta(std::int64_t time,std::int64_t newest) noexcept {
        // Subtract ticks before conversion: MSVC long double cannot retain a
        // short delta if near-INT64_MAX absolute timestamps are converted first.
        return time<=newest?-static_cast<long double>(std::uint64_t(newest)-std::uint64_t(time))
            :static_cast<long double>(std::uint64_t(time)-std::uint64_t(newest));
    }
    bool project_relative_times(std::int64_t newest,long double tick,std::span<double> result) const noexcept {
        for(std::size_t i=0;i<count_;++i) {
            const auto time=times_[(start_+i)%times_.size()];
            result[i]=double(relative_tick_delta(time,newest)*tick);
            if(!std::isfinite(result[i]) || (i && result[i]<=result[i-1]))return false;
        }
        return true;
    }
    std::array<NumericLiteral,128> values_{};
    std::array<std::int64_t,128> times_{};
    std::size_t start_=0,count_=0;
    std::uint64_t sequence_=0,epoch_=0,generation_=0,delivery_epoch_=0;
    bool seen_=false;
};
// Float peak includes retained ring + replacement/render snapshot + staged row.
// Row metadata/container bookkeeping are separately bounded by max_rows.
struct HistoryPresentationLimits { std::size_t max_rows=0,max_columns=0,max_float_bytes=0; FloatProjectionPolicy projection; };
struct HistoryAxes {
    bool column_coordinates=false;
    SessionNumericUnit column_unit=SessionNumericUnit::Unspecified;
    bool seconds=false;
    std::vector<double> ages,columns; // ages newest->oldest; newest is exactly zero
};
inline double decode_coordinate(std::span<const std::byte> bytes) noexcept {
    if(bytes.size()!=8)return std::numeric_limits<double>::quiet_NaN();
    std::uint64_t bits=0;for(unsigned i=0;i<8;++i)bits|=std::uint64_t(std::to_integer<unsigned>(bytes[i]))<<(8*i);
    return std::bit_cast<double>(bits);
}
// Bounded projection of an explicitly supplied history. Graphs use full snapshots;
// compact-row reconstruction is available only to transport consumers.
class HistoryPresentation {
    struct RowTime {std::array<std::byte,8> coordinate{};bool has_coordinate=false;std::uint64_t ordinal=0;};
    struct SnapshotInput {
        SessionNumericContract contract;
        SessionFrameDescription description;
        SessionFrameStamp stamp;
        bool has_payload=false;
    };
    struct SnapshotGeometry {std::uint64_t capacity=0,rows=0,columns=0,real_rows=0,padding=0;};
    struct CompactInput {
        SessionNumericContract contract;
        SessionFrameDescription description;
        SessionFrameStamp stamp;
        std::size_t columns=0;
        bool changed=false;
        bool reset_storage=false;
    };
    struct SnapshotProjection {
        std::vector<float> values;
        std::vector<bool> losses;
        std::vector<RowTime> times;
        std::vector<double> coordinates;
        std::size_t loss_count=0;
        SessionByteRows byte_rows;
    };
public:
    explicit HistoryPresentation(HistoryPresentationLimits limits):limits_(limits){}
    // Explicit cold resynchronization. The full owner is projected atomically,
    // then released; subsequent hot deliveries still contain one compact row.
    Status accept_snapshot(const DeliveredNumericFrame& input,std::uint64_t ordinal,std::uint64_t filled_count,std::size_t plane=0) {
        SnapshotInput snapshot;
        auto status=validate_snapshot_input(input,ordinal,filled_count,plane,snapshot);
        if(status!=Status::ok)return status;
        if(!snapshot.has_payload)return unavailable_snapshot(input,plane);
        return accept_validated_snapshot(input,snapshot,ordinal,filled_count,plane);
    }
    Status accept(const DeliveredNumericHistoryRow& event,std::size_t plane=0) {
        CompactInput input;
        const auto status=validate_compact_input(event,plane,input);
        if(status!=Status::ok)return status;
        switch(event.event) {
        case NumericHistoryEvent::Unavailable:return compact_unavailable(event,input,plane);
        case NumericHistoryEvent::Empty:
        case NumericHistoryEvent::Reset:return compact_reset(event,input,plane);
        default:return accept_compact_row(event,input,plane);
        }
    }
    void clear() noexcept {
        clear_rows();context_.reset();capacity_=columns_=0;fence_seen_=false;authoritative_snapshot_=false;
        history_storage_revision_.reset();
        ring_.clear();row_losses_.clear();row_times_.clear();staged_row_.clear();explicit_columns_.clear();staged_snapshot_values_.clear();
    }
    std::size_t size() const noexcept{return count_;}
    std::size_t capacity() const noexcept{return capacity_;}
    std::size_t columns() const noexcept{return columns_;}
    std::uint64_t filled_count() const noexcept{return filled_count_;}
    bool available() const noexcept{return available_;}
    bool precision_loss() const noexcept{return loss_;}
    const DeliveredNumericHistoryRow& latest() const noexcept{return latest_;}
    HistoryAxes render_axes() const {
        HistoryAxes result;
        if(!context_ || !columns_)return result;
        const auto history=context_->contract.numeric();
        if(!history)return result;
        result.columns=index_coordinates(columns_);
        project_column_axis(history->axes[1],result);
        project_age_axis(history->axes[0],result);
        return result;
    }
    std::vector<std::vector<float>> render_snapshot() const {
        std::vector<std::vector<float>> rows;render_snapshot_into(rows);return rows;
    }
    // Presentation-only copy into reusable owning storage; processing memory
    // remains borrowed only within the synchronous copy.
    void render_snapshot_into(std::vector<std::vector<float>>& rows) const {
        if(authoritative_snapshot_) {
            render_authoritative_snapshot(rows);
            return;
        }
        // The complete represented history exists immediately. Unknown older
        // slots contain projected typed silence (unsigned PCM uses its midpoint);
        // only the newest suffix carries accepted samples.
        render_compact_snapshot(rows);
    }
private:
    Status accept_validated_snapshot(const DeliveredNumericFrame& input,const SnapshotInput& snapshot,
        std::uint64_t ordinal,std::uint64_t filled_count,std::size_t plane) {
        SnapshotGeometry geometry;
        auto status=snapshot_geometry(snapshot,filled_count,plane,geometry);
        if(status!=Status::ok)return status;
        SnapshotProjection projection;
        projection.values.swap(staged_snapshot_values_);
        status=project_snapshot(input.frame,snapshot,geometry,plane,ordinal,projection);
        if(status!=Status::ok){staged_snapshot_values_.swap(projection.values);return status;}
        install_snapshot_storage(projection,geometry);
        staged_snapshot_values_.swap(projection.values);
        install_snapshot_delivery(input,snapshot.stamp,plane,ordinal,filled_count,projection.loss_count);
        return available_?Status::ok:Status::unavailable;
    }
    void render_authoritative_snapshot(std::vector<std::vector<float>>& rows) const {
        if(ring_.empty()){rows.clear();return;}
        rows.resize(capacity_);
        for(auto& row:rows)row.resize(columns_);
        for(std::size_t row=0;row<capacity_;++row)
            std::copy_n(ring_.begin()+row*columns_,columns_,rows[row].begin());
    }
    void render_compact_snapshot(std::vector<std::vector<float>>& rows) const {
        rows.resize(capacity_);
        const auto padding=padding_value();
        for(auto& row:rows) {
            row.resize(columns_);
            std::fill(row.begin(),row.end(),padding);
        }
        for(std::size_t i=0;i<count_;++i)
            std::copy_n(ring_.begin()+((start_+i)%capacity_)*columns_,columns_,rows[capacity_-count_+i].begin());
    }
    static Status validate_compact_contract(const DeliveredNumericHistoryRow& event,CompactInput& input) {
        if(!event.compact.context || !event.compact.context->contract)return Status::invalid_argument;
        const auto history=event.compact.context->contract.numeric();
        if(!history || history->shape!=SessionFrameShape::Matrix)return Status::incompatible_contract;
        if(event.capacity!=history->extents[0].maximum || event.filled_count>event.capacity)return Status::malformed;
        input.contract=*history;
        input.columns=history->extents[1].maximum;
        return Status::ok;
    }
    static Status validate_compact_payload(const DeliveredNumericHistoryRow& event,CompactInput& input) {
        if(!event.accepted_row_ordinal || !event.filled_count || event.filled_count>event.accepted_row_ordinal)return Status::malformed;
        if(!event.compact.frame || event.compact.status!=Status::ok)return Status::unavailable;
        const auto& frame=event.compact.frame;
        const auto description=frame.description();
        input.stamp=frame.stamp();
        if(!description || !description->dtype || !input.stamp.available || description->extents[1]!=1)return Status::malformed;
        if(!frame.matches_history_row(event.compact.context->contract))return Status::incompatible_contract;
        input.description=*description;
        input.columns=description->extents[0];
        const auto& extent=input.contract.extents[1];
        return input.columns<extent.minimum || input.columns>extent.maximum?Status::malformed:Status::ok;
    }
    Status validate_compact_resources(const DeliveredNumericHistoryRow& event,const CompactInput& input,std::size_t plane) const {
        if(!event.capacity || event.capacity>limits_.max_rows || !input.columns || input.columns>limits_.max_columns
            || limits_.max_float_bytes/sizeof(float)/input.columns<1
            || event.capacity>(limits_.max_float_bytes/sizeof(float)/input.columns-1)/2
            || plane>=input.contract.planes)return Status::buffer_too_small;
        return Status::ok;
    }
    bool compact_layout_changed(const DeliveredNumericHistoryRow& event,const CompactInput& input,std::size_t plane) const {
        return !context_ || capacity_!=event.capacity || columns_!=input.columns
            || context_->endpoint!=event.compact.context->endpoint || plane_!=plane
            || !context_->contract.matches(event.compact.context->contract);
    }
    Status validate_compact_input(const DeliveredNumericHistoryRow& event,std::size_t plane,CompactInput& input) const {
        const auto contract_status=validate_compact_contract(event,input);
        if(contract_status!=Status::ok)return contract_status;
        if(event.event==NumericHistoryEvent::Row) {
            const auto status=validate_compact_payload(event,input);
            if(status!=Status::ok)return status;
        }
        const auto status=validate_compact_resources(event,input,plane);
        if(status!=Status::ok)return status;
        return validate_compact_delivery(event,input,plane);
    }
    Status validate_compact_delivery(const DeliveredNumericHistoryRow& event,CompactInput& input,std::size_t plane) const {
        if(fence_seen_ && delivery_precedes(event.compact.delivery,delivery_fence_))return Status::would_block;
        const auto order=storage_order(event.compact,plane);
        if(order==HistoryStorageOrder::Older)return Status::would_block;
        input.reset_storage=order==HistoryStorageOrder::Newer;
        input.changed=compact_layout_changed(event,input,plane);
        return Status::ok;
    }
    bool same_storage_scope(const DeliveredNumericFrame& input,std::size_t plane) const noexcept {
        return context_ && input.context && context_->endpoint==input.context->endpoint && plane_==plane &&
            input.delivery==delivery_fence_;
    }
    HistoryStorageOrder storage_order(const DeliveredNumericFrame& input,std::size_t plane) const noexcept {
        return same_storage_scope(input,plane)?history_storage_order(input.history_storage_revision,input.delivery,
            history_storage_revision_,delivery_fence_):HistoryStorageOrder::Unproven;
    }
    void remember_storage_revision(const DeliveredNumericFrame& input,std::size_t plane) noexcept {
        if(input.history_storage_revision || !same_storage_scope(input,plane))history_storage_revision_=input.history_storage_revision;
    }
    void remember_delivery(const DeliveryStamp& delivery) {
        delivery_fence_=delivery;
        fence_seen_=true;
    }
    void install_compact_layout(const DeliveredNumericHistoryRow& event,std::size_t plane,std::size_t columns,bool preserve) {
        resize_storage(std::size_t(event.capacity),columns,preserve);
        // resize_storage packs retained rows into compact-ring order.
        authoritative_snapshot_=false;
        context_=event.compact.context;
        plane_=plane;
    }
    Status compact_unavailable(const DeliveredNumericHistoryRow& event,const CompactInput& input,std::size_t plane) {
        remember_storage_revision(event.compact,plane);
        if(input.changed) {
            const bool preserve=compatible_capacity_change(event.compact.context,plane,input.columns);
            install_compact_layout(event,plane,input.columns,preserve);
            if(!preserve)filled_count_=event.filled_count;
        }
        remember_delivery(event.compact.delivery);
        available_=false;
        return Status::unavailable;
    }
    Status compact_reset(const DeliveredNumericHistoryRow& event,const CompactInput& input,std::size_t plane) {
        remember_storage_revision(event.compact,plane);
        authoritative_snapshot_=false;
        if(input.changed)install_compact_layout(event,plane,input.columns,false);
        clear_rows();
        context_=event.compact.context;
        plane_=plane;
        remember_delivery(event.compact.delivery);
        available_=true;
        return Status::ok;
    }
    Status project_compact_row(const DeliveredNumericHistoryRow& event,const CompactInput& input,std::size_t plane,FloatProjectionReport& report) {
        staged_row_.resize(input.columns);
        const auto status=project_numeric_float(event.compact.frame,input.description,plane,limits_.projection,staged_row_,report);
        if(status!=Status::ok) {
            remember_delivery(event.compact.delivery);
            available_=false;
        }
        return status;
    }
    void append_compact_row(const DeliveredNumericHistoryRow& event,const FloatProjectionReport& report) {
        const auto row=(start_+count_)%capacity_;
        std::copy(staged_row_.begin(),staged_row_.end(),ring_.begin()+row*columns_);
        if(count_==capacity_ && row_losses_[row])--loss_count_;
        row_losses_[row]=report.inexact_elements!=0;
        loss_count_+=row_losses_[row];
        row_times_[row]={event.time_coordinate,event.has_time_coordinate,event.accepted_row_ordinal-1};
        if(count_<capacity_)++count_;
        else start_=(start_+1)%capacity_;
    }
    void install_compact_delivery(const DeliveredNumericHistoryRow& event,const SessionFrameStamp& stamp) {
        ordinal_=event.accepted_row_ordinal;
        epoch_=stamp.producer_epoch;
        generation_=stamp.generation;
        remember_delivery(event.compact.delivery);
        filled_count_=event.filled_count;
        seen_=available_=true;
        latest_=event;
        context_=event.compact.context;
        loss_=loss_count_!=0;
    }
    void prepare_compact_append(const DeliveredNumericHistoryRow& event,const CompactInput& input,std::size_t plane,
        bool preserve,bool same_stream) {
        authoritative_snapshot_=false;
        if(input.changed)install_compact_layout(event,plane,input.columns,preserve);
        if(!same_stream || input.stamp.discontinuity || (seen_ && event.accepted_row_ordinal-ordinal_!=1))clear_rows();
        // Count shrink can represent a producer reset without a new epoch.
        if(event.filled_count<filled_count_)clear_rows();
    }
    Status accept_compact_row(const DeliveredNumericHistoryRow& event,const CompactInput& input,std::size_t plane) {
        const bool preserve=input.changed && compatible_capacity_change(event.compact.context,plane,input.columns);
        const bool same_stream=!input.reset_storage && (!input.changed || preserve) && seen_
            && epoch_==input.stamp.producer_epoch && generation_==input.stamp.generation;
        if(same_stream && event.accepted_row_ordinal<=ordinal_) {
            remember_delivery(event.compact.delivery);
            return Status::would_block;
        }
        // Conversion refusal preserves all previously accepted rows.
        FloatProjectionReport report;
        const auto status=project_compact_row(event,input,plane,report);
        if(status!=Status::ok)return status;
        remember_storage_revision(event.compact,plane);
        prepare_compact_append(event,input,plane,preserve,same_stream);
        append_compact_row(event,report);
        install_compact_delivery(event,input.stamp);
        return Status::ok;
    }
    static std::vector<double> index_coordinates(std::size_t count) {
        std::vector<double> result(count);
        for(std::size_t i=0;i<count;++i)result[i]=double(i);
        return result;
    }
    static bool increasing_finite(std::span<const double> values) {
        for(std::size_t i=0;i<values.size();++i)
            if(!std::isfinite(values[i]) || (i && values[i]<=values[i-1]))return false;
        return true;
    }
    static bool increasing_nonnegative(std::span<const double> values) {
        return increasing_finite(values) && std::all_of(values.begin(),values.end(),[](double value){return value>=0;});
    }
    void explicit_column_coordinates(std::vector<double>& out) const {
        if(!latest_.compact.frame) {
            if(explicit_columns_.size()==columns_)out=explicit_columns_;
            return;
        }
        const auto numeric=latest_.compact.frame.description();
        if(!numeric || numeric->axes[0].explicit_coordinates.size()!=columns_*8)return;
        for(std::size_t i=0;i<columns_;++i)
            out[i]=decode_coordinate(numeric->axes[0].explicit_coordinates.subspan(i*8,8));
    }
    void column_coordinates(const SessionAxis& axis,std::vector<double>& values) const {
        using CoordinateMode=SessionCoordinateMode;
        if(axis.mode==CoordinateMode::Regular && axis.origin_denominator && axis.step_denominator)
            for(std::size_t i=0;i<columns_;++i)
                values[i]=double(axis.origin_numerator)/double(axis.origin_denominator)
                    +double(i)*double(axis.step_numerator)/double(axis.step_denominator);
        else if(axis.mode==CoordinateMode::ExplicitFloat64LE)explicit_column_coordinates(values);
    }
    void project_column_axis(const SessionAxis& axis,HistoryAxes& result) const {
        if(axis.mode==SessionCoordinateMode::None)return;
        std::vector<double> values(columns_,std::numeric_limits<double>::quiet_NaN());
        column_coordinates(axis,values);
        if(!increasing_finite(values))return;
        result.columns=std::move(values);
        result.column_coordinates=true;
        result.column_unit=axis.unit;
    }
    static bool row_age(const SessionAxis& axis,const RowTime& newest,const RowTime& time,double& out) {
        if(axis.mode==SessionCoordinateMode::Regular) {
            // Producer ordinals retain spacing after the rolling capacity wraps.
            if(!axis.step_denominator || axis.step_numerator<=0 || newest.ordinal<time.ordinal)return false;
            out=double(newest.ordinal-time.ordinal)*double(axis.step_numerator)/double(axis.step_denominator);
            return true;
        }
        if(!newest.has_coordinate || !time.has_coordinate)return false;
        out=decode_coordinate(newest.coordinate)-decode_coordinate(time.coordinate);
        return true;
    }
    bool project_row_ages(const SessionAxis& axis,std::vector<double>& ages) const {
        const auto& newest=row_times_[(start_+count_-1)%capacity_];
        for(std::size_t age=0;age<count_;++age) {
            const auto& time=row_times_[(start_+count_-1-age)%capacity_];
            if(!row_age(axis,newest,time,ages[age]))return false;
        }
        return increasing_nonnegative(ages);
    }
    void project_age_axis(const SessionAxis& axis,HistoryAxes& result) const {
        const auto displayed=authoritative_snapshot_ && !ring_.empty()?capacity_:count_;
        result.ages=index_coordinates(displayed);
        // Unknown older slots cannot be assigned invented seconds.
        if(authoritative_snapshot_ && count_!=capacity_)return;
        const bool seconds=axis.mode!=SessionCoordinateMode::None && axis.unit==SessionNumericUnit::Seconds;
        if(!count_) {result.seconds=seconds;return;}
        if(!seconds)return;
        std::vector<double> ages(count_);
        if(!project_row_ages(axis,ages))return;
        ages[0]=0;
        result.ages=std::move(ages);
        result.seconds=true;
    }
    bool same_snapshot_stream(const DeliveredNumericFrame& input,const SnapshotInput& snapshot,std::size_t plane) const {
        return context_ && context_->endpoint==input.context->endpoint && plane_==plane
            && context_->contract.matches(input.context->contract) && seen_
            && epoch_==snapshot.stamp.producer_epoch && generation_==snapshot.stamp.generation;
    }
    Status validate_snapshot_payload(const DeliveredNumericFrame& input,std::uint64_t ordinal,std::size_t plane,SnapshotInput& snapshot) const {
        const auto numeric=input.frame.description();
        if(!numeric || !input.frame.matches(input.context->contract))return Status::incompatible_contract;
        if(input.status!=Status::ok && input.status!=Status::unavailable)return input.status;
        if(storage_order(input,plane)!=HistoryStorageOrder::Newer && same_snapshot_stream(input,snapshot,plane) && ordinal<ordinal_)
            return Status::would_block;
        snapshot.description=*numeric;
        snapshot.has_payload=!((input.status==Status::unavailable || !snapshot.stamp.available) && !numeric->has_storage);
        return Status::ok;
    }
    static Status validate_snapshot_contract(const DeliveredNumericFrame& input,std::uint64_t ordinal,
        std::uint64_t filled,SnapshotInput& snapshot) {
        const auto history=input.context->contract.numeric();
        if(!history || history->shape!=SessionFrameShape::Matrix)return Status::incompatible_contract;
        if(filled>ordinal || filled>history->extents[0].maximum)return Status::malformed;
        snapshot.contract=*history;
        return Status::ok;
    }
    Status validate_snapshot_input(const DeliveredNumericFrame& input,std::uint64_t ordinal,std::uint64_t filled,std::size_t plane,SnapshotInput& snapshot) const {
        if(!input.context || !input.context->contract)return Status::invalid_argument;
        if(fence_seen_ && delivery_precedes(input.delivery,delivery_fence_))return Status::would_block;
        if(storage_order(input,plane)==HistoryStorageOrder::Older)return Status::would_block;
        const auto status=validate_snapshot_contract(input,ordinal,filled,snapshot);
        if(status!=Status::ok)return status;
        if(!input.frame)return input.status==Status::unavailable?Status::ok:Status::invalid_argument;
        snapshot.stamp=input.frame.stamp();
        return validate_snapshot_payload(input,ordinal,plane,snapshot);
    }
    Status unavailable_snapshot(const DeliveredNumericFrame& input,std::size_t plane) {
        // A capacity declaration alone never creates synthetic display samples.
        remember_storage_revision(input,plane);
        const auto revision=history_storage_revision_;
        clear();
        history_storage_revision_=revision;
        context_=input.context;
        plane_=plane;
        authoritative_snapshot_=true;
        delivery_fence_=input.delivery;
        fence_seen_=true;
        return Status::unavailable;
    }
    Status snapshot_geometry(const SnapshotInput& snapshot,std::uint64_t filled,std::size_t plane,SnapshotGeometry& out) const {
        const auto& history=snapshot.contract;
        const auto& numeric=snapshot.description;
        const auto capacity=history.extents[0].maximum;
        const auto rows=numeric.extents[0],columns=numeric.extents[1];
        if(rows!=capacity || filled>rows || columns<history.extents[1].minimum || columns>history.extents[1].maximum)
            return Status::malformed;
        if(!capacity || capacity>limits_.max_rows || !columns || columns>limits_.max_columns || plane>=numeric.planes
            || columns>limits_.projection.max_elements || limits_.max_float_bytes/sizeof(float)/columns<1
            || capacity>(limits_.max_float_bytes/sizeof(float)/columns-1)/2)return Status::buffer_too_small;
        out={capacity,rows,columns,filled,rows-filled};
        return Status::ok;
    }
    Status project_snapshot_values(const SessionFrame& frame,std::size_t plane,std::size_t row,
        std::span<float> destination,bool& row_loss) const {
        for(std::size_t column=0;column<destination.size();++column) {
            NumericLiteral literal;
            const auto read=frame.read_number(plane,row,column,literal);
            if(read!=Status::ok)return read;
            bool loss=false;
            const auto converted=project_literal(literal,limits_.projection.allow_precision_loss,destination[column],loss);
            if(converted!=Status::ok)return converted;
            row_loss=row_loss || loss;
        }
        return Status::ok;
    }
    static void project_byte_values(const std::byte* bytes,std::size_t stride,std::span<float> destination) {
        if(stride==1) {
            std::transform(bytes,bytes+destination.size(),destination.begin(),[](std::byte value){return float(std::to_integer<std::uint8_t>(value));});
            return;
        }
        for(std::size_t column=0;column<destination.size();++column)
            destination[column]=float(std::to_integer<std::uint8_t>(bytes[column*stride]));
    }
    static Status project_byte_row(const SessionByteRows& reader,std::size_t plane,std::size_t row,std::span<float> destination) {
        SessionByteRow values;
        const auto status=reader.read(row,plane,values);
        if(status!=Status::ok)return status;
        if(values.silence)std::fill(destination.begin(),destination.end(),float(*values.silence));
        else project_byte_values(values.values.data(),values.stride,destination);
        return Status::ok;
    }
    static Status regular_row_coordinate(const SessionAxis& axis,std::size_t row,RowTime& time) {
        if(!axis.origin_denominator || !axis.step_denominator)return Status::malformed;
        const double value=double(axis.origin_numerator)/axis.origin_denominator+double(row)*axis.step_numerator/axis.step_denominator;
        const auto bits=std::bit_cast<std::uint64_t>(value);
        for(unsigned byte=0;byte<8;++byte)time.coordinate[byte]=std::byte((bits>>(byte*8))&255);
        time.has_coordinate=true;
        return Status::ok;
    }
    static Status snapshot_row_coordinate(const SnapshotInput& snapshot,std::size_t row,std::uint64_t rows,RowTime& time) {
        const auto& axis=snapshot.contract.axes[0];
        if(axis.mode==SessionCoordinateMode::Regular)return regular_row_coordinate(axis,row,time);
        if(axis.mode!=SessionCoordinateMode::ExplicitFloat64LE)return Status::ok;
        const auto bytes=snapshot.description.axes[0].explicit_coordinates;
        if(bytes.size()!=rows*8)return Status::malformed;
        std::copy_n(bytes.begin()+row*8,8,time.coordinate.begin());
        time.has_coordinate=true;
        return Status::ok;
    }
    Status project_snapshot_row(const SessionFrame& frame,const SnapshotInput& snapshot,const SnapshotGeometry& geometry,std::size_t plane,
        std::uint64_t ordinal,std::size_t row,SnapshotProjection& projection) const {
        bool loss=false;
        const auto destination=std::span(projection.values).subspan(row*geometry.columns,geometry.columns);
        const auto status=projection.byte_rows?project_byte_row(projection.byte_rows,plane,row,destination):
            project_snapshot_values(frame,plane,row,destination,loss);
        if(status!=Status::ok)return status;
        projection.losses[row]=loss;
        projection.loss_count+=loss;
        if(row<geometry.padding)return Status::ok;
        auto& time=projection.times[row];
        time.ordinal=ordinal-geometry.real_rows+(row-geometry.padding);
        return snapshot_row_coordinate(snapshot,row,geometry.rows,time);
    }
    Status project_snapshot_rows(const SessionFrame& frame,const SnapshotInput& snapshot,const SnapshotGeometry& geometry,std::size_t plane,
        std::uint64_t ordinal,SnapshotProjection& projection) const {
        for(std::size_t row=0;row<geometry.rows;++row) {
            const auto status=project_snapshot_row(frame,snapshot,geometry,plane,ordinal,row,projection);
            if(status!=Status::ok)return status;
        }
        return Status::ok;
    }
    static Status snapshot_column_coordinates(const SnapshotInput& snapshot,std::size_t columns,std::vector<double>& out) {
        if(snapshot.contract.axes[1].mode!=SessionCoordinateMode::ExplicitFloat64LE)return Status::ok;
        const auto bytes=snapshot.description.axes[1].explicit_coordinates;
        if(bytes.size()!=columns*8)return Status::malformed;
        out.resize(columns);
        for(std::size_t column=0;column<columns;++column)out[column]=decode_coordinate(bytes.subspan(column*8,8));
        return Status::ok;
    }
    Status project_snapshot(const SessionFrame& frame,const SnapshotInput& snapshot,const SnapshotGeometry& geometry,std::size_t plane,
        std::uint64_t ordinal,SnapshotProjection& projection) const {
        const auto prepared=projection.byte_rows.prepare(frame);
        if(prepared!=Status::ok)return prepared;
        projection.values.resize(std::size_t(geometry.capacity*geometry.columns));
        projection.losses.assign(std::size_t(geometry.capacity),false);
        projection.times.assign(std::size_t(geometry.capacity),RowTime{});
        const auto status=project_snapshot_rows(frame,snapshot,geometry,plane,ordinal,projection);
        if(status!=Status::ok)return status;
        return snapshot_column_coordinates(snapshot,std::size_t(geometry.columns),projection.coordinates);
    }
    void install_snapshot_storage(SnapshotProjection& projection,const SnapshotGeometry& geometry) {
        ring_.swap(projection.values);
        row_losses_.swap(projection.losses);
        row_times_.swap(projection.times);
        explicit_columns_.swap(projection.coordinates);
        latest_={};
        start_=std::size_t(geometry.padding);
        count_=std::size_t(geometry.real_rows);
        capacity_=std::size_t(geometry.capacity);
        columns_=std::size_t(geometry.columns);
        authoritative_snapshot_=true;
    }
    void install_snapshot_delivery(const DeliveredNumericFrame& input,const SessionFrameStamp& stamp,
        std::size_t plane,std::uint64_t ordinal,std::uint64_t filled,std::size_t loss_count) {
        remember_storage_revision(input,plane);
        context_=input.context;
        plane_=plane;
        filled_count_=filled;
        loss_count_=loss_count;
        loss_=loss_count!=0;
        ordinal_=ordinal;
        epoch_=stamp.producer_epoch;
        generation_=stamp.generation;
        delivery_fence_=input.delivery;
        seen_=count_!=0;
        fence_seen_=true;
        available_=input.status==Status::ok && stamp.available;
    }
    float padding_value() const noexcept {
        const auto history=context_?context_->contract.numeric():std::nullopt;
        if(!history)return 0;
        float value=0;bool loss=false;
        (void)project_literal(NumericLiteral{history->unsigned_silence},limits_.projection.allow_precision_loss,value,loss);
        return value;
    }
    bool compatible_capacity_change(const std::shared_ptr<const NumericDeliveryContext>& context,std::size_t plane,std::size_t columns) const {
        if(!context_ || context_->endpoint!=context->endpoint || plane_!=plane || columns_!=columns)return false;
        return context_->contract.matches_history_layout(context->contract);
    }
    SnapshotProjection retained_storage(std::size_t capacity,std::size_t columns,std::size_t retained) const {
        SnapshotProjection replacement;
        replacement.values.assign(capacity*columns,0.f);
        replacement.losses.assign(capacity,false);
        replacement.times.assign(capacity,RowTime{});
        for(std::size_t i=0;i<retained;++i) {
            const auto source=(start_+count_-retained+i)%capacity_;
            std::copy_n(ring_.begin()+source*columns_,columns,replacement.values.begin()+i*columns);
            replacement.losses[i]=row_losses_[source];
            replacement.loss_count+=replacement.losses[i];
            replacement.times[i]=row_times_[source];
        }
        return replacement;
    }
    void resize_storage(std::size_t capacity,std::size_t columns,bool preserve) {
        const auto retained=preserve?std::min(count_,capacity):0;
        auto replacement=retained_storage(capacity,columns,retained);
        ring_.swap(replacement.values);
        row_losses_.swap(replacement.losses);
        row_times_.swap(replacement.times);
        if(!preserve)clear_rows();
        start_=0;count_=retained;capacity_=capacity;columns_=columns;
        filled_count_=preserve?std::min<std::uint64_t>(filled_count_,capacity):0;
        loss_count_=replacement.loss_count;
        loss_=loss_count_!=0;
    }
    void clear_rows() noexcept {start_=count_=loss_count_=0;seen_=false;available_=false;filled_count_=0;latest_={};loss_=false;explicit_columns_.clear();}
    HistoryPresentationLimits limits_;
    std::shared_ptr<const NumericDeliveryContext> context_;
    std::vector<float> ring_;
    std::vector<float> staged_row_;
    std::vector<float> staged_snapshot_values_;
    std::vector<bool> row_losses_;
    std::vector<RowTime> row_times_;
    std::vector<double> explicit_columns_;
    std::size_t start_=0,count_=0,capacity_=0,columns_=0,plane_=0,loss_count_=0;
    std::uint64_t ordinal_=0,epoch_=0,generation_=0,filled_count_=0;
    DeliveryStamp delivery_fence_;
    std::optional<HistoryStorageRevision> history_storage_revision_;
    bool seen_=false,fence_seen_=false,available_=false,loss_=false,authoritative_snapshot_=false;
    DeliveredNumericHistoryRow latest_;
};
}
